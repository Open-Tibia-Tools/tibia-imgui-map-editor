#pragma once
#include "Application/MapTabManager.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MapFormatProfile.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Application/MapLoadingService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/OtbmSettings.h"
#include "Services/RecentLocationsService.h"
#include "Services/ViewSettings.h"
#include "UI/Dialogs/MapCompatibilityPopup.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor {
class ClientVersionManager;
namespace IO {
class ZoneCodecRegistry;
}
namespace Services {
class ClientDataService;
class SpriteManager;
class TilesetService;
} // namespace Services
namespace Brushes {
class BrushRegistry;
}
namespace UI {
class MapPanel;
}
namespace AppLogic {
class MapConversionHandler;
} // namespace AppLogic

namespace AppLogic {

/**
 * Handles map operations: open, save, and direct map creation.
 *
 * Single responsibility: map file lifecycle management.
 * Note: Legacy ProjectConfigDialog flow has been replaced with direct
 * operations.
 */
class MapOperationHandler {
public:
  // Callback types for results
  // NOTE: Renderer not included - caller uses
  // RenderingManager::createRenderer()
  using MapLoadedCallback = std::function<void(
      std::unique_ptr<Domain::ChunkedMap> map,
      std::unique_ptr<Services::ClientDataService> client_data,
      std::unique_ptr<Services::SpriteManager> sprite_manager,
      const Domain::Position &camera_center)>;
  using MapSavedCallback = std::function<void(bool success)>;

  using SessionID = EditorSession::SessionID;

  // Notification types
  enum class NotificationType { Success, Error, Info, Warning };
  using NotificationCallback =
      std::function<void(NotificationType type, const std::string &message)>;
  using PreSaveGateCallback =
      std::function<void(EditorSession &, std::function<void()> on_proceed_save,
                         std::function<void()> on_cancel_save)>;

  MapOperationHandler(Services::ConfigService &config,
                       Services::ClientVersionRegistry &versions,
                       Services::RecentLocationsService &recent_locations,
                       Services::ViewSettings &view_settings,
                       AppLogic::MapTabManager &tab_manager,
                       Brushes::BrushRegistry &brush_registry,
                       Services::TilesetService &tileset_service,
                       const Services::OtbmSettings &otbm_settings);

  // Destructor must be declared here and defined in .cpp due to
  // forward-declared unique_ptr member
  ~MapOperationHandler();

  // Modern map operations (direct, no dialog state)
  void handleOpenMap();     // Opens file browser
  void handleSaveMap();     // Saves active map
  void handleSaveSession(SessionID session_id,
                         std::function<void()> on_saved = {},
                         std::function<void()> on_cancelled = {});
  void handleSaveAsMap();   // Save as dialog
  void handleSaveAllMaps(std::function<void()> on_all_saved = {},
                         std::function<void()> on_cancelled = {});
  [[nodiscard]] bool isSaveAllInProgress() const noexcept {
    return save_all_active_;
  }
  void setSaveAllCompletionCallbacks(std::function<void()> on_all_saved,
                                     std::function<void()> on_cancelled);
  void handleSaveConvertedCopy(const Domain::MapFormatProfile &target_profile,
                               uint32_t items_major, uint32_t items_minor,
                               bool remap_fluid_subtypes = false);
  void handleOpenRecentMap(const std::filesystem::path &path, uint32_t index,
                           bool ignore_signatures = false,
                           bool skip_compat_check = false);

  /**
   * Create a new map directly and load it into the editor.
   * Called from editor-state shortcut (Ctrl+N / Menu / Ribbon).
   * Creates an unnamed map with header data copied from the current map.
   */
  void handleNewMapDirect(const NewMapConfig &config);

  /**
   * Create a new map and save it to disk without loading into editor.
   * Called from StartupDialog's New Map dialog (Option B flow).
   * Returns true if save succeeded.
   */
  bool createAndSaveNewMap(const NewMapConfig &config,
                           const std::filesystem::path &save_path);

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
  void handleOpenSecMapFromMenu(const std::filesystem::path &folder);

  // ID conversion operations
  void handleConvertToServerId();
  void handleConvertToClientId();

  // Callbacks
  void setMapLoadedCallback(MapLoadedCallback callback) {
    on_map_loaded_ = std::move(callback);
  }
  void setMapSavedCallback(MapSavedCallback callback) {
    on_map_saved_ = std::move(callback);
  }
  void setNotificationCallback(NotificationCallback callback) {
    on_notification_ = std::move(callback);
  }
  void setPreSaveGateCallback(PreSaveGateCallback callback) {
    pre_save_gate_ = std::move(callback);
  }
  [[nodiscard]] std::optional<Domain::FluidMapping>
  getDetectedFluidMapping() const noexcept;

  const std::filesystem::path &getPendingMapPath() const {
    return pending_map_path_;
  }
  uint32_t getCurrentVersion() const { return current_client_index_; }

  // State accessor
  bool isLoading() const { return is_loading_; }

