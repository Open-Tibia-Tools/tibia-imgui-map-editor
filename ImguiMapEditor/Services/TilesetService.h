#pragma once

#include "Domain/CreatureType.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Brushes/Xml/MaterialsXmlReader.h"
#include "Brushes/Xml/TilesetXmlReader.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Services {

class ClientDataService;

struct MaterialsLoadOptions {
  bool skip_bundled_items = false;
  bool skip_bundled_creatures = false;
  // When true, caller already cleared TilesetService and BrushRegistry on the
  // main thread and BrushRegistry::clientData_ must stay null until commit.
  bool precleared = false;
  ClientDataService *target_client_data = nullptr;
  std::function<void(int, const std::string &)> progress;
  std::function<bool()> is_cancelled;
};

/**
 * Service responsible for loading and managing tilesets and palettes.
 *
 * This service:
 * - Owns the TilesetRegistry and PaletteRegistry
 * - Loads individual tileset XML files from a directory
 * - Loads palettes from palettes.xml
 * - Provides access to registries via dependency injection
 */
class TilesetService {
public:
  explicit TilesetService(MapEditor::Brushes::BrushRegistry &brushRegistry);
  ~TilesetService();

  // Non-copyable
  TilesetService(const TilesetService &) = delete;
  TilesetService &operator=(const TilesetService &) = delete;

  /**
   * Load tilesets from a data directory.
   * Looks for tileset XML files in dataPath/tilesets/
   *
   * @param dataPath Root data path (contains tilesets/ folder)
   * @return true if at least one tileset was loaded
   */
  bool loadTilesets(const std::filesystem::path &dataPath,
                    const ClientDataService *targetClientData = nullptr);

  /**
   * Load palettes from palettes.xml.
   * Must be called AFTER loadTilesets() since palettes reference tilesets.
   *
   * @param dataPath Root data path (contains palettes.xml)
   * @return true if palettes were loaded successfully
   */
  bool loadPalettes(const std::filesystem::path &dataPath);

  /**
   * Load the full materials graph rooted at materials.xml.
   * This loads border templates, brushes, creatures, items, tilesets, and
   * palettes in reference order, invoking optional beforeTilesets right before
   * tilesets filter against ItemDefinitionStore.
   */
  [[nodiscard]] ::MapEditor::Brushes::Xml::MaterialsLoadReport loadMaterials(
      const std::filesystem::path &dataPath,
      ::MapEditor::Brushes::Xml::MaterialsXmlReader::BeforeTilesetsCallback
          beforeTilesets = {},
      MaterialsLoadOptions options = {});

  /**
   * Resolve any pending PlaceholderBrush entries across loaded tilesets
   * (for example, after custom map/client creatures.xml definitions load).
   * @return Number of placeholders resolved.
   */
  size_t resolveAllPlaceholders();

  /**
   * Ensure the "Creature" palette and a named tileset within it (e.g.
   * "Imported", "Monsters", "NPCs") exist for dynamic creature/NPC brushes.
   */
  Domain::Tileset::Tileset *ensureCreatureTileset(std::string_view tilesetName);

  /**
   * Upsert CreatureBrushes for all creatures and append any unassigned brushes
   * into the "Creature" palette ("Monsters"/"NPCs" when `splitCreatures` is
   * true, "Others" when false, or "Imported" for overrides, OT XML imports,
   * and missing map creatures).
   * @return Number of new tileset entries added.
   */
  size_t syncUnassignedCreatureBrushes(
      const std::vector<std::unique_ptr<Domain::CreatureType>> &creatures,
      bool splitCreatures = false);

  [[nodiscard]] uint64_t getCatalogRevision() const noexcept {
    return catalogRevision_;
  }

  void clear();

  void setClientDataService(ClientDataService *clientData) {
    clientData_ = clientData;
  }

  /**
   * Check if tilesets have been loaded.
   */
  bool isLoaded() const { return loaded_; }

  /**
   * Get the tileset registry (for dependency injection).
   */
  Domain::Tileset::TilesetRegistry &getTilesetRegistry() {
    return tilesetRegistry_;
  }
  const Domain::Tileset::TilesetRegistry &getTilesetRegistry() const {
    return tilesetRegistry_;
  }

  /**
   * Get the palette registry (for dependency injection).
   */
  Domain::Palette::PaletteRegistry &getPaletteRegistry() {
    return paletteRegistry_;
  }
  const Domain::Palette::PaletteRegistry &getPaletteRegistry() const {
    return paletteRegistry_;
  }

private:
  MapEditor::Brushes::BrushRegistry &brushRegistry_;
  Domain::Tileset::TilesetRegistry tilesetRegistry_;
  Domain::Palette::PaletteRegistry paletteRegistry_;
  std::vector<::MapEditor::Brushes::Xml::TilesetXmlReader::PendingPlaceholder>
      pendingPlaceholders_;
  ClientDataService *clientData_ = nullptr;
  uint64_t catalogRevision_ = 0;
  bool loaded_ = false;
};

} // namespace MapEditor::Services
