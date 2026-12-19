#include "Application/Coordination/VersionSwitchCoordinator.h"
#include "Application/AppStateManager.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/SessionLifecycleManager.h"
#include "Controllers/StartupController.h"
#include "Controllers/WorkspaceController.h"
#include "ImGuiNotify.hpp"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClientVersionRegistry.h"
#include "UI/Dialogs/UnsavedChangesModal.h"
#include "UI/PreferencesDialog.h"

namespace MapEditor::Coordination {

VersionSwitchCoordinator::VersionSwitchCoordinator(Dependencies deps)
    : deps_(deps) {}

bool VersionSwitchCoordinator::initiateSwitch() {
  deps_.version_manager.clearPendingSwitchTarget();
  return deps_.version_manager.initiateVersionSwitch(
      deps_.tab_manager, &deps_.session_lifecycle, deps_.unsaved_changes,
      deps_.map_operations, buildCallbacks(), deps_.pending_switch_execution);
}

bool VersionSwitchCoordinator::initiateSwitchToClient(
    uint32_t target_client_index, bool *out_preflight_ok) {
  auto callbacks = buildCallbacks();
  if (!deps_.version_registry) {
    if (out_preflight_ok) {
      *out_preflight_ok = false;
    }
    if (callbacks.on_notify_error) {
      callbacks.on_notify_error(
          "Client registry unavailable; cannot switch client.");
    }
    return false;
  }

  return deps_.version_manager.initiateSwitchToClient(
      target_client_index, *deps_.version_registry, deps_.tab_manager,
      &deps_.session_lifecycle, deps_.unsaved_changes, deps_.map_operations,
      callbacks, out_preflight_ok, deps_.pending_switch_execution);
}

void VersionSwitchCoordinator::performSwitch() {
  deps_.version_manager.performVersionSwitch(
      deps_.tab_manager, &deps_.session_lifecycle, buildCallbacks());
}

VersionSwitchCallbacks VersionSwitchCoordinator::buildCallbacks() {
  return MapEditor::buildVersionSwitchCallbacks(
      {.rendering_manager = &deps_.rendering_manager,
       .session_lifecycle = &deps_.session_lifecycle,
       .workspace_controller = &deps_.workspace_controller,
       .map_operations = &deps_.map_operations,
       .preferences = &deps_.preferences,
       .state_manager = &deps_.state_manager,
       .startup_controller = deps_.startup_controller});
}

} // namespace MapEditor::Coordination
