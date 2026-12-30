#pragma once
#include "Application/MapLoadingService.h"
#include "Application/MapTabManager.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/IFileDialogService.h"
#include "Core/IStartupMapOperations.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MapFormatProfile.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/RecentLocationsService.h"
#include "UI/Dialogs/MapCompatibilityPopup.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace MapEditor {
class ClientVersionManager;
namespace IO {
class ZoneCodecRegistry;
}
namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class StoragePaths;
class TilesetService;
} // namespace Services
namespace Brushes {
class BrushRegistry;
}
namespace AppLogic {
class MapCompatibilityCoordinator;
class MapConversionHandler;
class MapSaveCoordinator;
} // namespace AppLogic

namespace AppLogic {

/**
 * Orchestrates map lifecycle operations: opening (OTBM, SEC, recent, deferred),
 * creating new maps, saving (via MapSaveCoordinator), compatibility checks
 * (via MapCompatibilityCoordinator), and ID/format conversions (via
 * MapConversionHandler).
 */
class MapOperationHandler : public Core::IStartupMapOperations {
public:
  // Callback types for results
  // NOTE: Renderer not included - caller uses
  // RenderingManager::createRenderer()
  using MapLoadedCallback = std::function<void(
      std::unique_ptr<Domain::ChunkedMap> map,
      std::unique_ptr<Services::ClientDataService> client_data,
      std::unique_ptr<Services::SpriteManager> sprite_manager,
      const Domain::Position &camera_center)>;

  using SessionID = EditorSession::SessionID;

  MapOperationHandler(Services::ConfigService &config,
                      Services::ClientVersionRegistry &versions,
                      Services::RecentLocationsService &recent_locations,
                      AppLogic::MapTabManager &tab_manager,
                      Brushes::BrushRegistry &brush_registry,
                      Services::TilesetService &tileset_service,
                      Core::UserFeedback::IOperationRunner &operation_runner);

  // Destructor must be declared here and defined in .cpp due to
  // forward-declared unique_ptr members
  ~MapOperationHandler() override;

  // Modern map operations (direct, no dialog state)
  void handleOpenMap();   // Opens file browser
  void handleSaveMap();   // Saves active map
  void saveSessionAsync(SessionID session_id, std::function<void(bool)> cb);
  void handleSaveAsMap(); // Save as dialog
  void handleSaveAllMaps();
  void saveAllModifiedAsync(std::function<void(bool)> cb);
  void handleSaveConvertedCopy(
      SessionID session_id, const Domain::MapFormatProfile &target_profile,
      uint32_t items_major, uint32_t items_minor,
      bool remap_fluid_subtypes = false,
      std::function<void(bool accepted)> on_dialog_resolved = nullptr);
  void handleOpenRecentMap(const std::filesystem::path &path, uint32_t index,
                           bool ignore_signatures = false,
                           bool skip_compat_check = false) override;

  /**
   * Create a new map directly and load it into the editor.
   * Called from editor-state shortcut (Ctrl+N / Menu / Ribbon).
   * Creates an unnamed map with header data copied from the current map.
   */
  void handleNewMapDirect(const Domain::NewMapConfig &config);

  /**
   * Create a new map and save it to disk without loading into editor.
   * Called from StartupDialog's New Map dialog (Option B flow).
   * Returns true if save succeeded.
   */
  bool createAndSaveNewMap(const Domain::NewMapConfig &config,
                           const std::filesystem::path &save_path) override;

  /**
   * Open a SEC map directly.
   * Called from StartupController after OpenSecMap modal is confirmed.
   */
  void handleOpenSecMapDirect(const std::filesystem::path &sec_folder,
                              uint32_t index);

  /**
   * Open a SEC map from the File menu (Editor state).
   * Handles folder picking and client auto-matching, then delegates to
   * handleOpenSecMapDirect.
   */
  void handleOpenSecMapBrowse();
  void handleOpenSecMapFromMenu(const std::filesystem::path &folder);

  // ID conversion operations
  void handleConvertToServerId();
  void handleConvertToClientId();

  // Callbacks
  void setMapLoadedCallback(MapLoadedCallback callback) {
    on_map_loaded_ = std::move(callback);
  }
  void setStartupLoadErrorCallback(std::function<void(std::string_view)> cb) {
    on_startup_load_error_ = std::move(cb);
  }
  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *sink) noexcept;
  void setAppSettings(const Services::AppSettings *app_settings) noexcept;
  void setStoragePaths(Services::StoragePaths storage_paths) noexcept;
  void setIsTabMutationFrozenCallback(std::function<bool()> cb);
  void cancelPendingDialogs() noexcept;
  [[nodiscard]] static std::string
  formatMissingClientReason(const Domain::ClientVersion *cv, uint32_t index,
                            const std::filesystem::path &data_root);
  [[nodiscard]] std::optional<Domain::FluidMapping>
  getDetectedFluidMapping() const noexcept override;

