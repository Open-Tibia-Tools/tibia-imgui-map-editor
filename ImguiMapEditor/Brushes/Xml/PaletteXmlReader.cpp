#include "PaletteXmlReader.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Brushes/Xml/BrushXmlCommon.h"
#include "IO/MaterialIncludeResolver.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor::Brushes::Xml {

namespace fs = std::filesystem;
using namespace Domain::Palette;
using namespace Domain::Tileset;

PaletteXmlReader::PaletteXmlReader(
    Domain::Tileset::TilesetRegistry &tilesetRegistry,
    Domain::Palette::PaletteRegistry &paletteRegistry,
    Brushes::BrushRegistry *brushRegistry)
    : tileset_registry_(tilesetRegistry), palette_registry_(paletteRegistry),
      brush_registry_(brushRegistry) {}

bool PaletteXmlReader::load(const fs::path &path,
                            const fs::path &fallbackBasePath) {
  std::error_code ec;
  if (!fs::exists(path, ec) || ec) {
    spdlog::error("[PaletteXmlReader] File not found: {}",
                  Utils::toGenericUtf8Path(path));
    return false;
  }

  pugi::xml_document doc;
  std::string error;
  pugi::xml_node root = IO::XmlUtils::loadXmlFile(path, "palettes", doc, error);

  if (!root) {
    spdlog::error("[PaletteXmlReader] {}", error);
    return false;
  }

  const fs::path basePath = path.parent_path();

  int paletteCount = 0;
  for (pugi::xml_node paletteNode : root.children()) {
    if (paletteNode.type() != pugi::node_element ||
        !Utils::equalsIgnoreCaseAscii(paletteNode.name(), "palette")) {
      continue;
    }
    parsePaletteNode(paletteNode, basePath, fallbackBasePath, path);
    paletteCount++;
  }

  spdlog::info("[PaletteXmlReader] Loaded {} palettes from {}", paletteCount,
               Utils::toGenericUtf8Path(path));
  return true;
}

void PaletteXmlReader::parsePaletteNode(const pugi::xml_node &node,
                                        const fs::path &basePath,
                                        const fs::path &fallbackBasePath,
                                        const fs::path &sourceFile) {
  std::string name = node.attribute("name").as_string();
  if (name.empty()) {
    spdlog::warn("[PaletteXmlReader] Skipping palette with empty name");
    return;
  }

  // Merge into an existing palette (case-insensitive) when split across files
  // instead of silently dropping the second file's tilesets.
  Palette *palette = palette_registry_.getPalette(name);
  const bool created = (palette == nullptr);
  std::unique_ptr<Palette> owned;
  if (created) {
    owned = std::make_unique<Palette>(name);
    owned->setSourceFile(sourceFile);
    palette = owned.get();
  }

  // Process <tileset> children
  const bool isCollectionPalette =
      equalsIgnoreCaseAscii(name, "collection") ||
      equalsIgnoreCaseAscii(name, "collections");
  for (pugi::xml_node tilesetNode : node.children()) {
    if (tilesetNode.type() != pugi::node_element ||
        !Utils::equalsIgnoreCaseAscii(tilesetNode.name(), "tileset")) {
      continue;
    }
    auto tilesets =
        processTilesetIncludes(tilesetNode, basePath, fallbackBasePath);

    for (auto *tileset : tilesets) {
      if (tileset) {
        if (isCollectionPalette && brush_registry_) {
          for (const Core::BrushId brushId : tileset->getBrushIds()) {
            if (auto *brush = brush_registry_->getMutableBrush(brushId);
                brush && brush->getType() != Brushes::BrushType::Placeholder) {
              brush->setCollection();
            }
          }
        }
        palette->addTileset(tileset);
        spdlog::debug("[PaletteXmlReader] Added tileset '{}' to palette '{}'",
                      tileset->getName(), name);
      } else {
        spdlog::warn("[PaletteXmlReader] Encountered null tileset for palette '{}'",
                     name);
      }
    }
  }

  if (palette->isEmpty()) {
    spdlog::warn("[PaletteXmlReader] Palette '{}' has no tilesets", name);
  }

  if (created) {
    spdlog::info("[PaletteXmlReader] Registered palette '{}' with {} tilesets",
                 name, palette->getTilesetCount());
    palette_registry_.registerPalette(std::move(owned));
  } else {
    spdlog::info("[PaletteXmlReader] Merged palette '{}' (now {} tilesets)",
                 name, palette->getTilesetCount());
  }
}

