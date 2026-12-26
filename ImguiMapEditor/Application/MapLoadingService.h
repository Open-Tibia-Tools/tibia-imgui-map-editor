#pragma once
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/OtbmSettings.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Utils/PathUtf8.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
}
namespace IO {
class ZoneCodecRegistry;
}
namespace Services {
class TilesetService;
}

namespace AppLogic {

/**
 * Configuration for creating a new map.
 */
struct NewMapConfig {
  std::string map_name;
  uint16_t map_width = Config::Map::DEFAULT_MAP_SIZE;
  uint16_t map_height = Config::Map::DEFAULT_MAP_SIZE;
  uint32_t otbm_version = 2;
  uint32_t items_major = 1;
  uint32_t items_minor = 1;
  std::string description;
  std::optional<Domain::MapFormatProfile> format_profile;
};

/**
 * Result of a map loading operation with full resource ownership.
 * Transfers ownership immediately - no follow-up takeX() calls needed.
 */
struct MapLoadingResult {
  bool success = false;
  std::string error;
  std::vector<std::string> warnings;
  Domain::Position camera_center{0, 0, 7};

  // Resources - ownership transferred to caller
  // NOTE: MapRenderer is NOT included here - use
  // RenderingManager::createRenderer()
  std::unique_ptr<Domain::ChunkedMap> map;
  std::unique_ptr<Services::ClientDataService> client_data;
  std::unique_ptr<Services::SpriteManager> sprite_manager;
};

/**
 * Handles map loading, creation, and client data management.
 *
 * Extracted from Application to separate business logic from orchestration.
 * Uses callbacks for UI updates to maintain decoupling.
 */
class MapLoadingService {
public:
  using ProgressCallback =
      std::function<void(int percent, const std::string &status)>;
  using CameraCenterCallback = std::function<void(const Domain::Position &pos)>;

  MapLoadingService(Services::ClientVersionRegistry &version_registry,
                    Services::ViewSettings &view_settings,
                    MapEditor::Brushes::BrushRegistry &brush_registry,
                    Services::TilesetService &tileset_service,
                    const Services::OtbmSettings &otbm_settings,
                    const IO::ZoneCodecRegistry *zone_codecs = nullptr);

  ~MapLoadingService();

  // Non-copyable
  MapLoadingService(const MapLoadingService &) = delete;
  MapLoadingService &operator=(const MapLoadingService &) = delete;

  void setZoneCodecRegistry(const IO::ZoneCodecRegistry *zone_codecs);
  [[nodiscard]] const IO::ZoneCodecRegistry &zoneCodecs() const noexcept {
    return *zone_codecs_;
  }

  /**
   * Load an existing map from file.
   * @param path Path to OTBM file
   * @param current_client_index Client index (0 for auto-detect)
   * @param pending_path Optional pending map path for client file discovery
   * @return Load result with success/error and camera center
   */
  MapLoadingResult loadMap(const std::filesystem::path &path,
                           uint32_t &current_client_index,
                           const std::filesystem::path &pending_path = {},
                           bool ignore_signatures = false);

  /**
   * Load an existing map from file using existing client data.
   * Use this when loading a second map after client data is already loaded.
   * @param path Path to OTBM file
   * @param existing_client_data Existing client data to use for item type
   * lookup
   * @param existing_sprite_manager Existing sprite manager to reuse
   * @return Load result with map only (client_data/sprite_manager are null)
   */
  MapLoadingResult loadMapWithExistingClientData(
      const std::filesystem::path &path,
      Services::ClientDataService *existing_client_data,
      Services::SpriteManager *existing_sprite_manager);

  /**
   * Load SEC format map using existing client data.
   * Use this when loading a second SEC map after client data is already loaded.
   */
  MapLoadingResult loadSecMapWithExistingClientData(
      const std::filesystem::path &directory,
      Services::ClientDataService *existing_client_data,
      Services::SpriteManager *existing_sprite_manager);

  /**
   * Create a new empty map.
   * @param config New map configuration
   * @param current_client_index Client index to use
   * @return Load result with success/error
   */
  MapLoadingResult createNewMap(const NewMapConfig &config,
                                uint32_t current_client_index);

  /**
   * Create a new empty map reusing existing client data.
   * Use this when creating a new map after client data is already loaded
   * (e.g., editor-state shortcut Ctrl+N).
   * Does NOT reload or destroy the existing ClientDataService.
   */
  MapLoadingResult createNewMapWithExistingClientData(
      const NewMapConfig &config,
      Services::ClientDataService *existing_client_data,
      Services::SpriteManager *existing_sprite_manager);

  /**
   * Load client data (OTB, DAT, SPR) for the specified client index.
   * @param client_index Client index to load
   * @param pending_path Optional path for client file discovery
   * @return true if successful
   */
  bool loadClientData(uint32_t client_index,
                      const std::filesystem::path &pending_path,
                      std::optional<Domain::ItemDataSource> source_override = std::nullopt,
                      bool ignore_signatures = false);

