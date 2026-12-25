#include "TilesetXmlReader.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Outfit.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "IO/BrushXmlCommon.h"
#include "IO/OutfitXmlParser.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <cstdint>
#include <memory>
#include <spdlog/spdlog.h>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace MapEditor::IO {

namespace fs = std::filesystem;
using namespace Domain::Tileset;
using namespace Brushes;

namespace {

void markBrushMetadata(IBrush *brush, bool collectionTileset) {
  if (!brush) {
    return;
  }

  brush->flagAsVisible();
  if (collectionTileset && brush->getType() != BrushType::Placeholder) {
    brush->setCollection();
  }
}

std::optional<bool> inferDefaultCreatureIsNpc(const std::string &tilesetName,
                                              const fs::path &sourceFile) {
  const auto stem = Utils::toGenericUtf8Path(sourceFile.stem());
  if (Utils::equalsInsensitive(tilesetName, "npcs") ||
      Utils::equalsInsensitive(tilesetName, "npc") ||
      Utils::equalsInsensitive(stem, "npcs") ||
      Utils::equalsInsensitive(stem, "npc")) {
    return true;
  }
  if (Utils::equalsInsensitive(tilesetName, "monsters") ||
      Utils::equalsInsensitive(tilesetName, "monster") ||
      Utils::equalsInsensitive(stem, "monsters") ||
      Utils::equalsInsensitive(stem, "monster")) {
    return false;
  }
  return std::nullopt;
}

std::optional<bool> parseExplicitCreatureType(const pugi::xml_node &child) {
  const auto attr = child.attribute("type");
  if (!attr) {
    return std::nullopt;
  }
  const std::string_view value = attr.as_string();
  if (Utils::equalsInsensitive(value, "npc")) {
    return true;
  }
  if (Utils::equalsInsensitive(value, "monster")) {
    return false;
  }
  return std::nullopt;
}

std::optional<uint16_t> parseOptionalU16Attr(const pugi::xml_attribute &attr,
                                             const char *attrName,
                                             std::string_view tilesetName) {
  if (!attr) {
    return std::nullopt;
  }
  const std::string_view raw = attr.value();
  const auto parsed = parseInteger<int64_t>(raw);
  if (!parsed || *parsed < 0 || *parsed > 65535) {
    spdlog::warn(
        "[TilesetXmlReader] Skipping invalid or out-of-range {}='{}' in '{}' (valid 0..65535)",
        attrName, raw, tilesetName);
    return std::nullopt;
  }
  return static_cast<uint16_t>(*parsed);
}

} // namespace

struct TilesetXmlReader::EntryContext {
  Tileset &tileset;
  bool collectionTileset = false;
  std::optional<bool> defaultCreatureIsNpc;
  std::unordered_set<const IBrush *> seenBrushes;
  std::vector<PendingPlaceholder> &pendingPlaceholders;

  bool addUniqueBrush(IBrush *brush) {
    if (!brush) {
      return false;
    }
    markBrushMetadata(brush, collectionTileset);
    if (!seenBrushes.insert(brush).second) {
      return false;
    }
    tileset.addBrush(brush);
    return true;
  }

  bool addPendingPlaceholder(IBrush *placeholder,
                             const std::string &refName,
                             bool isCreature,
                             std::optional<bool> preferNpc) {
    if (!placeholder) {
      return false;
    }
    placeholder->flagAsVisible();
    if (!seenBrushes.insert(placeholder).second) {
      return false;
    }
    const size_t entryIndex = tileset.size();
    tileset.addBrush(placeholder);
    pendingPlaceholders.push_back(PendingPlaceholder{
        .tileset = &tileset,
        .entryIndex = entryIndex,
        .name = refName,
        .isCreature = isCreature,
        .preferNpc = preferNpc,
        .collectionTileset = collectionTileset,
    });
    return true;
  }
};

TilesetXmlReader::TilesetXmlReader(
    Brushes::BrushRegistry &brushRegistry,
    Domain::Tileset::TilesetRegistry &tilesetRegistry,
    const Domain::ItemDefinitionStore *itemDefinitions)
    : brush_registry_(brushRegistry), tileset_registry_(tilesetRegistry),
      item_definitions_(itemDefinitions) {}

TilesetXmlReader::~TilesetXmlReader() = default;

