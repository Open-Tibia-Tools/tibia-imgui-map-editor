#include "ClientVersionManager.h"
#include "Application/AppStateManager.h"
#include "Controllers/StartupController.h"
#include "Controllers/WorkspaceController.h"
#include "ImGuiNotify.hpp"
#include "MapOperationHandler.h"
#include "MapTabManager.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/StoragePaths.h"
#include "SessionLifecycleManager.h"
#include "UI/Dialogs/UnsavedChangesModal.h"
#include "UI/PreferencesDialog.h"
#include <format>

namespace MapEditor {

VersionSwitchCallbacks
buildVersionSwitchCallbacks(const VersionSwitchDependencies &deps) {
  return {.on_release_renderer =
              [rm = deps.rendering_manager]() {
                if (rm)
                  rm->release();
              },
          .on_destroy_sessions =
              [sl = deps.session_lifecycle, rm = deps.rendering_manager]() {
                if (sl && rm)
                  sl->destroyPendingSessions(*rm);
              },
          .on_unbind_ui =
              [wc = deps.workspace_controller, prefs = deps.preferences]() {
                if (wc) {
                  wc->unbindSession();
                }
                if (prefs) {
                  prefs->setSecondaryClientProvider(nullptr);
                }
              },
          .on_clear_map_operations =
              [ops = deps.map_operations]() {
                if (ops) {
                  ops->setExistingResources(nullptr, nullptr);
                }
              },
          .on_transition_to_welcome =
              [sm = deps.state_manager]() {
                if (sm) {
                  sm->transition(AppStateManager::State::Startup);
                }
              },
          .on_select_target_client =
              [sc = deps.startup_controller](uint32_t target_index) {
                if (!sc) {
                  return;
                }
                sc->refreshCaches();
                if (target_index != 0) {
                  sc->selectClientForSwitch(target_index);
                }
              },
          .on_notify_user =
              []() {
                ImGui::InsertNotification(
                    {ImGuiToastType::Info, 2500, "Ready to open map with selected client"});
              },
          .on_notify_error =
              [](const std::string &error_message) {
                ImGui::InsertNotification(
                    {ImGuiToastType::Error, 4500, "%s", error_message.c_str()});
              }};
}

void ClientVersionManager::setClientData(
    std::unique_ptr<Services::ClientDataService> data) {
  client_data_ = std::move(data);
  spdlog::info("ClientVersionManager: Client data set ({})",
               client_data_ ? "valid" : "null");
}

void ClientVersionManager::setSpriteManager(
    std::unique_ptr<Services::SpriteManager> sprites) {
  sprite_manager_ = std::move(sprites);
  spdlog::info("ClientVersionManager: Sprite manager set ({})",
               sprite_manager_ ? "valid" : "null");
}

void ClientVersionManager::setSecondaryClient(
    std::unique_ptr<Services::SecondaryClientData> secondary) {
  secondary_client_ = std::move(secondary);
  spdlog::info("ClientVersionManager: Secondary client set ({})",
               secondary_client_ ? "valid" : "null");
}

void ClientVersionManager::setLoadedClientSnapshot(
    uint32_t client_index, const Domain::ClientVersion &snapshot) {
  loaded_client_index_ = client_index;
  loaded_client_snapshot_ = snapshot;
  spdlog::info("ClientVersionManager: Recorded loaded client snapshot #{} ({})",
               client_index, snapshot.getName());
}

void ClientVersionManager::setWorkspaceMappingIntent(
    const Domain::MapFormatProfile &intent) {
  workspace_mapping_intent_ = intent;
  spdlog::info(
      "ClientVersionManager: Locked workspace mapping intent (otbm={}, spawn={}, zones='{}')",
      Domain::toRawOtbmVersion(intent.otbm_version),
      intent.usesSplitSpawns() ? "split" : "unified",
      intent.zone_system_id.empty() ? "none" : intent.zone_system_id);
}

void ClientVersionManager::clearWorkspaceMappingIntent() {
  workspace_mapping_intent_.reset();
}

void ClientVersionManager::update() {
  // Drive async sprite loading
  if (sprite_manager_) {
    sprite_manager_->processAsyncLoads();
  }
}

void ClientVersionManager::clearSecondaryClient() {
  if (secondary_client_) {
    spdlog::info("ClientVersionManager: Clearing secondary client");
    secondary_client_->clear();
    secondary_client_.reset();
  }
}

void ClientVersionManager::releaseAll() {
  spdlog::info("ClientVersionManager: Releasing all resources");

  // Release in reverse order of typical usage
  clearSecondaryClient();

  // Destroy client data first, as it contains ItemTypes that hold raw pointers
  // (cached_sprite_region) to resources owned by SpriteManager (AtlasManager).
  // This ensures ItemTypes are destroyed before the memory they point to is invalid.
  if (client_data_) {
    client_data_.reset();
  }

  if (sprite_manager_) {
    sprite_manager_.reset();
  }

  loaded_client_snapshot_.reset();
  workspace_mapping_intent_.reset();
  loaded_client_index_ = 0;

  spdlog::info("ClientVersionManager: All resources released");
}

bool ClientVersionManager::preflightTargetClient(
    const Services::ClientVersionRegistry &registry,
    uint32_t target_client_index, std::string *out_error) {
  const auto *target = registry.getVersion(target_client_index);
  if (!target) {
    if (out_error) {
      *out_error = std::format(
          "Cannot switch client: profile #{} does not exist.",
          target_client_index);
    }
    return false;
  }

  const auto data_root = Services::StoragePaths::getBundledDataDir();
  if (!target->isConfigured() || !target->validateFiles(data_root)) {
    const std::string display_name =
        target->getName().empty()
            ? std::format("Client #{}", target_client_index)
            : target->getName();
    if (out_error) {
      *out_error = std::format(
          "Cannot switch to '{}': required client files are missing or "
          "unconfigured. Open maps remain untouched.",
          display_name);
    }
    return false;
  }

  return true;
}

bool ClientVersionManager::initiateSwitchToClient(
    uint32_t target_client_index,
    const Services::ClientVersionRegistry &registry,
    AppLogic::MapTabManager &tab_manager,
    AppLogic::SessionLifecycleManager *lifecycle,
    UI::UnsavedChangesModal &unsaved_modal,
    AppLogic::MapOperationHandler &map_ops,
    const VersionSwitchCallbacks &callbacks,
    bool *out_preflight_ok,
    bool *pending_switch_execution) {
  // Phase 1 (Preflight): validate target BEFORE prompting or closing any session
  std::string error;
  if (!preflightTargetClient(registry, target_client_index, &error)) {
    spdlog::warn("ClientVersionManager: Preflight failed for client #{}: {}",
                 target_client_index, error);
    if (out_preflight_ok) {
      *out_preflight_ok = false;
    }
    if (callbacks.on_notify_error) {
      callbacks.on_notify_error(error);
    }
    return false;
  }

  if (out_preflight_ok) {
    *out_preflight_ok = true;
  }
  pending_switch_target_index_ = target_client_index;

  // Phase 2: prompt if any tab is dirty; defer or execute switch only when safe
  return initiateVersionSwitch(tab_manager, lifecycle, unsaved_modal, map_ops,
                               callbacks, pending_switch_execution);
}

bool ClientVersionManager::initiateVersionSwitch(
    AppLogic::MapTabManager &tab_manager,
    AppLogic::SessionLifecycleManager *lifecycle,
    UI::UnsavedChangesModal &unsaved_modal,
    AppLogic::MapOperationHandler &map_ops,
    const VersionSwitchCallbacks &callbacks,
    bool *pending_switch_execution) {
  // Check for unsaved changes
  if (tab_manager.hasUnsavedChanges()) {
    // Set up modal with save callback and clear any stale single-tab discard callback
    unsaved_modal.setSaveCallback(
        [&map_ops]() { map_ops.handleSaveAllMaps(); });
    unsaved_modal.setDiscardCallback(nullptr);

    // Show the modal - user will choose Save/Discard/Cancel
    unsaved_modal.show("All open maps");
    return true; // Pending user decision
  }

  // No unsaved changes - defer execution to post-render when requested
  if (pending_switch_execution) {
    *pending_switch_execution = true;
    return false;
  }

  performVersionSwitch(tab_manager, lifecycle, callbacks);
  return false; // Switch completed
}

void ClientVersionManager::performVersionSwitch(
    AppLogic::MapTabManager &tab_manager,
    AppLogic::SessionLifecycleManager *lifecycle,
    const VersionSwitchCallbacks &callbacks) {
  spdlog::info("Switching client version...");

  const uint32_t target_index = pending_switch_target_index_;
  pending_switch_target_index_ = 0;

  if (callbacks.on_unbind_ui) {
    callbacks.on_unbind_ui();
  }

  // Close all tabs by moving them to the deferred destruction queue
  if (lifecycle) {
    lifecycle->queueSessionsForDestruction(tab_manager.extractAllSessions());
  }

  // Destroy queued sessions before releasing renderer & client data
  if (callbacks.on_destroy_sessions) {
    callbacks.on_destroy_sessions();
  }

  // Execute cleanup callbacks in order
  if (callbacks.on_release_renderer) {
    callbacks.on_release_renderer();
  }

  // Release all owned resources (also clears loaded snapshot)
  releaseAll();

  if (callbacks.on_clear_map_operations) {
    callbacks.on_clear_map_operations();
  }

  if (callbacks.on_transition_to_welcome) {
    callbacks.on_transition_to_welcome();
  }

  if (callbacks.on_select_target_client) {
    callbacks.on_select_target_client(target_index);
  }

  spdlog::info("Client version resources unloaded, ready for new version");

  if (callbacks.on_notify_user) {
    callbacks.on_notify_user();
  }
}

} // namespace MapEditor
