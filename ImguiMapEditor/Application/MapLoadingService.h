#pragma once

#include "Application/MapClientDataSynchronizer.h"
#include "Application/MapLoadingTypes.h"
#include "Application/MapSidecarLoader.h"
#include "Application/NewMapFactory.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ViewSettings.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
}
namespace Domain {
class ClientVersion;
}
namespace IO {
struct OtbmResult;
class ZoneCodecRegistry;
}
namespace Services {
class TilesetService;
}

namespace AppLogic {

/**
 * Orchestrates map loading (OTBM and SEC), new map creation, and client data
 * bootstrapping by coordinating dedicated collaborators:
 * - MapClientDataSynchronizer (client files, materials/XML overrides, bindings)
 * - MapSidecarLoader (spawns/monsters/npcs, houses, zones, waypoints)
 * - NewMapFactory (new map construction, format profile & zone store setup)
 */
class MapLoadingService {
public:
  using ProgressCallback =
      std::function<void(int percent, const std::string &status)>;

  MapLoadingService(Services::ClientVersionRegistry &version_registry,
                    Services::ViewSettings &view_settings,
                    MapEditor::Brushes::BrushRegistry &brush_registry,
                    Services::TilesetService &tileset_service,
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
   * @return Load result with map only (client_data/sprite_manager are null)
   */
  MapLoadingResult loadMapWithExistingClientData(
      const std::filesystem::path &path,
      Services::ClientDataService *existing_client_data);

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
  MapLoadingResult createNewMap(const Domain::NewMapConfig &config,
                                uint32_t current_client_index);

  /**
   * Create a new empty map reusing existing client data.
   * Use this when creating a new map after client data is already loaded
   * (e.g., editor-state shortcut Ctrl+N).
   * Does NOT reload or destroy the existing ClientDataService.
   */
  MapLoadingResult createNewMapWithExistingClientData(
      const Domain::NewMapConfig &config,
      Services::ClientDataService *existing_client_data,
      Services::SpriteManager *existing_sprite_manager);

  /**
   * Load client data (OTB, DAT, SPR) for the specified client index.
   * @param client_index Client index to load
   * @param pending_path Optional path for client file discovery
   * @return true if successful
   */
  bool loadClientData(
      uint32_t client_index,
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
  struct OtbmCoreLoadRequest {
    const std::filesystem::path &path;
    const IO::OtbmResult &header;
    Services::ClientDataService *client_data = nullptr;
    const Domain::ClientVersion *client_version = nullptr;
    uint32_t map_client_version = 0;
    bool load_map_local_creatures = false;
  };

  [[nodiscard]] MapLoadingResult loadOtbmMapCore(
      const OtbmCoreLoadRequest &request) const;

  [[nodiscard]] MapLoadingResult loadSecMapCore(
      const std::filesystem::path &directory,
      Services::ClientDataService &client_data) const;

  void resetLoadedClientData();

  Services::ClientVersionRegistry &version_registry_;
  MapEditor::Brushes::BrushRegistry &brush_registry_;
  std::unique_ptr<IO::ZoneCodecRegistry> owned_zone_codecs_;
  const IO::ZoneCodecRegistry *zone_codecs_ = nullptr;

  MapClientDataSynchronizer client_data_sync_;
  MapSidecarLoader sidecar_loader_;
  NewMapFactory new_map_factory_;

  // Temporary storage during loading (moved to result after load completes).
  // Declared with client_data_service_ before sprite_manager_ so destruction
  // tears down SpriteManager before the SpriteSource it references.
  std::unique_ptr<Services::ClientDataService> client_data_service_;
  std::unique_ptr<Services::SpriteManager> sprite_manager_;
};

} // namespace AppLogic
} // namespace MapEditor