  /**
   * Load SEC format map from directory.
   * @param directory Folder containing *.sec files
   * @param current_client_index Client index (must match items.srv)
   * @return Load result
   */
  MapLoadingResult loadSecMap(const std::filesystem::path &directory,
                              uint32_t current_client_index);

private:
  Domain::Position findCameraCenter() const;

  bool validateClientFiles(uint32_t client_index,
                           const Domain::ClientVersion &version_info,
                           Domain::ItemDataSource effective_source,
                           const std::filesystem::path &data_root,
                           std::filesystem::path &final_metadata_path_out) const;

  void loadMaterialsAndOverrides(const Domain::ClientVersion &version_info,
                                 const std::filesystem::path &map_dir,
                                 const std::filesystem::path &client_path,
                                 const std::filesystem::path &version_data_path,
                                 const std::filesystem::path &data_root);

  void syncBrushAndCreatureBindings();
  void syncCreatureBrushesAndTilesets(
      const Services::ClientDataService &client_data);

  MapLoadingResult loadSecMapCore(const std::filesystem::path &directory,
                                  Services::ClientDataService &client_data);

  bool tryLoadCreatures(Services::ClientDataService &client_data,
                        const std::filesystem::path &map_dir,
                        const std::filesystem::path &client_path,
                        const std::filesystem::path &version_data_path);
  bool tryLoadItems(const std::filesystem::path &map_dir,
                    const std::filesystem::path &client_path,
                    const std::filesystem::path &version_data_path,
                    const std::filesystem::path &custom_items_xml_path = {});

  void loadSidecars(const std::filesystem::path &otbm_path,
                    Domain::ChunkedMap &map,
                    Services::ClientDataService *client_data,
                    std::vector<std::string> &warnings);

  int loadSpawnSidecars(const std::filesystem::path &dir,
                        const std::string &stem,
                        Domain::ChunkedMap &map,
                        Domain::SpawnStorageMode spawn_mode,
                        std::vector<std::string> &warnings);

  void loadHouseSidecar(const std::filesystem::path &dir,
                        const std::string &stem,
                        Domain::ChunkedMap &map,
                        std::vector<std::string> &warnings);

  void loadZoneSidecars(const std::filesystem::path &otbm_path,
                        const std::filesystem::path &dir,
                        const std::string &stem,
                        Domain::ChunkedMap &map,
                        Domain::SpawnStorageMode detected_spawn_mode,
                        std::vector<std::string> &warnings);

  void loadWaypoints(const std::filesystem::path &otbm_path,
                     Domain::ChunkedMap &map,
                     std::vector<std::string> &warnings);

  template <typename LoaderFunc>
  bool tryLoadResource(const std::filesystem::path &filename,
                       const std::filesystem::path &map_dir,
                       const std::filesystem::path &client_path,
                       LoaderFunc loader) {
    struct SearchLocation {
      std::filesystem::path path;
      std::string_view message_format;
    };

    std::vector<SearchLocation> search_locations;
    if (!map_dir.empty()) {
      search_locations.push_back(
          {map_dir / filename, "Loaded {} from map directory"});
    }
    if (!client_path.empty()) {
      search_locations.push_back(
          {client_path / filename, "Loaded {} from client directory"});
    }
    const auto bundled_root = Services::StoragePaths::getBundledDataDir();
    if (!bundled_root.empty()) {
      search_locations.push_back(
          {bundled_root / filename, "Loaded bundled {}"});
    } else {
      search_locations.push_back(
          {std::filesystem::path("data") / filename, "Loaded bundled {}"});
    }

    for (const auto &loc : search_locations) {
      std::error_code ec;
      if (std::filesystem::exists(loc.path, ec) && !ec && loader(loc.path)) {
        spdlog::info(fmt::runtime(loc.message_format),
                     Utils::fromUtf8Path(filename));
        return true;
      }
    }

    return false;
  }

  Services::ClientVersionRegistry &version_registry_;
  Services::ViewSettings &view_settings_;
  MapEditor::Brushes::BrushRegistry &brush_registry_;
  Services::TilesetService &tileset_service_;
  const Services::OtbmSettings &otbm_settings_;
  std::unique_ptr<IO::ZoneCodecRegistry> owned_zone_codecs_;
  const IO::ZoneCodecRegistry *zone_codecs_ = nullptr;

  bool last_has_ext_spawn_npc_file_ = false;
  bool last_saw_canary_zones_ = false;
  bool last_saw_tfs_zones_ = false;
  std::vector<std::string> last_seen_custom_zones_;

  // Temporary storage during loading (moved to result after load completes)
  std::unique_ptr<Domain::ChunkedMap> current_map_;
  std::unique_ptr<Services::ClientDataService> client_data_service_;
  std::unique_ptr<Services::SpriteManager> sprite_manager_;
};

} // namespace AppLogic
} // namespace MapEditor
