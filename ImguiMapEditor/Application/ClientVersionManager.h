#pragma once
#include "Domain/ClientVersion.h"
#include "Domain/MapFormatProfile.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/SecondaryClientData.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>

// Forward declarations
namespace MapEditor {
class AppStateManager;
namespace Services {
class ClientVersionRegistry;
}
namespace Rendering {
class RenderingManager;
}
namespace AppLogic {
class MapTabManager;
class MapOperationHandler;
class SessionLifecycleManager;
class StartupController;
} // namespace AppLogic
namespace Presentation {
class WorkspaceController;
} // namespace Presentation
namespace UI {
class UnsavedChangesModal;
class PreferencesDialog;
} // namespace UI
} // namespace MapEditor

namespace MapEditor {

/**
 * Callbacks for external cleanup actions during version switch.
 * Allows ClientVersionManager to orchestrate without direct dependencies.
 */
struct VersionSwitchCallbacks {
  std::function<void()> on_release_renderer; // RenderingManager::release()
  std::function<void()> on_destroy_sessions; // SessionLifecycleManager::destroyPendingSessions()
  std::function<void()> on_unbind_ui; // WorkspaceController::unbindSession()
  std::function<void()>
      on_clear_map_operations; // MapOperationHandler::setExistingResources(nullptr,...)
  std::function<void()> on_transition_to_welcome; // StateManager transition
  std::function<void(uint32_t)> on_select_target_client; // Refresh Startup & select target
  std::function<void()> on_notify_user;           // Toast notification
  std::function<void(const std::string &)> on_notify_error; // Error toast notification
};

/**
 * Dependencies for building version switch callbacks.
 * Allows Application to pass pointers instead of lambda closures.
 */
struct VersionSwitchDependencies {
  Rendering::RenderingManager *rendering_manager = nullptr;
  AppLogic::SessionLifecycleManager *session_lifecycle = nullptr;
  Presentation::WorkspaceController *workspace_controller = nullptr;
  AppLogic::MapOperationHandler *map_operations = nullptr;
  UI::PreferencesDialog *preferences = nullptr;
  AppStateManager *state_manager = nullptr;
  AppLogic::StartupController *startup_controller = nullptr;
};

/**
 * Factory function to build standard version switch callbacks from
 * dependencies.
 */
VersionSwitchCallbacks
buildVersionSwitchCallbacks(const VersionSwitchDependencies &deps);

/**
 * Manages client data resources and version switching.
 * Owns: ClientDataService, SpriteManager, SecondaryClientData
 */
class ClientVersionManager {
public:
  // Resource ownership - take ownership of loaded resources
  void setClientData(std::unique_ptr<Services::ClientDataService> data);
  void setSpriteManager(std::unique_ptr<Services::SpriteManager> sprites);
  void
  setSecondaryClient(std::unique_ptr<Services::SecondaryClientData> secondary);

  // Snapshot of the currently loaded client profile (for reload detection)
  void setLoadedClientSnapshot(uint32_t client_index,
                               const Domain::ClientVersion &snapshot);
  [[nodiscard]] uint32_t getLoadedClientIndex() const {
    return loaded_client_index_;
  }
  [[nodiscard]] const Domain::ClientVersion *getLoadedClientSnapshot() const {
    return loaded_client_snapshot_.has_value() ? &(*loaded_client_snapshot_)
                                               : nullptr;
  }
  [[nodiscard]] bool hasLoadedClientSnapshot() const {
    return loaded_client_snapshot_.has_value();
  }

  // Strict per-workspace mapping intent (locked on first opened/created map,
  // cleared on releaseAll() when all maps close or client switches).
  void setWorkspaceMappingIntent(const Domain::MapFormatProfile &intent);
  void clearWorkspaceMappingIntent();
  [[nodiscard]] const std::optional<Domain::MapFormatProfile> &
  getWorkspaceMappingIntent() const noexcept {
    return workspace_mapping_intent_;
  }
  [[nodiscard]] bool hasWorkspaceMappingIntent() const noexcept {
    return workspace_mapping_intent_.has_value();
  }