bool TilesetXmlReader::loadTilesetFile(const fs::path &path) {
  std::error_code ec;
  if (!fs::exists(path, ec) || ec) {
    spdlog::warn("[TilesetXmlReader] File not found: {}",
                 Utils::toGenericUtf8Path(path));
    return false;
  }

  const std::string absPath =
      Utils::toGenericUtf8Path(Utils::safeAbsolutePath(path));
  if (loaded_files_.contains(absPath)) {
    spdlog::debug("[TilesetXmlReader] Already loaded: {}",
                  Utils::toGenericUtf8Path(path));
    return true;
  }
  loaded_files_.insert(absPath);

  pugi::xml_document doc;
  std::string error;

  pugi::xml_node root = XmlUtils::loadXmlFile(path, "tileset", doc, error);
  if (!root) {
    spdlog::error("[TilesetXmlReader] {}", error);
    return false;
  }

  parseTilesetNode(root, path);
  return true;
}

std::vector<TilesetXmlReader::PendingPlaceholder>
TilesetXmlReader::takePendingPlaceholders() {
  std::vector<PendingPlaceholder> extracted;
  extracted.swap(pending_placeholders_);
  return extracted;
}

void TilesetXmlReader::parseTilesetNode(const pugi::xml_node &node,
                                        const fs::path &sourceFile) {
  std::string name = node.attribute("name").as_string();
  if (name.empty()) {
    spdlog::warn("[TilesetXmlReader] Skipping tileset with empty name in {}",
                 Utils::toGenericUtf8Path(sourceFile));
    return;
  }

  const auto absoluteSourceFile = Utils::safeAbsolutePath(sourceFile);
  Tileset *tileset =
      tileset_registry_.getTilesetBySourceFile(absoluteSourceFile);

  if (tileset) {
    if (tileset->getSourceFile().empty()) {
      tileset->setSourceFile(absoluteSourceFile);
    }
    spdlog::debug("[TilesetXmlReader] Tileset '{}' already loaded, skipping", name);
    return;
  }

  auto newTileset = std::make_unique<Tileset>(name);
  newTileset->setSourceFile(absoluteSourceFile);
  tileset = newTileset.get();
  tileset_registry_.registerTileset(std::move(newTileset));
  spdlog::debug("[TilesetXmlReader] Created new tileset: {}", name);

  const bool collectionTileset = isCollectionSourceFile(sourceFile);
  const auto defaultCreatureIsNpc = inferDefaultCreatureIsNpc(name, sourceFile);
  parseEntries(node, *tileset, collectionTileset, defaultCreatureIsNpc);
  resolvePlaceholders();

  spdlog::info("[TilesetXmlReader] Loaded tileset '{}' with {} entries from {}",
               name, tileset->size(),
               Utils::toGenericUtf8Path(sourceFile.filename()));
}

void TilesetXmlReader::parseBrushEntry(const pugi::xml_node &child,
                                       EntryContext &ctx) {
  const std::string brushName = child.attribute("name").as_string();
  if (brushName.empty()) {
    if (child.attribute("item")) {
      spdlog::debug(
          "[TilesetXmlReader] Ignoring unsupported <brush item='{}'/> in '{}'",
          child.attribute("item").as_string(), ctx.tileset.getName());
    }
    return;
  }

  IBrush *brush = brush_registry_.getBrush(brushName);
  if (brush && brush->getType() != BrushType::Placeholder) {
    ctx.addUniqueBrush(brush);
    for (const auto &aliasName :
         brush_registry_.getDuplicateBrushAliases(brushName)) {
      if (IBrush *aliasBrush = brush_registry_.getBrush(aliasName)) {
        if (ctx.addUniqueBrush(aliasBrush)) {
          spdlog::info(
              "[TilesetXmlReader] Added disambiguated duplicate brush '{}' next to '{}' in tileset '{}'",
              aliasName, brushName, ctx.tileset.getName());
        }
      }
    }
    return;
  }

  IBrush *ptr =
      brush ? brush : brush_registry_.getOrCreatePlaceholderBrush(brushName);
  if (ctx.addPendingPlaceholder(ptr, brushName, false, std::nullopt) && !brush) {
    spdlog::debug("[TilesetXmlReader] Created placeholder brush: {}", brushName);
  }
}

