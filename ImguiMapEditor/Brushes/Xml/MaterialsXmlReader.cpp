#include "MaterialsXmlReader.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Domain/CreatureType.h"
#include "Domain/Palette/Palette.h"
#include "Brushes/Xml/BrushXmlCommon.h"
#include "Brushes/Xml/BrushXmlReader.h"
#include "Brushes/Xml/PaletteXmlReader.h"
#include "Brushes/Xml/TilesetXmlReader.h"
#include "IO/MaterialIncludeResolver.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <string_view>
#include <system_error>
#include <unordered_set>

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
  MaterialsLoadReport report{};
  pendingPlaceholders_.clear();
  sectionLoadedFiles_.clear();
  last_progress_pct_ = 0;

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

  spdlog::info("[MaterialsXmlReader] Loading materials from: {}",
               Utils::toGenericUtf8Path(path));

  if (isCancelled()) {
    report.cancelled = true;
    return report;
  }
  reportProgress(5, "Loading borders and brushes...");

  std::vector<pugi::xml_node> tilesetNodes;
  std::vector<pugi::xml_node> paletteNodes;
  for (pugi::xml_node child : root.children()) {
    if (isCancelled()) {
      report.cancelled = true;
      return report;
    }
    if (child.type() != pugi::node_element) {
      continue;
    }
    const std::string_view nodeName = child.name();

    if (Utils::equalsIgnoreCaseAscii(nodeName, "borders")) {
      reportProgress(10, "Loading borders...");
      processBordersNode(child, basePath);
    } else if (Utils::equalsIgnoreCaseAscii(nodeName, "brushes")) {
      reportProgress(25, "Loading brushes...");
      processBrushesNode(child, basePath);
    } else if (Utils::equalsIgnoreCaseAscii(nodeName, "creatures")) {
      if (processCreaturesNode(child, basePath)) {
        report.loaded_creatures = true;
      }
    } else if (Utils::equalsIgnoreCaseAscii(nodeName, "items")) {
      if (processItemsNode(child, basePath)) {
        report.loaded_items = true;
      }
    } else if (Utils::equalsIgnoreCaseAscii(nodeName, "metaitem")) {
      processMetaItemNode(child, hooks_);
    } else if (Utils::equalsIgnoreCaseAscii(nodeName, "tilesets")) {
      tilesetNodes.push_back(child);
    } else if (Utils::equalsIgnoreCaseAscii(nodeName, "palettes")) {
      paletteNodes.push_back(child);
    }
  }

  if (isCancelled()) {
    report.cancelled = true;
    return report;
  }

  // Defer tilesets and palettes until all metaitems, borders, brushes,
  // creatures, and items have finished loading regardless of XML section order.
  if (!tilesetNodes.empty() && hooks_.before_tilesets) {
    hooks_.before_tilesets(report);
  }
  for (const pugi::xml_node tilesetNode : tilesetNodes) {
    if (isCancelled()) {
      report.cancelled = true;
      return report;
    }
    reportProgress(60, "Loading tilesets...");
    if (processTilesetsNode(tilesetNode, basePath)) {
      report.loaded_tilesets = true;
    }
  }
  for (const pugi::xml_node paletteNode : paletteNodes) {
    if (isCancelled()) {
      report.cancelled = true;
      return report;
    }
    reportProgress(88, "Loading palettes...");
    if (processPalettesNode(paletteNode, basePath)) {
      report.loaded_palettes = true;
    }
  }

  if (isCancelled()) {
    report.cancelled = true;
    return report;
  }

  if (!pendingPlaceholders_.empty()) {
    (void)TilesetXmlReader::resolvePendingPlaceholders(
        pendingPlaceholders_, tilesetRegistry_, brushRegistry_);
  }
  for (auto *palette : paletteRegistry_.getAllPalettes()) {
    if (palette) {
      palette->syncMergedTilesets();
    }
  }

  report.ok = true;
  reportProgress(100, "Materials loaded");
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
    for (const auto borderNode : root.children()) {
      if (borderNode.type() != pugi::node_element ||
          !Utils::equalsIgnoreCaseAscii(borderNode.name(), "border")) {
        continue;
      }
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
      for (const auto borderItem : borderNode.children()) {
        if (borderItem.type() != pugi::node_element ||
            !Utils::equalsIgnoreCaseAscii(borderItem.name(), "borderitem")) {
          continue;
        }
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
  }, 10, 25, "Loading borders...");
}

void MaterialsXmlReader::processBrushesNode(const pugi::xml_node &node,
                                            const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing brushes section");

  BrushXmlReader reader({&brushRegistry_});

  processIncludes(node, basePath,
                  [&reader](const fs::path &file) { reader.loadFile(file); },
                  25, 55, "Loading brushes...");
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

  for (const auto metaNode : node.children()) {
    if (metaNode.type() != pugi::node_element ||
        !Utils::equalsIgnoreCaseAscii(metaNode.name(), "metaitem")) {
      continue;
    }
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
  reader.setDeferPlaceholderResolution(true);
  bool loadedAny = false;

  processIncludes(node, basePath, [&reader, &loadedAny](const fs::path &file) {
    spdlog::debug("[MaterialsXmlReader] Loading tileset file: {}",
                  Utils::toGenericUtf8Path(file));
    if (reader.loadTilesetFile(file)) {
      loadedAny = true;
    }
  }, 60, 88, "Loading tilesets...");

  if (isCancelled()) {
    return loadedAny;
  }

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

  processIncludes(node, basePath,
                  [&reader, &basePath, &loadedAny](const fs::path &file) {
    spdlog::debug("[MaterialsXmlReader] Loading palette file: {}",
                  Utils::toGenericUtf8Path(file));
    if (reader.load(file, basePath)) {
      loadedAny = true;
    }
  }, 88, 98, "Loading palettes...");
  return loadedAny;
}

void MaterialsXmlReader::reportProgress(int pct, std::string_view stage) {
  const int monotonic = std::max(last_progress_pct_, std::clamp(pct, 0, 100));
  last_progress_pct_ = monotonic;
  if (hooks_.progress) {
    hooks_.progress(monotonic, std::string(stage));
  }
}

void MaterialsXmlReader::processIncludes(
    const pugi::xml_node &node, const fs::path &basePath,
    std::function<void(const fs::path &)> fileProcessor,
    int progressStart, int progressEnd, std::string_view stageLabel) {
  std::vector<fs::path> resolvedFiles;
  const std::string_view sectionName = node.name();
  const bool optionalFolder =
      Utils::equalsIgnoreCaseAscii(sectionName, "tilesets") ||
      Utils::equalsIgnoreCaseAscii(sectionName, "palettes");
  auto &sectionLoadedFiles =
      sectionLoadedFiles_[Utils::toLowerAscii(sectionName)];
  IO::appendMaterialSectionIncludes(node, basePath, sectionName, optionalFolder,
                                    sectionLoadedFiles, resolvedFiles);
  const size_t total = resolvedFiles.size();
  for (size_t i = 0; i < total; ++i) {
    if (isCancelled()) {
      return;
    }
    fileProcessor(resolvedFiles[i]);
    if (progressStart >= 0 && progressEnd >= progressStart && total > 0u) {
      const int pct =
          progressStart +
          static_cast<int>(((progressEnd - progressStart) * (i + 1u)) / total);
      reportProgress(pct, stageLabel);
    }
  }
}

} // namespace MapEditor::Brushes::Xml
