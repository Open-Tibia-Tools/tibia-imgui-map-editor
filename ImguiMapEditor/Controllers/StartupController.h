#pragma once
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/IAppStateQuery.h"
#include "Core/IFileDialogService.h"
#include "Core/IStartupMapOperations.h"
#include "Core/ISystemLauncher.h"
#include "Domain/FluidColorMap.h"
#include "Presentation/Dialogs/StartupDashboardService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/RecentLocationsService.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace MapEditor {
namespace IO { struct OtbmResult; }
namespace AppLogic {

/**
 * Controller for StartupDialog - handles reactive UI flow and dialog actions.
 *
 * Delegates catalog caching, map probing, client auto-matching, and
 * compatibility evaluation to StartupDashboardService.
 */
class StartupController {
public:
  StartupController(UI::StartupDialog &dialog,
                    Core::IStartupMapOperations &map_ops,
                    Services::ConfigService &config,
                    Services::ClientVersionRegistry &registry,
                    Services::RecentLocationsService &recent_locations,
                    Core::IAppStateQuery &state_manager);

  ~StartupController();

  /**
   * Called each frame when in Startup state.
   * Consumes dialog result and dispatches to handler.
   */
  void update();

  /**
   * Cached recent maps list (zero per-frame filesystem I/O).
   */
  const std::vector<UI::RecentMapEntry> &getRecentMaps() const {
    return dashboard_service_.getRecentMaps();
  }

  uint32_t getMatchedClientIndex() const { return matched_client_index_; }

  /**
   * Refresh cached client rows, cached recent maps, and compatibility state.
   * Call on Startup entry, after ClientConfig changes, or on user Refresh.
   */
  void refreshCaches();
  void refreshAfterClientConfigChange();

  /**
   * Auto-select a target client profile after a two-phase client switch.
   */
  void selectClientForSwitch(uint32_t client_index);

  /**
   * Scan per-PID crash recovery markers and prompt user via IFeedbackSink
   * ("Editor Crashed": [Recover Map] [Ignore]). Never deletes markers on scan.
   */
  void checkCrashRecovery(
      const std::filesystem::path &user_config_dir_override = {});

  /**
   * Request application exit.
   */
  void requestExit();

  /**
   * Set callbacks for opening global dialogs and routed exit.
   * Must be set by Application after construction.
   */
  void setPreferencesCallback(std::function<void()> callback) {
    on_open_preferences_ = std::move(callback);
  }
  void setClientConfigCallback(std::function<void()> callback) {
    on_open_client_config_ = std::move(callback);
  }
  void setExitCallback(std::function<void()> callback) {
    on_exit_ = std::move(callback);
  }
  void setDetectedFluidMappingProvider(
      std::function<std::optional<Domain::FluidMapping>()> provider) {
    detected_fluid_mapping_provider_ = std::move(provider);
  }
  void setFileDialogService(Core::IFileDialogService *service) noexcept {
    file_dialog_service_ = service;
  }
  void setSystemLauncher(Core::ISystemLauncher *launcher) noexcept {
    system_launcher_ = launcher;
  }
  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *sink) noexcept {
    feedback_sink_ = sink;
  }
  void cancelPendingDialogs() noexcept {
    file_dialog_owner_.cancelPending();
    feedback_owner_.cancelPending();
  }
  void reportLoadError(std::string_view message);

  [[nodiscard]] static UI::SelectedMapInfo
  buildSelectedMapInfo(const std::filesystem::path &path,
                       const IO::OtbmResult &otbm_result,
                       const Services::ClientVersionRegistry &registry);
  [[nodiscard]] static UI::SelectedMapInfo
  peekSelectedMapInfo(const std::filesystem::path &path,
                      const Services::ClientVersionRegistry &registry);

private:
  // === Cache rebuilds (explicit FS I/O points only) ===
  void refreshClientRowsCache();
  void refreshRecentMapsCache();

  // === Dialog projection helpers ===
  void applyCompatibility(const Presentation::StartupClientCompatibility &compat);
  void clearSelectionState();

  // === Flow handlers ===
  void handleMapSelection(const std::filesystem::path &path, int index);
  void handleClientAutoMatch(const std::filesystem::path &map_path);
  void evaluateClientCompatibility(const Domain::ClientVersion *client);
  void handleClientSelection(uint32_t index);
  void handleAutoMatchClient();
  void handleBrowseMap();
  void handleBrowseSecMap();
  void selectSECMapFolder(const std::filesystem::path &folder);
  void handleNewMapFlow();
  void handleNewMapConfirmed(const UI::NewMapPanel::State &config);
  void handleLoadMap();
  void handleClientConfiguration();
  void handleRemoveRecentMap(const std::filesystem::path &path);
  void handleClearMissingRecentMaps();
  void handleOpenRecentFolder(const std::filesystem::path &path);
  void handlePreferences();

  // === Dependencies ===
  UI::StartupDialog &dialog_;
  Core::IStartupMapOperations &map_ops_;
  Services::ConfigService &config_;
  Services::ClientVersionRegistry &registry_;
  Services::RecentLocationsService &recent_locations_;
  Core::IAppStateQuery &state_manager_;
  Presentation::StartupDashboardService dashboard_service_;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  Core::ISystemLauncher *system_launcher_ = nullptr;
  Core::UserFeedback::IFeedbackSink *feedback_sink_ = nullptr;
  Core::ScopedFileDialogOwner file_dialog_owner_;
  Core::UserFeedback::ScopedFeedbackOwner feedback_owner_;

  // === State ===
  std::filesystem::path selected_map_path_;
  uint32_t matched_client_index_ = 0;

  // === Callbacks ===
  std::function<void()> on_open_preferences_;
  std::function<void()> on_open_client_config_;
  std::function<void()> on_exit_;
  std::function<std::optional<Domain::FluidMapping>()>
      detected_fluid_mapping_provider_;
};

} // namespace AppLogic
} // namespace MapEditor