  // Pending target client index for two-phase switch/reload
  void setPendingSwitchTargetIndex(uint32_t target_index) {
    pending_switch_target_index_ = target_index;
  }
  [[nodiscard]] uint32_t getPendingSwitchTargetIndex() const {
    return pending_switch_target_index_;
  }
  void clearPendingSwitchTarget() { pending_switch_target_index_ = 0; }

  // Accessors (non-owning pointers for external use)
  Services::ClientDataService *getClientData() const {
    return client_data_.get();
  }
  Services::SpriteManager *getSpriteManager() const {
    return sprite_manager_.get();
  }
  Services::SecondaryClientData *getSecondaryClient() const {
    return secondary_client_.get();
  }

  // Check if resources are loaded
  bool hasClientData() const { return client_data_ != nullptr; }
  bool hasSpriteManager() const { return sprite_manager_ != nullptr; }
  bool hasSecondaryClient() const { return secondary_client_ != nullptr; }

  /**
   * Update resources per frame.
   * Drives async loading and other resource maintenance tasks.
   */
  void update();

  // Clear secondary client
  void clearSecondaryClient();

  // Version switch - releases all resources and clears loaded snapshot
  void releaseAll();

  /**
   * Phase 1 (Preflight): validate target client profile exists and its files
   * pass validation before prompting or closing any open sessions.
   */
  [[nodiscard]] static bool
  preflightTargetClient(const Services::ClientVersionRegistry &registry,
                        uint32_t target_client_index,
                        std::string *out_error = nullptr);

  /**
   * Two-phase non-destructive switch to a specific client profile.
   * Phase 1: validates target client profile; on failure notifies error and
   * leaves open maps & current client untouched.
   * Phase 2: prompts UnsavedChangesModal if dirty; if clean performs switch
   * immediately (or defers if pending_switch_execution is provided).
   * @return true if awaiting user confirmation in UnsavedChangesModal.
   */
  [[nodiscard]] bool
  initiateSwitchToClient(uint32_t target_client_index,
                         const Services::ClientVersionRegistry &registry,
                         AppLogic::MapTabManager &tab_manager,
                         AppLogic::SessionLifecycleManager *lifecycle,
                         UI::UnsavedChangesModal &unsaved_modal,
                         AppLogic::MapOperationHandler &map_ops,
                         const VersionSwitchCallbacks &callbacks,
                         bool *out_preflight_ok = nullptr,
                         bool *pending_switch_execution = nullptr);

  /**
   * Initiate client version switch.
   * If unsaved changes exist, shows modal and returns true (pending user
   * input). Otherwise performs switch immediately (or defers via
   * pending_switch_execution) and returns false.
   * @return true if operation is pending user decision, false if completed/deferred
   */
  [[nodiscard]] bool
  initiateVersionSwitch(AppLogic::MapTabManager &tab_manager,
                        AppLogic::SessionLifecycleManager *lifecycle,
                        UI::UnsavedChangesModal &unsaved_modal,
                        AppLogic::MapOperationHandler &map_ops,
                        const VersionSwitchCallbacks &callbacks,
                        bool *pending_switch_execution = nullptr);

  /**
   * Perform the actual version switch cleanup.
   * Called post-render (or directly in tests) once confirmed or when clean.
   */
  void performVersionSwitch(AppLogic::MapTabManager &tab_manager,
                            AppLogic::SessionLifecycleManager *lifecycle,
                            const VersionSwitchCallbacks &callbacks);

private:
  std::unique_ptr<Services::ClientDataService> client_data_;
  std::unique_ptr<Services::SpriteManager> sprite_manager_;
  std::unique_ptr<Services::SecondaryClientData> secondary_client_;
  std::optional<Domain::ClientVersion> loaded_client_snapshot_;
  std::optional<Domain::MapFormatProfile> workspace_mapping_intent_;
  uint32_t loaded_client_index_ = 0;
  uint32_t pending_switch_target_index_ = 0;
};

} // namespace MapEditor
