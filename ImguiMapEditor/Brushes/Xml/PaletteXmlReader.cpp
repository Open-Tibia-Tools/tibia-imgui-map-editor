#include "PaletteXmlReader.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Brushes/Xml/BrushXmlCommon.h"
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

bool PaletteXmlReader::load(const fs::path &path) {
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
  for (pugi::xml_node paletteNode : root.children("palette")) {
    parsePaletteNode(paletteNode, basePath, path);
    paletteCount++;
  }

  spdlog::info("[PaletteXmlReader] Loaded {} palettes from {}", paletteCount,
               Utils::toGenericUtf8Path(path));
  return true;
}

void PaletteXmlReader::parsePaletteNode(const pugi::xml_node &node,
                                        const fs::path &basePath,
                                        const fs::path &sourceFile) {
  std::string name = node.attribute("name").as_string();
  if (name.empty()) {
    spdlog::warn("[PaletteXmlReader] Skipping palette with empty name");
    return;
  }

  // Check if palette already exists - use injected registry
  if (palette_registry_.getPalette(name)) {
    spdlog::warn("[PaletteXmlReader] Palette '{}' already exists, skipping",
                 name);
    return;
  }

  auto palette = std::make_unique<Palette>(name);
  palette->setSourceFile(sourceFile);

  // Process <tileset> children
  const bool isCollectionPalette =
      equalsIgnoreCaseAscii(name, "collection") ||
      equalsIgnoreCaseAscii(name, "collections");
  for (pugi::xml_node tilesetNode : node.children("tileset")) {
    auto tilesets = processTilesetIncludes(tilesetNode, basePath);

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

  spdlog::info("[PaletteXmlReader] Registered palette '{}' with {} tilesets",
               name, palette->getTilesetCount());
  palette_registry_.registerPalette(std::move(palette));
}

std::vector<Tileset *>
PaletteXmlReader::processTilesetIncludes(const pugi::xml_node &tilesetNode,
                                         const fs::path &basePath) {
  std::vector<Tileset *> tilesets;

  for (pugi::xml_node include : tilesetNode.children("include")) {
    // Check for file include
    std::string file = include.attribute("file").as_string();
    if (!file.empty()) {
      const fs::path filePath = basePath / Utils::toUtf8Path(file);

      // Check if specific tileset attribute is set
      std::string specificTileset = include.attribute("tileset").as_string();
      if (!specificTileset.empty()) {
        if (auto *tileset = tileset_registry_.getTileset(specificTileset)) {
          tilesets.push_back(tileset);
        }
        continue;
      }

      if (auto *tileset = tileset_registry_.getTilesetBySourceFile(
              Utils::safeAbsolutePath(filePath))) {
        tilesets.push_back(tileset);
        continue;
      }

      // Fallback for legacy callers that only registered by display name.
      std::string name = getTilesetNameFromFile(filePath);
      if (!name.empty()) {
        if (auto *tileset = tileset_registry_.getTileset(name)) {
          tilesets.push_back(tileset);
        }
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
        for (const auto &xmlFile : files) {
          if (auto *tileset = tileset_registry_.getTilesetBySourceFile(
                  Utils::safeAbsolutePath(xmlFile))) {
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
  std::error_code ec;
  if (!fs::exists(file, ec) || ec) {
    spdlog::warn("[PaletteXmlReader] File not found: {}",
                 Utils::toGenericUtf8Path(file));
    return "";
  }

  pugi::xml_document doc;
  if (!doc.load_file(file.c_str())) {
    spdlog::warn("[PaletteXmlReader] Failed to parse: {}",
                 Utils::toGenericUtf8Path(file));
    return "";
  }

  // Look for <tileset name="..."> root element
  pugi::xml_node tileset = doc.child("tileset");
  if (tileset) {
    return tileset.attribute("name").as_string();
  }

  return "";
}

} // namespace MapEditor::Brushes::Xml
