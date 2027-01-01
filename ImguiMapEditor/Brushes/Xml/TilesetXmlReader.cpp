#include "TilesetXmlReader.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Outfit.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Brushes/Xml/BrushXmlCommon.h"
#include "IO/OutfitXmlParser.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <cstdint>
#include <memory>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace MapEditor::Brushes::Xml {

namespace fs = std::filesystem;
using namespace Domain::Tileset;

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

bool hasWordTokenIgnoreCase(std::string_view text,
                            std::string_view target) noexcept {
  auto isAlnum = [](char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9');
  };
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && !isAlnum(text[i])) {
      ++i;
    }
    const size_t start = i;
    while (i < text.size() && isAlnum(text[i])) {
      ++i;
    }
    if (i > start &&
        Utils::equalsIgnoreCaseAscii(text.substr(start, i - start), target)) {
      return true;
    }
  }
  return false;
}

std::optional<bool> inferDefaultCreatureIsNpc(const std::string &tilesetName,
                                              const fs::path &sourceFile) {
  const auto stem = Utils::toGenericUtf8Path(sourceFile.stem());
  if (hasWordTokenIgnoreCase(tilesetName, "npcs") ||
      hasWordTokenIgnoreCase(tilesetName, "npc") ||
      hasWordTokenIgnoreCase(stem, "npcs") ||
      hasWordTokenIgnoreCase(stem, "npc")) {
    return true;
  }
  if (hasWordTokenIgnoreCase(tilesetName, "monsters") ||
      hasWordTokenIgnoreCase(tilesetName, "monster") ||
      hasWordTokenIgnoreCase(stem, "monsters") ||
      hasWordTokenIgnoreCase(stem, "monster")) {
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
  if (Utils::equalsIgnoreCaseAscii(value, "npc")) {
    return true;
  }
  if (Utils::equalsIgnoreCaseAscii(value, "monster")) {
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
  Brushes::BrushRegistry &brushRegistry;
  bool collectionTileset = false;
  std::optional<bool> defaultCreatureIsNpc;
  std::unordered_set<Core::BrushId> seenBrushIds;
  std::vector<PendingPlaceholder> &pendingPlaceholders;

  bool addUniqueBrush(IBrush *brush) {
    if (!brush) {
      return false;
    }
    const Core::BrushId brushId = brushRegistry.getBrushId(brush);
    if (brushId == Core::InvalidBrushId) {
      return false;
    }
    markBrushMetadata(brush, collectionTileset);
    if (!seenBrushIds.insert(brushId).second) {
      return false;
    }
    tileset.addBrushId(brushId);
    return true;
  }

  bool addPendingPlaceholder(IBrush *placeholder,
                             const std::string &refName,
                             bool isCreature,
                             std::optional<bool> preferNpc) {
    if (!placeholder) {
      return false;
    }
    const Core::BrushId placeholderId = brushRegistry.getBrushId(placeholder);
    if (placeholderId == Core::InvalidBrushId) {
      return false;
    }
    placeholder->flagAsVisible();
    if (!seenBrushIds.insert(placeholderId).second) {
      return false;
    }
    tileset.addBrushId(placeholderId);
    pendingPlaceholders.push_back(PendingPlaceholder{
        .tileset = &tileset,
        .tilesetName = tileset.getName(),
        .tilesetSourceFile = tileset.getSourceFile(),
        .placeholderBrushId = placeholderId,
        .targetBrushName = refName,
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

  const std::string key = Utils::lexicalPathKey(path);
  if (loaded_files_.contains(key)) {
    spdlog::debug("[TilesetXmlReader] Already loaded: {}",
                  Utils::toGenericUtf8Path(path));
    return true;
  }
  loaded_files_.insert(key);

  pugi::xml_document doc;
  std::string error;

  pugi::xml_node root = IO::XmlUtils::loadXmlFile(path, "tileset", doc, error);
  if (!root) {
    spdlog::error("[TilesetXmlReader] {}", error);
    return false;
  }

  std::string name = root.attribute("name").as_string();
  if (name.empty()) {
    spdlog::warn("[TilesetXmlReader] Skipping tileset with empty name in {}",
                 Utils::toGenericUtf8Path(path));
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
      tileset_registry_.updateTilesetSourceFile(*tileset, absoluteSourceFile);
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
  if (!defer_placeholder_resolution_) {
    resolvePlaceholders();
  }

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
                                          EntryContext &ctx,
                                          std::optional<bool> forcedIsNpc) {
  const std::string creatureName = child.attribute("name").as_string();
  if (creatureName.empty()) {
    return;
  }

  const auto explicitIsNpc =
      forcedIsNpc.has_value() ? forcedIsNpc : parseExplicitCreatureType(child);
  const auto preferNpc =
      explicitIsNpc.has_value() ? explicitIsNpc : ctx.defaultCreatureIsNpc;

  std::vector<std::string> outfitWarnings;
  const Domain::Outfit outfit = IO::parseOutfitXml(
      child,
      IO::OutfitXmlParseOptions{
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
      .brushRegistry = brush_registry_,
      .collectionTileset = collectionTileset,
      .defaultCreatureIsNpc = defaultCreatureIsNpc,
      .seenBrushIds = {},
      .pendingPlaceholders = pending_placeholders_,
  };
  const auto &existingEntries = tileset.getEntries();
  ctx.seenBrushIds.reserve(existingEntries.size());
  for (const auto &entry : existingEntries) {
    if (isBrush(entry)) {
      const Core::BrushId existingId = getBrushId(entry);
      if (existingId != Core::InvalidBrushId) {
        ctx.seenBrushIds.insert(existingId);
      }
    }
  }

  for (pugi::xml_node child : node.children()) {
    if (child.type() != pugi::node_element) {
      continue;
    }
    const std::string_view childName = child.name();
    if (Utils::equalsIgnoreCaseAscii(childName, "brush")) {
      parseBrushEntry(child, ctx);
    } else if (Utils::equalsIgnoreCaseAscii(childName, "item")) {
      parseItemEntry(child, ctx);
    } else if (Utils::equalsIgnoreCaseAscii(childName, "creature")) {
      parseCreatureEntry(child, ctx);
    } else if (Utils::equalsIgnoreCaseAscii(childName, "npc")) {
      parseCreatureEntry(child, ctx, true);
    } else if (Utils::equalsIgnoreCaseAscii(childName, "monster")) {
      parseCreatureEntry(child, ctx, false);
    } else if (Utils::equalsIgnoreCaseAscii(childName, "separator")) {
      const std::string separatorName = child.attribute("name").as_string();
      tileset.addSeparator(separatorName);
      spdlog::debug("[TilesetXmlReader] Added separator: {}",
                    separatorName.empty() ? "(unnamed)" : separatorName);
    } else if (Utils::equalsIgnoreCaseAscii(childName, "ite")) {
      spdlog::debug(
          "[TilesetXmlReader] Ignoring upstream typo tag <ite> in tileset '{}'",
          tileset.getName());
    }
  }
}

void TilesetXmlReader::resolvePlaceholders() {
  (void)resolvePendingPlaceholders(pending_placeholders_, tileset_registry_,
                                   brush_registry_);
}

size_t TilesetXmlReader::resolvePendingPlaceholders(
    std::vector<PendingPlaceholder> &pending,
    Domain::Tileset::TilesetRegistry &tilesetRegistry,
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
    Tileset *tileset = item.tileset;
    if (!tileset && !item.tilesetSourceFile.empty()) {
      tileset = tilesetRegistry.getTilesetBySourceFile(item.tilesetSourceFile);
    }
    if (!tileset && !item.tilesetName.empty()) {
      tileset = tilesetRegistry.getTileset(item.tilesetName);
    }
    if (!tileset || item.placeholderBrushId == Core::InvalidBrushId ||
        !tileset->containsBrushId(item.placeholderBrushId)) {
      pending.erase(pending.begin() + static_cast<ptrdiff_t>(index));
      continue;
    }

    const IBrush *placeholder =
        brushRegistry.getBrushById(item.placeholderBrushId);
    if (!placeholder || placeholder->getType() != BrushType::Placeholder) {
      pending.erase(pending.begin() + static_cast<ptrdiff_t>(index));
      continue;
    }

    IBrush *resolvedBrush = nullptr;
    if (item.isCreature) {
      if (item.preferNpc.has_value()) {
        resolvedBrush = brushRegistry.getBrushForCreature(item.targetBrushName,
                                                          *item.preferNpc);
      } else {
        resolvedBrush =
            brushRegistry.getBrushForCreatureAny(item.targetBrushName);
      }
    } else {
      resolvedBrush = brushRegistry.getBrush(item.targetBrushName);
    }

    const Core::BrushId resolvedId =
        resolvedBrush ? brushRegistry.getBrushId(resolvedBrush)
                      : Core::InvalidBrushId;
    if (!resolvedBrush || resolvedId == Core::InvalidBrushId ||
        resolvedId == item.placeholderBrushId ||
        resolvedBrush->getType() == BrushType::Placeholder) {
      ++index;
      continue;
    }

    resolvedBrush->flagAsVisible();
    const bool markCollection =
        item.collectionTileset ||
        (isCollectionTileset && isCollectionTileset(*tileset));
    if (markCollection) {
      resolvedBrush->setCollection();
    }

    (void)tileset->replaceBrushId(item.placeholderBrushId, resolvedId);
    pending.erase(pending.begin() + static_cast<ptrdiff_t>(index));
    ++resolvedCount;
  }

  return resolvedCount;
}

} // namespace MapEditor::Brushes::Xml
