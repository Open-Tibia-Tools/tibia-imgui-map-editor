#include "MaterialsXmlReader.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Domain/CreatureType.h"
#include "Brushes/Xml/BrushXmlCommon.h"
#include "Brushes/Xml/BrushXmlReader.h"
#include "Brushes/Xml/PaletteXmlReader.h"
#include "Brushes/Xml/TilesetXmlReader.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <string_view>
#include <system_error>

namespace MapEditor::Brushes::Xml {

namespace fs = std::filesystem;

namespace {

void processMetaItemNode(const pugi::xml_node &node,
                         const MaterialsXmlReader::DataHooks &hooks) {
  if (!hooks.on_metaitem) {
    return;
  }
  const auto idAttr = node.attribute("id");
  if (!idAttr) {
    return;
  }
  const auto parsed = parseInteger<int64_t>(idAttr.value());
  if (!parsed || *parsed < 1 || *parsed > 65535) {
    spdlog::warn("[MaterialsXmlReader] Ignoring invalid <metaitem id='{}'> "
                 "(valid 1..65535)",
                 idAttr.value());
    return;
  }
  hooks.on_metaitem(static_cast<uint16_t>(*parsed));
}

} // namespace

MaterialsXmlReader::MaterialsXmlReader(
    Brushes::BrushRegistry &brushRegistry,
    Domain::Tileset::TilesetRegistry &tilesetRegistry,
    Domain::Palette::PaletteRegistry &paletteRegistry, DataHooks hooks)
    : brushRegistry_(brushRegistry), tilesetRegistry_(tilesetRegistry),
      paletteRegistry_(paletteRegistry), hooks_(std::move(hooks)) {}

MaterialsLoadReport MaterialsXmlReader::load(const fs::path &path) {
  MaterialsLoadReport report;
  pendingPlaceholders_.clear();

  std::error_code ec;
  if (!fs::exists(path, ec) || ec) {
    spdlog::error("[MaterialsXmlReader] File not found: {}",
                  Utils::toGenericUtf8Path(path));
    return report;
  }

  pugi::xml_document doc;
  std::string error;
  pugi::xml_node root = IO::XmlUtils::loadXmlFile(path, "materials", doc, error);

  if (!root) {
    spdlog::error("[MaterialsXmlReader] {}", error);
    return report;
  }

  const fs::path basePath = path.parent_path();
  loadedFiles_.clear();
  loadedFiles_.insert(Utils::toGenericUtf8Path(Utils::safeAbsolutePath(path)));

  spdlog::info("[MaterialsXmlReader] Loading materials from: {}",
               Utils::toGenericUtf8Path(path));

  bool beforeTilesetsInvoked = false;
  for (pugi::xml_node child : root.children()) {
    const std::string_view nodeName = child.name();

    if (nodeName == "borders") {
      processBordersNode(child, basePath);
    } else if (nodeName == "brushes") {
      processBrushesNode(child, basePath);
    } else if (nodeName == "creatures") {
      if (processCreaturesNode(child, basePath)) {
        report.loaded_creatures = true;
      }
    } else if (nodeName == "items") {
      if (processItemsNode(child, basePath)) {
        report.loaded_items = true;
      }
    } else if (nodeName == "metaitem") {
      processMetaItemNode(child, hooks_);
    } else if (nodeName == "tilesets") {
      if (!beforeTilesetsInvoked) {
        beforeTilesetsInvoked = true;
        if (hooks_.before_tilesets) {
          hooks_.before_tilesets(report);
        }
      }
      if (processTilesetsNode(child, basePath)) {
        report.loaded_tilesets = true;
      }
    } else if (nodeName == "palettes") {
      if (processPalettesNode(child, basePath)) {
        report.loaded_palettes = true;
      }
    }
  }

  if (!pendingPlaceholders_.empty()) {
    (void)TilesetXmlReader::resolvePendingPlaceholders(
        pendingPlaceholders_, tilesetRegistry_, brushRegistry_);
  }

  report.ok = true;
  spdlog::info("[MaterialsXmlReader] Materials loading complete");
  return report;
}

std::vector<TilesetXmlReader::PendingPlaceholder>
MaterialsXmlReader::takePendingPlaceholders() {
  std::vector<TilesetXmlReader::PendingPlaceholder> extracted;
  extracted.swap(pendingPlaceholders_);
  return extracted;
}

void MaterialsXmlReader::processBordersNode(const pugi::xml_node &node,
                                            const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing borders section");

  processIncludes(node, basePath, [this](const fs::path &file) {
    pugi::xml_document doc;
    std::string error;
    const auto root = IO::XmlUtils::loadXmlFile(file, "materials", doc, error);
    if (!root) {
      spdlog::warn("[MaterialsXmlReader] {}", error);
      return;
    }

    const std::string fileLabel = Utils::toGenericUtf8Path(file.filename());
    for (const auto borderNode : root.children("border")) {
      const auto idAttr = borderNode.attribute("id");
      const auto parsedBorderId =
          idAttr ? parseInteger<int64_t>(idAttr.value()) : std::nullopt;
      if (!parsedBorderId || *parsedBorderId < 1 ||
          *parsedBorderId >
              static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
        if (idAttr) {
          spdlog::warn("[MaterialsXmlReader] Skipping invalid border id='{}' in {}",
                       idAttr.value(), fileLabel);
        }
        continue;
      }
      const auto borderId = static_cast<uint32_t>(*parsedBorderId);
      if (brushRegistry_.getBorderTemplate(borderId) != nullptr) {
        spdlog::warn("[MaterialsXmlReader] Duplicate border template id {} in {}; keeping existing",
                     borderId, fileLabel);
        continue;
      }

      Brushes::BorderBlock block;
      if (const auto groupAttr = borderNode.attribute("group")) {
        const auto parsedGroup = parseInteger<int64_t>(groupAttr.value());
        if (parsedGroup && *parsedGroup >= 0 && *parsedGroup <= 65535) {
          block.setGroup(static_cast<uint16_t>(*parsedGroup));
        } else {
          spdlog::warn("[MaterialsXmlReader] Invalid border group='{}' on border {} in {}",
                       groupAttr.value(), borderId, fileLabel);
        }
      }
      if (Utils::equalsIgnoreCaseAscii(borderNode.attribute("type").as_string(),
                                       "optional")) {
        block.setOptional(true);
      }
      for (const auto borderItem : borderNode.children("borderitem")) {
        const auto edge =
            Brushes::parseEdgeName(borderItem.attribute("edge").as_string());
        const uint16_t itemId = borderItem.attribute("item")
                                    ? parseItemIdAttribute(borderItem, "item")
                                    : parseItemIdAttribute(borderItem, "id");
        const uint32_t chance = parseChance(borderItem);
        if (edge != Brushes::EdgeType::None && itemId != 0) {
          block.addItem(edge, itemId, chance);
        }
      }
      brushRegistry_.registerBorderTemplate(borderId, std::move(block));
    }
  });
}

void MaterialsXmlReader::processBrushesNode(const pugi::xml_node &node,
                                            const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing brushes section");

  BrushXmlReader reader({&brushRegistry_});

  processIncludes(node, basePath,
                  [&reader](const fs::path &file) { reader.loadFile(file); });
}

bool MaterialsXmlReader::processCreaturesNode(const pugi::xml_node &node,
                                              const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing creatures section");
  bool loadedAny = false;

  processIncludes(node, basePath, [this, &loadedAny](const fs::path &file) {
    if (!hooks_.load_creatures) {
      return;
    }
    const bool ok = hooks_.load_creatures(
        file, [this](const Domain::CreatureType &creature) {
          (void)brushRegistry_.upsertCreatureBrush(
              creature.name, creature.outfit, creature.is_npc);
        });
    if (ok) {
      loadedAny = true;
    }
  });
  return loadedAny;
}

bool MaterialsXmlReader::processItemsNode(const pugi::xml_node &node,
                                          const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing items section");

  for (const auto metaNode : node.children("metaitem")) {
    processMetaItemNode(metaNode, hooks_);
  }

  bool loadedAny = false;
  processIncludes(node, basePath, [this, &loadedAny](const fs::path &file) {
    if (hooks_.load_items && hooks_.load_items(file)) {
      loadedAny = true;
    }
  });
  return loadedAny;
}

bool MaterialsXmlReader::processTilesetsNode(const pugi::xml_node &node,
                                             const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing tilesets section");

  TilesetXmlReader reader(brushRegistry_, tilesetRegistry_,
                          hooks_.item_definitions);
  bool loadedAny = false;

  processIncludes(node, basePath, [&reader, &loadedAny](const fs::path &file) {
    spdlog::debug("[MaterialsXmlReader] Loading tileset file: {}",
                  Utils::toGenericUtf8Path(file));
    if (reader.loadTilesetFile(file)) {
      loadedAny = true;
    }
  });

  auto remaining = reader.takePendingPlaceholders();
  pendingPlaceholders_.insert(pendingPlaceholders_.end(),
                              std::make_move_iterator(remaining.begin()),
                              std::make_move_iterator(remaining.end()));
  (void)TilesetXmlReader::resolvePendingPlaceholders(
      pendingPlaceholders_, tilesetRegistry_, brushRegistry_);
  return loadedAny;
}

bool MaterialsXmlReader::processPalettesNode(const pugi::xml_node &node,
                                             const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing palettes section");

  PaletteXmlReader reader(tilesetRegistry_, paletteRegistry_, &brushRegistry_);
  bool loadedAny = false;

  processIncludes(node, basePath, [&reader, &loadedAny](const fs::path &file) {
    spdlog::debug("[MaterialsXmlReader] Loading palette file: {}",
                  Utils::toGenericUtf8Path(file));
    if (reader.load(file)) {
      loadedAny = true;
    }
  });
  return loadedAny;
}

void MaterialsXmlReader::processIncludes(
    const pugi::xml_node &node, const fs::path &basePath,
    std::function<void(const fs::path &)> fileProcessor) {

  for (pugi::xml_node include : node.children("include")) {
    // Check for file include
    std::string file = include.attribute("file").as_string();
    if (!file.empty()) {
      const fs::path filePath = basePath / Utils::toUtf8Path(file);
      std::error_code ec;
      if (fs::exists(filePath, ec) && !ec) {
        const std::string absPath =
            Utils::toGenericUtf8Path(Utils::safeAbsolutePath(filePath));
        if (loadedFiles_.insert(absPath).second) {
          fileProcessor(filePath);
        } else {
          spdlog::warn("[MaterialsXmlReader] Skipping already loaded: {}",
                       file);
        }
      } else {
        spdlog::warn("[MaterialsXmlReader] Include file not found: {}",
                     Utils::toGenericUtf8Path(filePath));
      }
      continue;
    }

    // Check for folder include
    std::string folder = include.attribute("folder").as_string();
    if (!folder.empty()) {
      const fs::path folderPath = basePath / Utils::toUtf8Path(folder);
      const bool recursive = include.attribute("subfolders").as_bool(false);

      std::error_code ec;
      if (fs::exists(folderPath, ec) && !ec &&
          fs::is_directory(folderPath, ec) && !ec) {
        auto files = IO::XmlUtils::collectXmlFiles(folderPath, recursive);
        spdlog::debug("[MaterialsXmlReader] Found {} XML files in {}",
                      files.size(), Utils::toGenericUtf8Path(folderPath));

        for (const auto &xmlFile : files) {
          const std::string absPath =
              Utils::toGenericUtf8Path(Utils::safeAbsolutePath(xmlFile));
          if (loadedFiles_.insert(absPath).second) {
            fileProcessor(xmlFile);
          }
        }
      } else {
        spdlog::warn("[MaterialsXmlReader] Include folder not found: {}",
                     Utils::toGenericUtf8Path(folderPath));
      }
    }
  }
}

} // namespace MapEditor::Brushes::Xml
