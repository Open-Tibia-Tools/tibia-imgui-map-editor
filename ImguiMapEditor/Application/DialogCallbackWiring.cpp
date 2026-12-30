#include "Application/DialogCallbackWiring.h"

#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include <spdlog/spdlog.h>

#include "Application/AppStateManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/PersistenceManager.h"
#include "Application/PlatformManager.h"
#include "Application/UIComponentContainer.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/StartupController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include "IO/ISpriteSource.h"
#include "Presentation/Dialogs/MapParityValidatorController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/SecondaryClientData.h"
#include "Services/SettingsRegistry.h"
#include "UI/Dialogs/ExportMinimapDialog.h"
#include "UI/Dialogs/SetOutfitDialog.h"
#include "UI/Map/MapPanel.h"
#include "UI/PreferencesDialog.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"

namespace MapEditor {

namespace {

Presentation::MapParityValidatorController::LiveContext
buildParityLiveContext(const AppWiringContext &ctx,
                       AppLogic::EditorSession *session) {
  Presentation::MapParityValidatorController::LiveContext live{};
  if (!session || !session->getMap()) {
    return live;
  }
  auto *client_data =
      (ctx.version_manager && ctx.version_manager->getClientData())
          ? ctx.version_manager->getClientData()
          : session->getClientData();
  live.session_id = session->getID();
  live.map = session->getMap();
  live.map_name = session->getDisplayName();
  live.catalog =
      client_data ? &client_data->getItemDefinitionStore() : nullptr;
  live.catalog_epoch = client_data ? client_data->getCatalogEpoch() : 0u;
  live.client_version =
      ctx.version_manager ? ctx.version_manager->getLoadedClientSnapshot()
                          : nullptr;
  live.history = &session->getHistoryManager();
  return live;
}

void wireCoreDialogsAndServices(const AppWiringContext &ctx) {
  if (!ctx.dialogs) {
    return;
  }

  auto &dialogs = *ctx.dialogs;
  auto *ui = ctx.ui;
  if (ctx.platform_manager) {
    auto *file_dialog_svc = &ctx.platform_manager->getFileDialogService();
    dialogs.preferences.setFileDialogService(file_dialog_svc);
    dialogs.export_minimap.setFileDialogService(file_dialog_svc);
    dialogs.import_map.setFileDialogService(file_dialog_svc);
    dialogs.import_monsters.setFileDialogService(file_dialog_svc);
    dialogs.client_config.setFileDialogService(file_dialog_svc);
  }

  dialogs.preferences.setFeedbackSink(ctx.feedback_service);
  if (ctx.settings_registry) {
    auto &sr = *ctx.settings_registry;
    dialogs.preferences.setHotkeyRegistry(&sr.getHotkeyRegistry());
    dialogs.preferences.setVersionRegistry(&sr.getVersionRegistry());
    dialogs.preferences.setAppSettings(&sr.getAppSettings());
    dialogs.preferences.setViewSettings(&sr.getViewSettings());
    dialogs.preferences.setSelectionSettings(&sr.getSelectionSettings());
    dialogs.preferences.setThemePtr(&sr.getAppSettings().theme);
  }
  if (ctx.brush_system) {
    dialogs.preferences.setBrushSettings(
        &ctx.brush_system->getSettingsService());
    dialogs.import_monsters_controller.setDefinitionImportServices(
        &ctx.brush_system->getRegistry(),
        &ctx.brush_system->getTilesetService(),
        [pwm = ui ? ui->palette_window_manager.get() : nullptr]() {
          if (pwm) {
            pwm->refreshAfterCatalogMutation();
          }
        });
  }

  dialogs.preferences.setClientConfigCallback(
      [sm = ctx.state_manager, vm = ctx.version_manager,
       dlgs = ctx.dialogs]() {
        DialogCallbackWiring::openClientConfiguration(sm, vm, dlgs);
      });
  dialogs.preferences.setApplySettingsCallback(
      [sr = ctx.settings_registry, pm = ctx.platform_manager,
       bs = ctx.brush_system, vm = ctx.version_manager,
       fb = ctx.feedback_service]() {
        if (!sr) {
          return;
        }
        if (fb) {
          fb->setShowLoadWarningsDialogPreference(
              sr->getAppSettings().showLoadWarningsDialog);
        }
        if (pm) {
          pm->applyVisualSettings(sr->getAppSettings());
        }
        PersistenceManager::savePreferences(*sr, bs, vm);
      });

  dialogs.client_config_controller.setFeedbackSink(ctx.feedback_service);
  if (ctx.settings_registry) {
    dialogs.client_config_controller.init(
        &ctx.settings_registry->getVersionRegistry(),
        [sc = ui ? ui->startup_controller.get() : nullptr]() {
          if (sc) {
            sc->refreshAfterClientConfigChange();
          }
        },
        [cf = ctx.close_flow](uint32_t target_client_index) {
          if (cf) {
            cf->requestClientSwitch(target_client_index);
          }
        });
  }
}

void wireSetOutfitDialog(const AppWiringContext &ctx) {
  auto *ingame_box = ctx.ui ? ctx.ui->ingame_box_window.get() : nullptr;
  auto *set_outfit = ctx.dialogs ? &ctx.dialogs->set_outfit : nullptr;
  if (!ingame_box || !set_outfit) {
    return;
  }
  set_outfit->setAppSettings(
      ctx.settings_registry ? &ctx.settings_registry->getAppSettings()
                            : nullptr);
  ingame_box->setOpenSetOutfitCallback(
      [d = set_outfit](
          const Domain::PreviewPlayerProfile &cur,
          Services::ClientDataService * /*cd*/,
          Services::SpriteManager * /*sm*/,
          std::function<void(const Domain::PreviewPlayerProfile &)> on_apply) {
        d->open(cur, std::move(on_apply));
      });
}

void wireParityValidatorDialog(const AppWiringContext &ctx) {
  if (ctx.dialogs) {
    auto &parity_ctrl = ctx.dialogs->map_parity_validator_controller;
    parity_ctrl.setFeedbackSink(ctx.feedback_service);
    parity_ctrl.setLiveContextProvider([ctx]() {
      auto *session =
          ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
      return buildParityLiveContext(ctx, session);
    });
    parity_ctrl.setCallbacks(
        Presentation::MapParityValidatorController::Callbacks{
            .on_jump_to_pos =
                [mp = ctx.ui ? ctx.ui->map_panel.get() : nullptr](
                    const Domain::Position &pos) {
                  if (mp) {
                    mp->centerOnTile(pos);
                  }
                },
            .on_map_mutated =
                [tab_mgr = ctx.tab_manager, rm = ctx.rendering_manager](
                    Presentation::MapParityValidatorController::SessionID sid,
                    std::span<const Domain::Position> positions,
                    bool props_changed) {
                  if (!tab_mgr) {
                    return;
                  }
                  auto *target = tab_mgr->findSessionById(sid);
                  if (!target) {
                    return;
                  }
                  if (!positions.empty()) {
                    target->notifyTilesMutated(positions);
                  }
                  if (props_changed || positions.empty()) {
                    target->setModified(true);
                    if (rm) {
                      if (auto *state = rm->getRenderState(sid)) {
                        state->invalidateAll();
                      }
                    }
                  }
                },
        });
  }

  if (ctx.ui && ctx.ui->workspace_controller) {
    ctx.ui->workspace_controller->setParitySessionBoundCallback(
        [ctx](Core::IEditorSessionView *session) {
          DialogCallbackWiring::bindParityValidatorSession(ctx, session);
        });
    ctx.ui->workspace_controller->setParitySessionUnboundCallback(
        [dialogs = ctx.dialogs]() {
          if (dialogs) {
            dialogs->map_parity_validator_controller.resetSessionState();
          }
        });
  }
}

void wireMapPropertiesDialog(const AppWiringContext &ctx) {
  if (!ctx.dialogs) {
    return;
  }
  auto &ctrl = ctx.dialogs->map_properties_controller;
  auto *map_operations = ctx.ui ? ctx.ui->map_operations.get() : nullptr;

  ctrl.setFeedbackSink(ctx.feedback_service);
  ctrl.setFocusSessionCallback(
      [tabs = ctx.tab_manager](
          Presentation::MapPropertiesController::SessionID sid) {
        if (!tabs) {
          return;
        }
        int tab_idx = -1;
        if (tabs->findSessionById(sid, &tab_idx) != nullptr && tab_idx >= 0) {
          tabs->setActiveTab(tab_idx);
        }
      });
  ctrl.setCatalogProvider(
      [vm = ctx.version_manager, tabs = ctx.tab_manager]()
          -> Presentation::MapPropertiesController::CatalogSnapshot {
        const Services::ClientDataService *cd =
            (vm && vm->getClientData()) ? vm->getClientData() : nullptr;
        if (!cd && tabs) {
          if (const auto *session = tabs->getActiveSession()) {
            cd = session->getClientData();
          }
        }
        return cd ? Presentation::MapPropertiesController::CatalogSnapshot{
                        &cd->getItemDefinitionStore(), cd->getCatalogEpoch()}
                  : Presentation::MapPropertiesController::CatalogSnapshot{};
      });
  ctrl.setDetectedFluidMappingProvider(
      [vm = ctx.version_manager,
       tabs = ctx.tab_manager]() -> std::optional<Domain::FluidMapping> {
        if (vm && vm->getClientData()) {
          return vm->getClientData()->getDetectedFluidMapping();
        }
        if (tabs) {
          if (const auto *session = tabs->getActiveSession();
              session && session->getClientData()) {
            return session->getClientData()->getDetectedFluidMapping();
          }
        }
        return std::nullopt;
      });
  ctrl.setWorkspaceIntentLockedProvider(
      [tabs = ctx.tab_manager]() -> bool {
        return tabs && tabs->getTabCount() > 1;
      });
  ctrl.setClientVersionProvider(
      [vm = ctx.version_manager]() -> const Domain::ClientVersion * {
        return vm ? vm->getLoadedClientSnapshot() : nullptr;
      });
  ctrl.setZoneCodecRegistry(
      map_operations ? map_operations->getZoneCodecRegistry() : nullptr);
  ctrl.setFormatProfileChangedCallback(
      [tabs = ctx.tab_manager](
          Presentation::MapPropertiesController::SessionID sid) {
        if (!tabs) {
          return;
        }
        if (auto *session = tabs->findSessionById(sid)) {
          session->notifyFormatProfileChanged();
        }
      });
  ctrl.setSaveConvertedCopyCallback(
      [ops = map_operations](
          Presentation::MapPropertiesController::SessionID sid,
          const Domain::MapFormatProfile &profile, uint32_t items_major,
          uint32_t items_minor, bool remap_fluid_subtypes,
          std::function<void(bool accepted)> on_dialog_resolved) {
        if (ops) {
          ops->handleSaveConvertedCopy(sid, profile, items_major, items_minor,
                                       remap_fluid_subtypes,
                                       std::move(on_dialog_resolved));
        } else if (on_dialog_resolved) {
          on_dialog_resolved(false);
        }
      });
}

void wireSecondaryClientPreferences(const AppWiringContext &ctx) {
  if (!ctx.dialogs) {
    return;
  }
  auto &preferences = ctx.dialogs->preferences;

  preferences.setLoadSecondaryCallback(
      [ctx](const std::filesystem::path &folder_path) {
        auto *prefs = ctx.dialogs ? &ctx.dialogs->preferences : nullptr;
        auto *versions = ctx.settings_registry
                             ? &ctx.settings_registry->getVersionRegistry()
                             : nullptr;
        auto *config = ctx.settings_registry
                           ? &ctx.settings_registry->getConfig()
                           : nullptr;
        Core::UserFeedback::IOperationRunner *runner =
            ctx.operation_coordinator;
        Core::UserFeedback::IFeedbackSink *feedback_sink = ctx.feedback_service;

        if (!ctx.version_manager || !versions || !runner) {
          if (prefs) {
            prefs->setSecondaryLoadError(
                "Secondary client loader is unavailable.");
          }
          return;
        }

        auto snapshot =
            Services::SecondaryClientRegistrySnapshot::capture(*versions);
        struct SecondaryLoadState {
          std::unique_ptr<Services::SecondaryClientData> secondary;
          Services::SecondaryClientResult result;
        };
        auto state = std::make_shared<SecondaryLoadState>();

        if (prefs) {
          prefs->clearSecondaryLoadError();
        }

        const bool started = runner->startAsync(
            Core::UserFeedback::AsyncOperationSpec{
                .title = "Loading Secondary Client",
                .initial_stage = "Scanning client folder...",
                .cancellable = true,
                .determinate = false,
                .cancel_overrides_completion = true,
                .lock_session_id = std::nullopt,
                .freeze_scope = Core::UserFeedback::FreezeScope::Workspace,
                .worker =
                    [folder_path, snapshot = std::move(snapshot), state](
                        Core::UserFeedback::IProgressReporter &reporter)
                    -> Core::UserFeedback::JobState {
                  reporter.setIndeterminate(
                      "Loading secondary client assets...");
                  auto secondary =
                      std::make_unique<Services::SecondaryClientData>();
                  Services::SecondaryClientResult res =
                      secondary->loadFromFolder(
                          folder_path, snapshot,
                          Core::UserFeedback::makeCancelPredicate(reporter));
                  if (res.cancelled || reporter.isCancelled()) {
                    state->result = std::move(res);
                    state->secondary.reset();
                    return Core::UserFeedback::JobState::Cancelled;
                  }
                  state->result = std::move(res);
                  if (state->result.success) {
                    state->secondary = std::move(secondary);
                    return Core::UserFeedback::JobState::Completed;
                  }
                  return Core::UserFeedback::JobState::Failed;
                },
                .on_complete =
                    [ctx, prefs, config, feedback_sink,
                     state](Core::UserFeedback::JobState final_state) {
                      if (final_state ==
                          Core::UserFeedback::JobState::Cancelled) {
                        if (prefs) {
                          prefs->clearSecondaryLoadError();
                        }
                        if (feedback_sink) {
                          feedback_sink->postStatus({
                              .severity = Core::UserFeedback::Severity::Info,
                              .summary = "Secondary client loading cancelled.",
                              .source = "SecondaryClient",
                          });
                        }
                        return;
                      }

                      if (final_state !=
                              Core::UserFeedback::JobState::Completed ||
                          !state->result.success || !state->secondary) {
                        const std::string err =
                            state->result.error.empty()
                                ? "Failed to load secondary client. Verify "
                                  "the folder contains valid client assets "
                                  "(Tibia.dat/Tibia.spr or "
                                  "assets/catalog-content.json)."
                                : state->result.error;
                        if (prefs) {
                          prefs->setSecondaryLoadError(err);
                        }
                        if (feedback_sink) {
                          feedback_sink->postStatus({
                              .severity = Core::UserFeedback::Severity::Error,
                              .summary = err,
                              .source = "SecondaryClient",
                          });
                        }
                        spdlog::error("Failed to load secondary client: {}",
                                      err);
                        return;
                      }

                      if (prefs) {
                        prefs->clearSecondaryLoadError();
                      }
                      if (config) {
                        state->secondary->loadSettingsFromConfig(*config);
                      }

                      // Clear old SpriteManager reference before replacing
                      // SecondaryClientData so workers never hold stale refs.
                      if (auto *sm = ctx.version_manager->getSpriteManager()) {
                        sm->setSecondarySpriteSource(nullptr);
                      }

                      ctx.version_manager->setSecondaryClient(
                          std::move(state->secondary));

                      auto secondary_provider = [vm = ctx.version_manager]()
                          -> Services::SecondaryClientData * {
                        return vm ? vm->getSecondaryClient() : nullptr;
                      };
                      if (prefs) {
                        prefs->setSecondaryClientProvider(secondary_provider);
                      }

                      if (auto *sm = ctx.version_manager->getSpriteManager()) {
                        auto *sec = ctx.version_manager->getSecondaryClient();
                        sm->setSecondarySpriteSource(
                            sec ? sec->getSpriteSourceShared() : nullptr);
                      }

                      if (ctx.rendering_manager &&
                          ctx.rendering_manager->getRenderer()) {
                        ctx.rendering_manager->getRenderer()
                            ->getTileRenderer()
                            .setSecondaryClientProvider(secondary_provider);
                        ctx.rendering_manager->invalidateCache();
                      }

                      if (feedback_sink) {
                        feedback_sink->postStatus({
                            .severity = Core::UserFeedback::Severity::Success,
                            .summary = std::format(
                                "Secondary client {}.{:02} loaded ({} items).",
                                state->result.client_version / 100u,
                                state->result.client_version % 100u,
                                state->result.item_count),
                            .source = "SecondaryClient",
                        });
                      }
                      spdlog::info("Secondary client v{} loaded: {} items",
                                   state->result.client_version,
                                   state->result.item_count);
                    },
            });

        if (!started) {
          const std::string msg =
              "Cannot load secondary client while another operation is "
              "in progress.";
          if (prefs) {
            prefs->setSecondaryLoadError(msg);
          }
          if (feedback_sink) {
            feedback_sink->postStatus({
                .severity = Core::UserFeedback::Severity::Warning,
                .summary = msg,
                .source = "SecondaryClient",
            });
          }
        }
      });

  preferences.setUnloadSecondaryCallback([vm = ctx.version_manager,
                                          rm = ctx.rendering_manager]() {
    if (vm && vm->hasSecondaryClient()) {
      if (auto *sm = vm->getSpriteManager()) {
        sm->setSecondarySpriteSource(nullptr);
      }
      if (rm && rm->getRenderer()) {
        rm->getRenderer()->getTileRenderer().setSecondaryClientProvider(
            nullptr);
      }
      vm->clearSecondaryClient();
      if (rm) {
        rm->invalidateCache();
      }

      spdlog::info("Secondary client unloaded");
    }
  });

  preferences.setToggleSecondaryCallback(
      [vm = ctx.version_manager, rm = ctx.rendering_manager](bool active) {
        if (vm && vm->hasSecondaryClient()) {
          vm->getSecondaryClient()->setActive(active);
          if (rm) {
            rm->invalidateCache();
          }
          spdlog::info("Secondary client {}",
                       active ? "activated" : "deactivated");
        }
      });

  preferences.setSecondaryClientProvider(
      [vm = ctx.version_manager]() -> Services::SecondaryClientData * {
        return vm ? vm->getSecondaryClient() : nullptr;
      });
}

} // namespace

void DialogCallbackWiring::wire(const AppWiringContext &ctx) {
  wireCoreDialogsAndServices(ctx);
  wireSetOutfitDialog(ctx);
  wireSecondaryClientPreferences(ctx);
  wireParityValidatorDialog(ctx);
  wireMapPropertiesDialog(ctx);
}

void DialogCallbackWiring::openClientConfiguration(
    AppStateManager *state_manager, ClientVersionManager *version_manager,
    DialogContainer *dialogs) {
  if (!dialogs) {
    return;
  }
  if (state_manager &&
      state_manager->isInState(AppStateManager::State::Editor) &&
      version_manager && version_manager->hasLoadedClientSnapshot()) {
    dialogs->client_config_controller.open(
        version_manager->getLoadedClientIndex(),
        version_manager->getLoadedClientSnapshot());
  } else {
    dialogs->client_config_controller.open(0, nullptr);
  }
}

void DialogCallbackWiring::openMapProperties(const AppWiringContext &ctx) {
  if (!ctx.dialogs) {
    return;
  }
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  if (session && session->getMap()) {
    const auto *client_data =
        (ctx.version_manager && ctx.version_manager->getClientData())
            ? ctx.version_manager->getClientData()
            : session->getClientData();
    const auto *client_version =
        ctx.version_manager ? ctx.version_manager->getLoadedClientSnapshot()
                            : nullptr;
    auto *versions = ctx.settings_registry
                         ? &ctx.settings_registry->getVersionRegistry()
                         : nullptr;
    (void)ctx.dialogs->map_properties_controller.open({
        .dialog = &ctx.dialogs->map_properties,
        .map = session->getMap(),
        .versions = versions,
        .session_id = session->getID(),
        .client_data = client_data,
        .client_version = client_version,
        .document = session,
        .history = session,
        .feedback = ctx.feedback_service,
    });
  }
}

void DialogCallbackWiring::openExportMinimap(const AppWiringContext &ctx) {
  if (!ctx.dialogs) {
    return;
  }
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  std::string base = "minimap";
  if (session && !session->getFilePath().empty()) {
    base = Utils::fromUtf8Path(session->getFilePath().stem());
  }
  const std::string dir =
      ctx.settings_registry
          ? ctx.settings_registry->getAppSettings().minimapExportDir
          : "";
  const int16_t floor =
      (ctx.ui && ctx.ui->map_panel) ? ctx.ui->map_panel->getCurrentFloor() : 7;
  ctx.dialogs->export_minimap.show(dir, base, floor);
}

void DialogCallbackWiring::bindParityValidatorSession(
    const AppWiringContext &ctx, Core::IEditorSessionView *session) {
  if (!ctx.dialogs) {
    return;
  }
  if (!session || !session->getMap()) {
    ctx.dialogs->map_parity_validator_controller.resetSessionState();
    return;
  }

  ctx.dialogs->map_parity_validator_controller.onSessionChanged(
      session->getID());
  if (ctx.version_manager && ctx.version_manager->getSpriteManager()) {
    ctx.version_manager->getSpriteManager()->setActiveFluidMapping(
        session->getMap()->getFormatProfile().fluid_mapping);
  }
}

} // namespace MapEditor