void TilesetXmlReader::parseItemEntry(const pugi::xml_node &child,
                                      EntryContext &ctx) {
  const auto fromAttr = child.attribute("fromid");
  const auto toAttr = child.attribute("toid");
  const auto idAttr = child.attribute("id");
  if (child.attribute("toid1")) {
    spdlog::debug(
        "[TilesetXmlReader] Upstream typo attribute 'toid1' in tileset '{}'",
        ctx.tileset.getName());
  }

  const bool validateItems =
      item_definitions_ && !item_definitions_->getItemTypes().empty();

  if (fromAttr) {
    const auto parsedFrom =
        parseOptionalU16Attr(fromAttr, "fromid", ctx.tileset.getName());
    if (!parsedFrom || *parsedFrom == 0) {
      return;
    }
    uint32_t fromId = *parsedFrom;
    uint32_t toId = fromId;
    if (toAttr) {
      const auto parsedTo =
          parseOptionalU16Attr(toAttr, "toid", ctx.tileset.getName());
      if (!parsedTo) {
        return;
      }
      if (*parsedTo != 0) {
        toId = *parsedTo;
      }
    }
    if (fromId > toId) {
      spdlog::warn(
          "[TilesetXmlReader] Inverted item range fromid={} toid={} in '{}', swapping",
          fromId, toId, ctx.tileset.getName());
      std::swap(fromId, toId);
    }
    for (uint32_t i = fromId; i <= toId; ++i) {
      if (validateItems && !item_definitions_->getItemTypeByServerId(i)) {
        continue;
      }
      ctx.addUniqueBrush(
          brush_registry_.getOrCreateRAWBrush(static_cast<uint16_t>(i)));
    }
    return;
  }

  if (idAttr) {
    const auto parsedId =
        parseOptionalU16Attr(idAttr, "id", ctx.tileset.getName());
    if (!parsedId || *parsedId == 0) {
      return;
    }
    if (validateItems && !item_definitions_->getItemTypeByServerId(*parsedId)) {
      return;
    }
    ctx.addUniqueBrush(brush_registry_.getOrCreateRAWBrush(*parsedId));
  }
}

void TilesetXmlReader::parseCreatureEntry(const pugi::xml_node &child,
                                          EntryContext &ctx) {
  const std::string creatureName = child.attribute("name").as_string();
  if (creatureName.empty()) {
    return;
  }

  const auto explicitIsNpc = parseExplicitCreatureType(child);
  const auto preferNpc =
      explicitIsNpc.has_value() ? explicitIsNpc : ctx.defaultCreatureIsNpc;

  std::vector<std::string> outfitWarnings;
  const Domain::Outfit outfit = IO::parseOutfitXml(
      child,
      OutfitXmlParseOptions{
          .context_name = creatureName,
          .parse_child_look_node = true,
      },
      &outfitWarnings);
  for (const auto &warning : outfitWarnings) {
    spdlog::warn("[TilesetXmlReader] {} in '{}'", warning,
                 ctx.tileset.getName());
  }

  const bool hasInlineDef = explicitIsNpc.has_value() ||
                            outfit.lookType != 0 ||
                            outfit.lookItem != 0;

  // Resolve creature-specific brush strictly by kind when known so
  // Monster brushes never bind into NPC tilesets or vice versa.
  IBrush *brush = nullptr;
  if (preferNpc.has_value()) {
    brush = brush_registry_.getBrushForCreature(creatureName, *preferNpc);
  } else if (!hasInlineDef) {
    brush = brush_registry_.getBrushForCreatureAny(creatureName);
  }

  if (brush) {
    ctx.addUniqueBrush(brush);
  } else if (hasInlineDef) {
    const bool isNpc = preferNpc.value_or(false);
    IBrush *ptr =
        brush_registry_.upsertCreatureBrush(creatureName, outfit, isNpc);
    ctx.addUniqueBrush(ptr);
    spdlog::debug("[TilesetXmlReader] Created creature brush: {}", creatureName);
  } else {
    IBrush *ptr = brush_registry_.getOrCreatePlaceholderBrush(creatureName);
    if (ctx.addPendingPlaceholder(ptr, creatureName, true, preferNpc)) {
      spdlog::debug("[TilesetXmlReader] Created placeholder creature: {}",
                    creatureName);
    }
  }
}

