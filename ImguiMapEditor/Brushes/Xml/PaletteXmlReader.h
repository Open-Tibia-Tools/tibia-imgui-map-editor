#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace pugi {
class xml_node;
}

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain::Tileset {
class Tileset;
class TilesetRegistry;
}

namespace MapEditor::Domain::Palette {
class PaletteRegistry;
}

namespace MapEditor::Brushes::Xml {

/**
 * Reads palette definitions from palettes.xml.
 *
 * palettes.xml structure:
 * <palettes>
 *   <palette name="Boss Encounters">
 *     <tileset>
 *       <include file="tilesets/creatures/Bosses.xml"/>
 *       <include file="tilesets/creatures/Magic.xml"/>
 *     </tileset>
 *   </palette>
 *   <palette name="All Creatures">
 *     <tileset>
 *       <include folder="tilesets/creatures/"/>
 *     </tileset>
 *   </palette>
 * </palettes>
 */
class PaletteXmlReader {
public:
  PaletteXmlReader(Domain::Tileset::TilesetRegistry &tilesetRegistry,
                   Domain::Palette::PaletteRegistry &paletteRegistry,
                   Brushes::BrushRegistry *brushRegistry = nullptr);

  /**
   * Load palettes from the given XML file.
   * @param path Path to palettes.xml (or a split file under palettes/)
   * @param fallbackBasePath Optional data-pack root used when a relative
   *   include inside a split palettes/*.xml file is not found under path's parent
   * @return true if loading succeeded
   */
  bool load(const std::filesystem::path &path,
            const std::filesystem::path &fallbackBasePath = {});

private:
  /**
   * Parse a single <palette> node and register it.
   */
  void parsePaletteNode(const pugi::xml_node &node,
                        const std::filesystem::path &basePath,
                        const std::filesystem::path &fallbackBasePath,
                        const std::filesystem::path &sourceFile);

  /**
   * Process <tileset><include .../></tileset> children.
   * Resolves concrete tileset instances from includes.
   */
  std::vector<Domain::Tileset::Tileset *>
  processTilesetIncludes(const pugi::xml_node &tilesetNode,
                         const std::filesystem::path &basePath,
                         const std::filesystem::path &fallbackBasePath);

  /**
   * Extract tileset name from an XML file.
   * Returns empty string if not a valid tileset file.
   */
  std::string getTilesetNameFromFile(const std::filesystem::path &file);

  Domain::Tileset::TilesetRegistry &tileset_registry_;
  Domain::Palette::PaletteRegistry &palette_registry_;
  Brushes::BrushRegistry *brush_registry_ = nullptr;
};

} // namespace MapEditor::Brushes::Xml
