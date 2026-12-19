#pragma once

#include "Application/ClientVersionManager.h"
#include <cstdint>
#include <memory>

// Forward declarations
namespace MapEditor {
class AppStateManager;
namespace Services {
class ClientVersionRegistry;
}
namespace AppLogic {
class MapOperationHandler;
class MapTabManager;
class SessionLifecycleManager;
class StartupController;
} // namespace AppLogic
namespace Rendering {
class RenderingManager;
}
namespace Presentation {
class WorkspaceController;
}
namespace UI {
class PreferencesDialog;
class UnsavedChangesModal;
} // namespace UI
} // namespace MapEditor

namespace MapEditor::Coordination {

/**
 * Coordinates the process of switching client versions.
 * Wraps ClientVersionManager and provides the necessary dependencies and
 * callbacks from the Application layer.
 */
class VersionSwitchCoordinator {
public:
  struct Dependencies {
    ClientVersionManager &version_manager;
    AppLogic::MapTabManager &tab_manager;
    AppLogic::SessionLifecycleManager &session_lifecycle;
    Rendering::RenderingManager &rendering_manager;
    AppLogic::MapOperationHandler &map_operations;
    Presentation::WorkspaceController &workspace_controller;
    AppStateManager &state_manager;
    UI::PreferencesDialog &preferences;
    UI::UnsavedChangesModal &unsaved_changes;
    Services::ClientVersionRegistry *version_registry = nullptr;
    AppLogic::StartupController *startup_controller = nullptr;
    bool *pending_switch_execution = nullptr;
  };

  explicit VersionSwitchCoordinator(Dependencies deps);

  /**
   * Initiate a generic version switch / return to Startup.
   * If unsaved changes exist, shows a modal.
   * If no unsaved changes, defers (or performs) the switch.
   * @return true if waiting for user input in UnsavedChangesModal, false otherwise.
   */
  bool initiateSwitch();

  /**
   * Two-phase switch to a specific client profile (e.g. Reload Client Now).
   * Phase 1 validates target profile & files before touching open sessions.
   * Phase 2 prompts UnsavedChangesModal if dirty, else defers/executes switch.
   * @return true if waiting for user input in UnsavedChangesModal, false otherwise.
   */
  bool initiateSwitchToClient(uint32_t target_client_index,
                              bool *out_preflight_ok = nullptr);

  /**
   * Perform the switch immediately (post-render or after user confirmation).
   */
  void performSwitch();

private:
  Dependencies deps_;

  /**
   * Build the callbacks structure required by ClientVersionManager.
   */
  VersionSwitchCallbacks buildCallbacks();
};

} // namespace MapEditor::Coordination