  // Dependencies needed by Application after load
  void setExistingResources(Services::ClientDataService *client_data,
                            Services::SpriteManager *sprite_manager);
  void setClientVersionManager(ClientVersionManager *version_manager);
  void setZoneCodecRegistry(const IO::ZoneCodecRegistry *zone_codecs);
  [[nodiscard]] const IO::ZoneCodecRegistry *
  getZoneCodecRegistry() const noexcept;

  // Second map loading with compatibility check
  void handleSecondMapOpen(const std::filesystem::path &path);
  UI::MapCompatibilityResult checkMapCompatibility(
      uint32_t map_items_major, uint32_t map_items_minor,
      uint32_t map_otbm_version = 0,
      const Domain::MapFormatProfile *incoming_profile = nullptr);

  // Compatibility popup for incompatible maps
  UI::MapCompatibilityPopup &getCompatibilityPopup() {
    return compatibility_popup_;
  }

  // Deferred map loading (to avoid mid-frame state changes)
  void requestDeferredMapLoad(const std::filesystem::path &path,
                              uint32_t index,
                              bool ignore_signatures = false);
  void processPendingMapLoad();
  bool hasPendingMapLoad() const { return deferred_load_pending_; }

private:
  void loadMapFromPath(const std::filesystem::path &path, uint32_t index,
                       bool ignore_signatures = false);
  void transferNewResources(MapLoadingResult result);
  [[nodiscard]] EditorSession *
  findSessionById(SessionID session_id, int *out_tab_index = nullptr) const;
  void requestGuardedSave(SessionID session_id,
                          const std::filesystem::path &save_path,
                          bool is_save_as,
                          std::function<void()> on_saved = {},
                          std::function<void()> on_cancelled = {});
  [[nodiscard]] bool performSave(EditorSession &session,
                                 const std::filesystem::path &save_path,
                                 bool is_save_as);
  void advanceSaveAllQueue();
  void completeSaveAllQueue(bool succeeded);
  void notify(NotificationType type, const std::string &message);
  void recordPendingCreatedProfile(const std::filesystem::path &path,
                                   const Domain::MapFormatProfile &profile);
  [[nodiscard]] std::optional<Domain::MapFormatProfile>
  findPendingCreatedProfile(const std::filesystem::path &path, bool consume);
  void clearPendingCreatedProfile(const std::filesystem::path &path);
  void trackCompatPopupProfile(const std::filesystem::path &path);
  void pruneCancelledCompatProfile();

  // Dependencies (not owned)
  Services::ConfigService &config_;
  Services::ClientVersionRegistry &versions_;
  Services::RecentLocationsService &recent_locations_;
  Services::ViewSettings &view_settings_;
  AppLogic::MapTabManager &tab_manager_;
  Brushes::BrushRegistry &brush_registry_;
  Services::TilesetService &tileset_service_;
  const Services::OtbmSettings &otbm_settings_;

  // Loading service (owned)
  std::unique_ptr<MapLoadingService> loading_service_;

  // State
  std::filesystem::path pending_map_path_;
  uint32_t current_client_index_ = 0;
  bool is_loading_ = false;

  // Existing resources (not owned, for reuse check)
  Services::ClientDataService *existing_client_data_ = nullptr;
  Services::SpriteManager *existing_sprite_manager_ = nullptr;
  ClientVersionManager *version_manager_ = nullptr;

  // Conversion handler (owned)
  std::unique_ptr<MapConversionHandler> conversion_handler_;

  // Compatibility popup for second map loading
  UI::MapCompatibilityPopup compatibility_popup_;

  // Deferred map load state (to avoid mid-frame state changes)
  bool deferred_load_pending_ = false;
  std::filesystem::path deferred_load_path_;
  uint32_t deferred_load_index_ = 0;
  bool deferred_load_ignore_signatures_ = false;

  // Explicit MapFormatProfile preserved for newly created empty maps saved from
  // StartupDialog before their initial load (e.g., empty TFS / Split maps).
  struct PendingCreatedProfile {
    Domain::MapFormatProfile profile;
    std::filesystem::file_time_type last_write_time{};
    uintmax_t file_size = 0;
  };
  std::unordered_map<std::string, PendingCreatedProfile>
      pending_created_profiles_;
  std::string compat_popup_profile_key_;

  // Pending Save All queue (advances across tabs as async Pre-Save Gates finish)
  std::vector<SessionID> pending_save_all_queue_;
  size_t pending_save_all_index_ = 0;
  bool save_all_active_ = false;
  uint64_t save_all_generation_ = 0;
  std::function<void()> save_all_on_complete_;
  std::function<void()> save_all_on_cancel_;

  // Callbacks
  MapLoadedCallback on_map_loaded_;
  MapSavedCallback on_map_saved_;
  NotificationCallback on_notification_;
  PreSaveGateCallback pre_save_gate_;
};

} // namespace AppLogic
} // namespace MapEditor
