#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

namespace pugi {
class xml_node;
}

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain {
struct CreatureType;
}

namespace MapEditor::Services::Brushes {
class BorderLookupService;
class WallLookupService;
class TableLookupService;
class CarpetLookupService;
} // namespace MapEditor::Services::Brushes

namespace MapEditor::Domain::Tileset {
class TilesetRegistry;
}

namespace MapEditor::Domain::Palette {
class PaletteRegistry;
}

namespace MapEditor::IO {

/**
 * Reads the materials.xml file and orchestrates loading of all material types.
 *
 * materials.xml structure:
 * <materials>
 *   <borders><include folder="borders/"/></borders>
 *   <brushes><include folder="brushes/"/></brushes>
 *   <creatures><include folder="creatures/"/></creatures>
 *   <items><include folder="items/"/></items>
 *   <tilesets><include folder="tilesets/" subfolders="true"/></tilesets>
 *   <palettes><include file="palettes.xml"/></palettes>
 * </materials>
 *
 * Supports:
 * - <include file="path/to/file.xml"/> - Load single file
 * - <include folder="path/to/folder/"/> - Load all XML files in folder
 * - <include folder="path/to/folder/" subfolders="true"/> - Recursive loading
 */
class MaterialsXmlReader {
public:
  struct DataHooks {
    using CreatureVisitor = std::function<void(const Domain::CreatureType &)>;
    std::function<bool(const std::filesystem::path &, const CreatureVisitor &)>
        load_creatures;
    std::function<void(const std::filesystem::path &)> load_items;
  };

  MaterialsXmlReader(Brushes::BrushRegistry &brushRegistry,
                     Domain::Tileset::TilesetRegistry &tilesetRegistry,
                     Domain::Palette::PaletteRegistry &paletteRegistry,
                     Services::Brushes::BorderLookupService *borderLookup,
                     Services::Brushes::WallLookupService *wallLookup,
                     Services::Brushes::TableLookupService *tableLookup,
                     Services::Brushes::CarpetLookupService *carpetLookup,
                     DataHooks hooks = {});

  /**
   * Load all materials from the given materials.xml file.
   * @param path Path to materials.xml
   * @return true if loading succeeded
   */
  bool load(const std::filesystem::path &path);

private:
  // Section processors
  void processBordersNode(const pugi::xml_node &node,
                          const std::filesystem::path &basePath);
  void processBrushesNode(const pugi::xml_node &node,
                          const std::filesystem::path &basePath);
  void processCreaturesNode(const pugi::xml_node &node,
                            const std::filesystem::path &basePath);
  void processItemsNode(const pugi::xml_node &node,
                        const std::filesystem::path &basePath);
  void processTilesetsNode(const pugi::xml_node &node,
                           const std::filesystem::path &basePath);
  void processPalettesNode(const pugi::xml_node &node,
                           const std::filesystem::path &basePath);

  /**
   * Process include directives within a node.
   * @param node Parent node containing include children
   * @param basePath Base path for relative file resolution
   * @param fileProcessor Callback to process each loaded XML file
   */
  void processIncludes(
      const pugi::xml_node &node, const std::filesystem::path &basePath,
      std::function<void(const std::filesystem::path &)> fileProcessor);

  /**
   * Collect all XML files from a folder.
   * @param folder Folder to scan
   * @param recursive Whether to scan subfolders
   * @return List of XML file paths
   */
  std::vector<std::filesystem::path>
  collectXmlFiles(const std::filesystem::path &folder, bool recursive);

  Brushes::BrushRegistry &brushRegistry_;
  Domain::Tileset::TilesetRegistry &tilesetRegistry_;
  Domain::Palette::PaletteRegistry &paletteRegistry_;
  Services::Brushes::BorderLookupService *borderLookup_;
  Services::Brushes::WallLookupService *wallLookup_;
  Services::Brushes::TableLookupService *tableLookup_;
  Services::Brushes::CarpetLookupService *carpetLookup_;
  DataHooks hooks_;
  std::unordered_set<std::string> loadedFiles_; // Prevent circular includes
};

} // namespace MapEditor::IO
