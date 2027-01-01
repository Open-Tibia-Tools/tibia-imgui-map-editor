#pragma once

#include "Brushes/Xml/TilesetXmlReader.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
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
class ItemDefinitionStore;
}

namespace MapEditor::Domain::Tileset {
class TilesetRegistry;
}

namespace MapEditor::Domain::Palette {
class PaletteRegistry;
}

namespace MapEditor::Brushes::Xml {

/**
 * Structured report returned by MaterialsXmlReader::load() and
 * TilesetService::loadMaterials() so callers can fall back per missing section.
 */
struct MaterialsLoadReport {
  bool ok = false;
  bool cancelled = false;
  bool loaded_creatures = false;
  bool loaded_items = false;
  bool loaded_tilesets = false;
  bool loaded_palettes = false;
};

struct MaterialsDataHooks {
  using CreatureVisitor = std::function<void(const Domain::CreatureType &)>;
  std::function<bool(const std::filesystem::path &, const CreatureVisitor &)>
      load_creatures;
  std::function<bool(const std::filesystem::path &)> load_items;
  std::function<void(uint16_t)> on_metaitem;
  std::function<void(const MaterialsLoadReport &)> before_tilesets;
  const Domain::ItemDefinitionStore *item_definitions = nullptr;
  std::function<void(int, const std::string &)> progress;
  std::function<bool()> is_cancelled;
};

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
  using BeforeTilesetsCallback =
      std::function<void(const MaterialsLoadReport &)>;

  using DataHooks = MaterialsDataHooks;

  MaterialsXmlReader(Brushes::BrushRegistry &brushRegistry,
                     Domain::Tileset::TilesetRegistry &tilesetRegistry,
                     Domain::Palette::PaletteRegistry &paletteRegistry,
                     DataHooks hooks = {});

  /**
   * Load all materials from the given materials.xml file.
   * @param path Path to materials.xml
   * @return Structured load report with per-section completion flags
   */
  [[nodiscard]] MaterialsLoadReport load(const std::filesystem::path &path);

  /**
   * Extract any still-unresolved tileset placeholders collected during load().
   */
  [[nodiscard]] std::vector<TilesetXmlReader::PendingPlaceholder>
  takePendingPlaceholders();

private:
  // Section processors
  void processBordersNode(const pugi::xml_node &node,
                          const std::filesystem::path &basePath);
  void processBrushesNode(const pugi::xml_node &node,
                          const std::filesystem::path &basePath);
  bool processCreaturesNode(const pugi::xml_node &node,
                            const std::filesystem::path &basePath);
  bool processItemsNode(const pugi::xml_node &node,
                        const std::filesystem::path &basePath);
  bool processTilesetsNode(const pugi::xml_node &node,
                           const std::filesystem::path &basePath);
  bool processPalettesNode(const pugi::xml_node &node,
                           const std::filesystem::path &basePath);

  /**
   * Process include directives within a node.
   * @param node Parent node containing include children
   * @param basePath Base path for relative file resolution
   * @param fileProcessor Callback to process each loaded XML file
   */
  void processIncludes(
      const pugi::xml_node &node, const std::filesystem::path &basePath,
      std::function<void(const std::filesystem::path &)> fileProcessor,
      int progressStart = -1, int progressEnd = -1,
      std::string_view stageLabel = {});

  [[nodiscard]] bool isCancelled() const noexcept {
    return hooks_.is_cancelled && hooks_.is_cancelled();
  }
  void reportProgress(int pct, std::string_view stage);

  Brushes::BrushRegistry &brushRegistry_;
  Domain::Tileset::TilesetRegistry &tilesetRegistry_;
  Domain::Palette::PaletteRegistry &paletteRegistry_;
  DataHooks hooks_;
  int last_progress_pct_ = 0;
  std::vector<TilesetXmlReader::PendingPlaceholder> pendingPlaceholders_;
  std::unordered_map<std::string, std::unordered_set<std::string>>
      sectionLoadedFiles_;
};

} // namespace MapEditor::Brushes::Xml