  const std::filesystem::path &getPendingMapPath() const {
    return pending_map_path_;
  }
  uint32_t getCurrentVersion() const { return current_client_index_; }

  // Dependencies needed by Application after load
  void setExistingResources(Services::ClientDataService *client_data,
                            Services::SpriteManager *sprite_manager);
  void setClientVersionManager(ClientVersionManager *version_manager);
  void setZoneCodecRegistry(const IO::ZoneCodecRegistry *zone_codecs);
  [[nodiscard]] const IO::ZoneCodecRegistry *
  getZoneCodecRegistry() const noexcept;
  void setFileDialogService(Core::IFileDialogService *service) noexcept;

  // Second map loading with compatibility check
  void handleSecondMapOpen(const std::filesystem::path &path);
  UI::MapCompatibilityResult checkMapCompatibility(
      uint32_t map_items_major, uint32_t map_items_minor,
      uint32_t map_otbm_version = 0,
      const Domain::MapFormatProfile *incoming_profile = nullptr);

  // Compatibility popup for incompatible maps
  UI::MapCompatibilityPopup &getCompatibilityPopup();

  // Deferred map loading (to avoid mid-frame state changes)
  void requestDeferredMapLoad(const std::filesystem::path &path,
                              uint32_t index,
                              bool ignore_signatures = false);
  void processPendingMapLoad();
  bool hasPendingMapLoad() const { return deferred_load_pending_; }

private:
  [[nodiscard]] bool tryFocusAlreadyOpenMap(const std::filesystem::path &path);
  void loadMapFromPath(const std::filesystem::path &path, uint32_t index,
                       bool ignore_signatures = false);
  void finalizeLoadedOtbm(const std::filesystem::path &path,
                          uint32_t resolved_client_index,
                          MapLoadingResult result,
                          size_t missing_creatures_before);
  void finalizeLoadedSec(const std::filesystem::path &sec_folder,
                         uint32_t resolved_client_index,
                         MapLoadingResult result);
  void finalizeCreatedNewMap(const Domain::NewMapConfig &config,
                             uint32_t resolved_client_index,
                             MapLoadingResult result);
  void transferNewResources(MapLoadingResult result);
  void reportLoadError(std::string title, std::string message);

  // Dependencies (not owned)
  Services::ConfigService &config_;
  Services::ClientVersionRegistry &versions_;
  Services::RecentLocationsService &recent_locations_;
  AppLogic::MapTabManager &tab_manager_;
  Core::UserFeedback::IOperationRunner &operation_runner_;

  // State (declared before owned collaborators that borrow references to it)
  std::filesystem::path pending_map_path_;
  uint32_t current_client_index_ = 0;

  // Existing resources (not owned, for reuse check)
  Services::ClientDataService *existing_client_data_ = nullptr;
  Services::SpriteManager *existing_sprite_manager_ = nullptr;
  ClientVersionManager *version_manager_ = nullptr;

  // Deferred map load state (to avoid mid-frame state changes)
  bool deferred_load_pending_ = false;
  std::filesystem::path deferred_load_path_;
  uint32_t deferred_load_index_ = 0;
  bool deferred_load_ignore_signatures_ = false;

  // Owned collaborators (loading_service_ declared first so
  // save_coordinator_ and compatibility_ can safely borrow references until
  // destroyed)
  std::unique_ptr<MapLoadingService> loading_service_;
  std::unique_ptr<MapConversionHandler> conversion_handler_;
  std::unique_ptr<MapSaveCoordinator> save_coordinator_;
  std::unique_ptr<MapCompatibilityCoordinator> compatibility_;

  // Callbacks & open-dialog ownership
  MapLoadedCallback on_map_loaded_;
  std::function<void(std::string_view)> on_startup_load_error_;
  std::function<bool()> is_tab_mutation_frozen_;
  Core::UserFeedback::IFeedbackSink *feedback_sink_ = nullptr;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  Core::ScopedFileDialogOwner file_dialog_owner_;
  Core::ScopedOwner async_owner_;
};

} // namespace AppLogic
} // namespace MapEditor
