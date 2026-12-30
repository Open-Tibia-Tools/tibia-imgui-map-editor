#include "Application/CallbackMediator.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <spdlog/spdlog.h>
#include <utility>
#include <vector>

#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/DialogCallbackWiring.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/MapCallbackWiring.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/PersistenceManager.h"
#include "Application/PlatformManager.h"
#include "Application/PropertiesWiring.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Application/SessionLifecycleManager.h"
#include "Application/SessionWiringService.h"
#include "Application/UIComponentContainer.h"
#include "Application/UiCallbackWiring.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/ReplaceController.h"
#include "Controllers/SearchController.h"
#include "Presentation/MainWindow.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/SettingsRegistry.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/MinimapWindow.h"

namespace MapEditor {

void CallbackMediator::wireAll(const AppWiringContext &ctx) {
  if (ctx.feedback_service && ctx.settings_registry && ctx.platform_manager) {
    const auto storage_paths = ctx.platform_manager->getStoragePaths();
    ctx.feedback_service->setShowLoadWarningsDialogPreference(
        ctx.settings_registry->getAppSettings().showLoadWarningsDialog);
    ctx.feedback_service->setCallbacks({
        .set_show_load_warnings_dialog =
            [sr = ctx.settings_registry, bs = ctx.brush_system,
             vm = ctx.version_manager](bool show) {
              if (!sr) return;
              sr->getAppSettings().showLoadWarningsDialog = show;
              PersistenceManager::savePreferences(*sr, bs, vm);
            },
        .get_warnings_log_paths =
            [storage_paths]() {
              std::vector<std::filesystem::path> paths;
              if (auto cfg = storage_paths.getUserConfigDir(); !cfg.empty()) {
                paths.push_back(cfg / "load-warnings.log");
              }
              if (auto exe = storage_paths.getExecutableDir(); !exe.empty()) {
                paths.push_back(exe / "load-warnings.log");
              }
              return paths;
            },
    });
  }

  DialogCallbackWiring::wire(ctx);
  MapCallbackWiring::wire(ctx);
  UiCallbackWiring::wire(ctx);
  PropertiesWiring::wire(ctx);

  if (ctx.operation_coordinator) {
    ctx.operation_coordinator->setFeedbackSink(ctx.feedback_service);
    ctx.operation_coordinator->setPreLockHook(
        [sc = ctx.ui ? ctx.ui->search_controller.get() : nullptr,
         rc = ctx.ui ? ctx.ui->replace_controller.get() : nullptr,
         mp = ctx.ui ? ctx.ui->map_panel.get() : nullptr,
         bs = ctx.brush_system, dlgs = ctx.dialogs](uint64_t sid) {
          if (mp) {
            mp->resetInputState();
          }
          if (bs) {
            bs->getController().cancelStroke();
          }
          if (sc) {
            if (sid == 0u) {
              sc->cancelAllActiveScans();
            } else {
              sc->cancelActiveSearch(sid);
            }
          }
          if (rc) {
            if (sid == 0u) {
              rc->cancelActivePlan();
            } else {
              rc->cancelActivePlanForSession(sid);
            }
          }
          if (dlgs) {
            dlgs->map_parity_validator_controller.stopScan();
            dlgs->spawn_validator_dialog.stopScan();
          }
        });
  }
  if (ctx.dialogs) {
    ctx.dialogs->cleanup_controller.setOperationRunner(
        ctx.operation_coordinator);
  }
  if (ctx.ui && ctx.ui->replace_controller) {
    ctx.ui->replace_controller->setOperationRunner(ctx.operation_coordinator);
  }
  if (ctx.search_mediator) {
    ctx.search_mediator->wire(ctx);
  }
  if (ctx.replace_mediator) {
    ctx.replace_mediator->wire(ctx);
  }
  if (ctx.ui && ctx.ui->map_operations) {
    ctx.ui->map_operations->setIsTabMutationFrozenCallback(
        [cf = ctx.close_flow]() { return cf && cf->isTabMutationFrozen(); });
  }
  if (ctx.close_flow) {
    ctx.close_flow->setActionHooks(
        AppLogic::CloseFlowCoordinator::ActionHooks{
            .save_session_async =
                [ops = ctx.ui ? ctx.ui->map_operations.get() : nullptr](
                    AppLogic::EditorSession::SessionID sid,
                    std::function<void(bool)> cb) {
                  if (ops) {
                    ops->saveSessionAsync(sid, std::move(cb));
                  } else if (cb) {
                    cb(false);
                  }
                },
            .focus_tab =
                [tabs = ctx.tab_manager,
                 mw = ctx.ui ? ctx.ui->main_window.get() : nullptr](
                    int tab_idx) {
                  if (tabs) {
                    tabs->setActiveTab(tab_idx);
                  }
                  if (mw) {
                    mw->requestFocusActiveTab();
                  }
                },
            .close_properties_dialogs =
                [dlgs = ctx.dialogs]() { PropertiesWiring::cancelAll(dlgs); },
            .close_client_config_dialog =
                [dlgs = ctx.dialogs]() {
                  if (dlgs) {
                    dlgs->client_config_controller.clearLoadedClientContext();
                    if (!dlgs->client_config_controller.status().has_dirty) {
                      dlgs->client_config_controller.close();
                    }
                  }
                },
            .commit_workspace_close =
                [sw = ctx.session_wiring,
                 sl = ctx.session_lifecycle](uint32_t target_client) {
                  if (sw && sl) {
                    sw->closeAllAndReturnToStartup(*sl, target_client);
                  }
                },
        });
    if (ctx.dialogs) {
      ctx.close_flow->registerDirtyDraftGuard(
          &ctx.dialogs->client_config_controller);
      ctx.close_flow->registerDirtyDraftGuard(
          &ctx.dialogs->map_properties_controller);
      ctx.close_flow->registerDirtyDraftGuard(
          &ctx.dialogs->entity_properties_controller);
      if (auto *hotkey_guard =
              ctx.dialogs->preferences.getHotkeyDirtyDraftGuard()) {
        ctx.close_flow->registerDirtyDraftGuard(hotkey_guard);
      }
    }
    if (ctx.replace_mediator) {
      ctx.close_flow->registerDirtyDraftGuard(ctx.replace_mediator);
    }
  }
  if (ctx.ui && ctx.ui->main_window) {
    ctx.ui->main_window->setFeedbackService(ctx.feedback_service);
    ctx.ui->main_window->setOpenFeedbackLogCallback([dlgs = ctx.dialogs]() {
      if (dlgs) {
        dlgs->feedback_log_drawer.open();
      }
    });
  }
  if (ctx.session_lifecycle) {
    ctx.session_lifecycle->setSessionDestroyCallback(
        [mm = ctx.ui ? ctx.ui->minimap_window.get() : nullptr,
         sc = ctx.ui ? ctx.ui->search_controller.get() : nullptr,
         dlgs = ctx.dialogs, rm = ctx.replace_mediator,
         fb = ctx.feedback_service](const AppLogic::EditorSession &session) {
          const auto sid = session.getID();
          PropertiesWiring::cancelForSession(dlgs, sid);
          if (fb) {
            fb->cancelForSession(sid);
          }
          if (sc) {
            sc->onSessionDestroyed(sid);
          }
          if (rm) {
            rm->onSessionDestroyed(sid);
          }
          if (auto *map = session.getMap(); map && mm) {
            mm->forgetMap(map);
          }
        });
  }

  spdlog::info("CallbackMediator: All callbacks wired");
}

} // namespace MapEditor