void TilesetXmlReader::parseEntries(const pugi::xml_node &node,
                                    Tileset &tileset,
                                    bool collectionTileset,
                                    std::optional<bool> defaultCreatureIsNpc) {
  EntryContext ctx{
      .tileset = tileset,
      .collectionTileset = collectionTileset,
      .defaultCreatureIsNpc = defaultCreatureIsNpc,
      .seenBrushes = {},
      .pendingPlaceholders = pending_placeholders_,
  };
  const auto &existingEntries = tileset.getEntries();
  ctx.seenBrushes.reserve(existingEntries.size());
  for (const auto &entry : existingEntries) {
    if (isBrush(entry)) {
      if (const IBrush *existing = getBrush(entry)) {
        ctx.seenBrushes.insert(existing);
      }
    }
  }

  for (pugi::xml_node child : node.children()) {
    const std::string_view childName = child.name();
    if (childName == "brush") {
      parseBrushEntry(child, ctx);
    } else if (childName == "item") {
      parseItemEntry(child, ctx);
    } else if (childName == "creature") {
      parseCreatureEntry(child, ctx);
    } else if (childName == "separator") {
      const std::string separatorName = child.attribute("name").as_string();
      tileset.addSeparator(separatorName);
      spdlog::debug("[TilesetXmlReader] Added separator: {}",
                    separatorName.empty() ? "(unnamed)" : separatorName);
    } else if (childName == "ite") {
      spdlog::debug(
          "[TilesetXmlReader] Ignoring upstream typo tag <ite> in tileset '{}'",
          tileset.getName());
    }
  }
}

void TilesetXmlReader::resolvePlaceholders() {
  (void)resolvePendingPlaceholders(pending_placeholders_, brush_registry_);
}

size_t TilesetXmlReader::resolvePendingPlaceholders(
    std::vector<PendingPlaceholder> &pending,
    Brushes::BrushRegistry &brushRegistry,
    const std::function<bool(const Domain::Tileset::Tileset &)>
        &isCollectionTileset) {
  if (pending.empty()) {
    return 0;
  }

  size_t resolvedCount = 0;
  size_t index = 0;
  while (index < pending.size()) {
    const auto item = pending[index];
    if (!item.tileset || item.entryIndex >= item.tileset->size()) {
      pending.erase(pending.begin() + static_cast<ptrdiff_t>(index));
      continue;
    }

    const auto &entries = item.tileset->getEntries();
    const auto &entry = entries[item.entryIndex];
    if (!isBrush(entry)) {
      pending.erase(pending.begin() + static_cast<ptrdiff_t>(index));
      continue;
    }

    const auto *brush = getBrush(entry);
    if (!brush || brush->getType() != BrushType::Placeholder) {
      pending.erase(pending.begin() + static_cast<ptrdiff_t>(index));
      continue;
    }

    IBrush *resolvedBrush = nullptr;
    if (item.isCreature) {
      if (item.preferNpc.has_value()) {
        resolvedBrush =
            brushRegistry.getBrushForCreature(item.name, *item.preferNpc);
      } else {
        resolvedBrush = brushRegistry.getBrushForCreatureAny(item.name);
      }
    } else {
      resolvedBrush = brushRegistry.getBrush(item.name);
    }

    if (!resolvedBrush || resolvedBrush == brush ||
        resolvedBrush->getType() == BrushType::Placeholder) {
      ++index;
      continue;
    }

    resolvedBrush->flagAsVisible();
    const bool markCollection =
        item.collectionTileset ||
        (isCollectionTileset && isCollectionTileset(*item.tileset));
    if (markCollection) {
      resolvedBrush->setCollection();
    }

    if (item.tileset->containsBrush(resolvedBrush)) {
      item.tileset->removeEntry(item.entryIndex);
      pending.erase(pending.begin() + static_cast<ptrdiff_t>(index));
      for (auto &other : pending) {
        if (other.tileset == item.tileset && other.entryIndex > item.entryIndex) {
          --other.entryIndex;
        }
      }
    } else {
      item.tileset->getEntriesMutable()[item.entryIndex] = resolvedBrush;
      pending.erase(pending.begin() + static_cast<ptrdiff_t>(index));
    }
    ++resolvedCount;
  }

  return resolvedCount;
}

} // namespace MapEditor::IO