std::vector<Tileset *>
PaletteXmlReader::processTilesetIncludes(const pugi::xml_node &tilesetNode,
                                         const fs::path &basePath,
                                         const fs::path &fallbackBasePath) {
  std::vector<Tileset *> tilesets;

  for (pugi::xml_node include : tilesetNode.children()) {
    if (include.type() != pugi::node_element ||
        !Utils::equalsIgnoreCaseAscii(include.name(), "include")) {
      continue;
    }
    // Check for file include
    std::string file = include.attribute("file").as_string();
    if (!file.empty()) {
      if (!IO::isSafeMaterialIncludePath(file)) {
        spdlog::warn("[PaletteXmlReader] Ignored unsafe include file: {}",
                     file);
        continue;
      }
      const fs::path rel = Utils::toUtf8Path(file);
      fs::path filePath = basePath / rel;
      std::error_code ec;
      if ((!fs::is_regular_file(filePath, ec) || ec) &&
          !fallbackBasePath.empty()) {
        ec.clear();
        const fs::path alt = fallbackBasePath / rel;
        if (fs::is_regular_file(alt, ec) && !ec) {
          filePath = alt;
        }
      }
      ec.clear();
      if (!fs::is_regular_file(filePath, ec) || ec) {
        spdlog::warn("[PaletteXmlReader] Missing tileset include file: {}",
                     Utils::toGenericUtf8Path(filePath));
        continue;
      }

      // Check if specific tileset attribute is set
      std::string specificTileset = include.attribute("tileset").as_string();
      if (!specificTileset.empty()) {
        if (auto *bySource = tileset_registry_.getTilesetBySourceFile(filePath);
            bySource &&
            Utils::equalsIgnoreCaseAscii(bySource->getName(), specificTileset)) {
          tilesets.push_back(bySource);
          continue;
        }
        if (auto *tileset = tileset_registry_.getTileset(specificTileset)) {
          tilesets.push_back(tileset);
        } else {
          spdlog::warn(
              "[PaletteXmlReader] Tileset '{}' from '{}' was not found",
              specificTileset, Utils::toGenericUtf8Path(filePath));
        }
        continue;
      }

      if (auto *tileset = tileset_registry_.getTilesetBySourceFile(filePath)) {
        tilesets.push_back(tileset);
        continue;
      }

      // Fallback for legacy callers that only registered by display name.
      std::string name = getTilesetNameFromFile(filePath);
      if (!name.empty()) {
        if (auto *tileset = tileset_registry_.getTileset(name)) {
          tilesets.push_back(tileset);
          continue;
        }
      }
      spdlog::warn("[PaletteXmlReader] Could not resolve tileset include: {}",
                   Utils::toGenericUtf8Path(filePath));
      continue;
    }

    // Check for folder include
    std::string folder = include.attribute("folder").as_string();
    if (!folder.empty()) {
      if (!IO::isSafeMaterialIncludePath(folder)) {
        spdlog::warn("[PaletteXmlReader] Ignored unsafe include folder: {}",
                     folder);
        continue;
      }
      const fs::path rel = Utils::toUtf8Path(folder);
      fs::path chosenBase = basePath;
      fs::path folderPath = basePath / rel;
      std::error_code ec;
      if ((!fs::is_directory(folderPath, ec) || ec) &&
          !fallbackBasePath.empty()) {
        ec.clear();
        const fs::path alt = fallbackBasePath / rel;
        if (fs::is_directory(alt, ec) && !ec) {
          chosenBase = fallbackBasePath;
          folderPath = alt;
        }
      }
      if (Utils::pathComparisonKey(folderPath) ==
          Utils::pathComparisonKey(chosenBase)) {
        spdlog::warn(
            "[PaletteXmlReader] Ignored include folder collapsing to base dir: {}",
            folder);
        continue;
      }
      const bool recursive = include.attribute("subfolders").as_bool(false);

      ec.clear();
      if (fs::exists(folderPath, ec) && !ec &&
          fs::is_directory(folderPath, ec) && !ec) {
        auto files = IO::XmlUtils::collectXmlFiles(folderPath, recursive);
        for (const auto &xmlFile : files) {
          if (auto *tileset =
                  tileset_registry_.getTilesetBySourceFile(xmlFile)) {
            tilesets.push_back(tileset);
            continue;
          }

          std::string name = getTilesetNameFromFile(xmlFile);
          if (!name.empty()) {
            if (auto *tileset = tileset_registry_.getTileset(name)) {
              tilesets.push_back(tileset);
            }
          }
        }
      }
    }
  }

  return tilesets;
}

std::string PaletteXmlReader::getTilesetNameFromFile(const fs::path &file) {
  pugi::xml_document doc;
  std::string error;
  const pugi::xml_node tileset =
      IO::XmlUtils::loadXmlFile(file, "tileset", doc, error);
  if (!tileset) {
    spdlog::warn("[PaletteXmlReader] {}", error);
    return "";
  }
  return tileset.attribute("name").as_string();
}

} // namespace MapEditor::Brushes::Xml
