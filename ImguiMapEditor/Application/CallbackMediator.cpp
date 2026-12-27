#include "CallbackMediator.h"

#include "AppStateManager.h"
#include "Application/DialogContainer.h"
#include "Application/PropertiesWiring.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Brushes/BrushController.h"
#include "ClientVersionManager.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/Config.h"
#include "Core/ICanvasModeService.h"
#include "MapOperationHandler.h"
#include "MapTabManager.h"
#include "Platform/GlfwWindow.h"
#include "Platform/PlatformCallbackRouter.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Presentation/MainWindow.h"
#include "Presentation/NotificationHelper.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/AppSettings.h"
#include "Services/ViewSettings.h"
#include "SessionWiringService.h"
#include "UI/Dialogs/ExportMinimapDialog.h"
#include "UI/Dialogs/SetOutfitDialog.h"
#include "UI/Dialogs/UnsavedChangesModal.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"
#include <format>
#include <memory>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor {

void createInstantUnnamedMap(const CallbackMediator::Context &ctx) {
  if (!ctx.tab_manager || !ctx.map_operations)
    return;
  auto *session = ctx.tab_manager->getActiveSession();
  if (!session || !session->getMap())
    return;
  auto *map = session->getMap();
  uint32_t num = ctx.tab_manager->nextUnnamedNumber();
  AppLogic::NewMapConfig config;
  config.map_name =
      (num == 1) ? "unnamed.otbm" : std::format("unnamed-{}.otbm", num);
  config.map_width = map->getWidth();
  config.map_height = map->getHeight();
  config.otbm_version = map->getVersion().otbm_version;
  config.items_major = map->getVersion().items_major_version;
  config.items_minor = map->getVersion().items_minor_version;
  config.description = map->getDescription();
  config.format_profile = map->getFormatProfile();
  if (ctx.version_manager && ctx.version_manager->hasWorkspaceMappingIntent()) {
    const auto &intent = *ctx.version_manager->getWorkspaceMappingIntent();
    config.format_profile->spawn_mode = intent.spawn_mode;
    config.format_profile->spawn_codec_id = intent.spawn_codec_id;
    config.format_profile->zone_system_id = intent.zone_system_id;
  }
  ctx.map_operations->handleNewMapDirect(config);
}

void openMapPropertiesDialog(const CallbackMediator::Context &ctx) {
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  if (session && session->getMap() && ctx.map_properties_controller) {
    const auto *client_data =
        (ctx.version_manager && ctx.version_manager->getClientData())
            ? ctx.version_manager->getClientData()
            : session->getClientData();
    const auto *client_version =
        ctx.version_manager ? ctx.version_manager->getLoadedClientSnapshot()
                            : nullptr;
    (void)ctx.map_properties_controller->open({
        .dialog = ctx.map_properties,
        .map = session->getMap(),
        .versions = ctx.versions,
        .session_id = session->getID(),
        .client_data = client_data,
        .client_version = client_version,
    });
  }
}

Presentation::MapParityValidatorController::LiveContext
buildParityLiveContext(const CallbackMediator::Context &ctx,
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
  live.view_settings = ctx.view_settings;
  return live;
}

void bindParityValidatorSession(const CallbackMediator::Context &ctx,
                                AppLogic::EditorSession *session) {
  if (!ctx.dialogs) {
    return;
  }
  if (!session || !session->getMap()) {
    ctx.dialogs->map_parity_validator_controller.resetSessionState();
    if (ctx.main_window) {
      ctx.main_window->setActiveMapStatusPill({});
    }
    return;
  }

  ctx.dialogs->map_parity_validator_controller.onSessionChanged(
      session->getID());
  const auto &report = ctx.dialogs->map_parity_validator_controller.rescan();
  const auto *client_version =
      ctx.version_manager ? ctx.version_manager->getLoadedClientSnapshot()
                          : nullptr;
  if (ctx.main_window) {
    ctx.main_window->setActiveMapStatusPill(
        Presentation::MainWindow::buildActiveMapStatusPill(
            session->getMap(), &report, client_version));
  }
  if (ctx.version_manager && ctx.version_manager->getSpriteManager()) {
    ctx.version_manager->getSpriteManager()->setActiveFluidMapping(
        session->getMap()->getFormatProfile().fluid_mapping);
  }
}

void CallbackMediator::closePropertiesDialogs(const Context &ctx) {
  PropertiesWiring::cancelAll(ctx.dialogs);
}

void CallbackMediator::requestCloseTabWithUnsavedCheck(const Context &ctx,
                                                       int index) {
  if (!ctx.tab_manager || index < 0 ||
      index >= ctx.tab_manager->getTabCount()) {
    return;
  }
  auto *session = ctx.tab_manager->getSession(index);
  if (!session) {
    return;
  }
  const auto target_sid = session->getID();

  auto perform_close = [ctx, target_sid]() {
    if (!ctx.tab_manager) {
      return;
    }
    int live_index = -1;
    for (int i = 0; i < ctx.tab_manager->getTabCount(); ++i) {
      if (auto *s = ctx.tab_manager->getSession(i);
          s && s->getID() == target_sid) {
        live_index = i;
        break;
      }
    }
    if (live_index >= 0) {
      CallbackMediator::closePropertiesDialogs(ctx);
      if (ctx.request_close_tab) {
        ctx.request_close_tab(live_index);
      }
    }
  };

  if (session->isModified() && ctx.unsaved_modal && ctx.map_operations) {
    ctx.unsaved_modal->setSaveCallback([ctx, target_sid, perform_close]() {
      ctx.map_operations->handleSaveSession(target_sid, perform_close, {});
    });
    ctx.unsaved_modal->setDiscardCallback(perform_close);
    ctx.unsaved_modal->show(session->getDisplayName());
  } else {
    perform_close();
  }
}

namespace {

SearchMediator::Context
makeSearchMediatorContext(const CallbackMediator::Context &ctx) noexcept {
  return SearchMediator::Context{
      .tab_manager = ctx.tab_manager,
      .version_manager = ctx.version_manager,
      .app_settings = ctx.app_settings,
      .settings_registry = ctx.settings_registry,
      .brush_system = ctx.brush_system,
      .mode_coordinator = ctx.mode_coordinator,
      .map_panel = ctx.map_panel,
      .palette_window_manager = ctx.palette_window_manager,
      .dialogs = ctx.dialogs,
      .menu_bar = ctx.menu_bar,
      .hotkey = ctx.hotkey,
      .workspace_controller = ctx.workspace_controller,
      .search_controller = ctx.search_controller,
      .search_results_panel = ctx.search_results_panel,
      .find_item_dialog = ctx.find_item_dialog,
      .search_clear_confirm = ctx.search_clear_confirm,
      .search_clear_controller = ctx.search_clear_controller,
  };
}

PropertiesWiring::Context
makePropertiesWiringContext(const CallbackMediator::Context &ctx) noexcept {
  return PropertiesWiring::Context{
      .tab_manager = ctx.tab_manager,
      .version_manager = ctx.version_manager,
      .app_settings = ctx.app_settings,
      .view_settings = ctx.view_settings,
      .selection_settings = ctx.selection_settings,
      .brush_system = ctx.brush_system,
      .brush_controller = ctx.brush_controller,
      .mode_coordinator = ctx.mode_coordinator,
      .map_panel = ctx.map_panel,
      .browse_tile = ctx.browse_tile,
      .palette_window_manager = ctx.palette_window_manager,
      .input_controller = ctx.input_controller,
      .hotkey = ctx.hotkey,
      .search_controller = ctx.search_controller,
      .workspace_controller = ctx.workspace_controller,
      .dialogs = ctx.dialogs,
      .clipboard = ctx.clipboard,
      .technical_items = ctx.technical_items,
  };
}

void wireTabSessionCallbacks(
    const CallbackMediator::Context &ctx,
    std::shared_ptr<bool> suppressModifiedInvalidation) {
  ctx.tab_manager->setTabChangedCallback([ctx](int old_index, int new_index) {
    CallbackMediator::closePropertiesDialogs(ctx);
    auto *old_session =
        (old_index >= 0) ? ctx.tab_manager->getSession(old_index) : nullptr;
    if (ctx.input_controller) {
      ctx.input_controller->resetInputState(old_session);
      if (ctx.version_manager) {
        ctx.input_controller->setClientDataService(
            ctx.version_manager->getClientData());
        ctx.input_controller->setSpriteManager(
            ctx.version_manager->getSpriteManager());
      }
    }
    if (old_session) {
      auto &state = old_session->getViewState();
      state.camera_x = ctx.map_panel->getCameraPosition().x;
      state.camera_y = ctx.map_panel->getCameraPosition().y;
      state.zoom = ctx.map_panel->getZoom();
      state.current_floor = ctx.map_panel->getCurrentFloor();
      state.lighting_enabled = ctx.view_settings->map_lighting_enabled;
      state.server_light_intensity =
          ctx.view_settings->map_server_light_intensity;
      state.server_light_color = ctx.view_settings->map_server_light_color;
      state.client_ambient_percent =
          ctx.view_settings->map_client_ambient_percent;
      state.ambient_light = ctx.view_settings->map_ambient_light;
      state.show_ingame_box = ctx.view_settings->show_ingame_box;
      ctx.minimap->saveState(old_session->getMinimapState());
      ctx.ingame_box->saveState(old_session->getIngamePreviewState());
      ctx.browse_tile->saveState(*old_session);
    }

    auto *session = ctx.tab_manager->getSession(new_index);
    ctx.map_panel->setEditorSession(session);

    if (session) {
      session->setViewSettings(ctx.view_settings);
      session->setSelectionSettings(
          ctx.selection_settings
              ? ctx.selection_settings
              : (ctx.input_controller
                     ? &ctx.input_controller->getSelectionSettings()
                     : nullptr));
      if (ctx.brush_system) {
        session->setBrushSystem(ctx.brush_system);
      }
      const auto &state = session->getViewState();

      if (session->getMap()) {
        ctx.map_panel->setMapBounds(session->getMap()->getWidth(),
                                    session->getMap()->getHeight());
      }

      ctx.map_panel->setZoom(state.zoom);
      ctx.map_panel->setCameraPosition(state.camera_x, state.camera_y);
      ctx.map_panel->setCurrentFloor(static_cast<int16_t>(state.current_floor));
      ctx.view_settings->map_lighting_enabled = state.lighting_enabled;
      ctx.view_settings->map_server_light_intensity =
          state.server_light_intensity;
      ctx.view_settings->map_server_light_color = state.server_light_color;
      ctx.view_settings->map_client_ambient_percent =
          state.client_ambient_percent;
      ctx.view_settings->map_ambient_light = state.ambient_light;
      ctx.view_settings->show_ingame_box = state.show_ingame_box;
      ctx.minimap->setMap(session->getMap(),
                          ctx.version_manager->getClientData());
      ctx.minimap->restoreState(session->getMinimapState());
      ctx.ingame_box->restoreState(session->getIngamePreviewState());
      ctx.browse_tile->restoreState(*session);
      ctx.browse_tile->reset();
    } else {
      if (ctx.minimap) {
        ctx.minimap->setMap(nullptr, nullptr);
      }
      if (ctx.browse_tile) {
        ctx.browse_tile->reset();
      }
    }

    if (ctx.mode_coordinator) {
      ctx.mode_coordinator->onTabSwitched();
      SessionWiringService::handleTabSessionSwitch(
          old_session, session, ctx.brush_controller, *ctx.mode_coordinator,
          ctx.palette_window_manager, ctx.rendering_manager,
          ctx.version_manager ? ctx.version_manager->getClientData() : nullptr);
    }

    SearchMediator::onTabChanged(makeSearchMediatorContext(ctx), session);
    if (ctx.replace_mediator) {
      ctx.replace_mediator->onTabChanged(session);
    }
    bindParityValidatorSession(ctx, session);
  });

  ctx.tab_manager->setSessionTilesMutatedCallback(
      [ctx, suppressModifiedInvalidation](
          std::span<const Domain::Position> positions) {
        if (positions.empty() || !ctx.tab_manager) return;
        auto *session = ctx.tab_manager->getActiveSession();
        if (!session) return;
        if (ctx.rendering_manager) {
          ctx.rendering_manager->invalidateTiles(session->getID(), positions);
        }
        *suppressModifiedInvalidation = true;
        session->setModified(true);
        *suppressModifiedInvalidation = false;
      });

  ctx.tab_manager->setSessionModifiedCallback(
      [ctx, suppressModifiedInvalidation](bool /*modified*/) {
        if (auto *session = ctx.tab_manager->getActiveSession()) {
          if (ctx.version_manager && ctx.tab_manager->getTabCount() == 1 &&
              session->getMap()) {
            ctx.version_manager->setWorkspaceMappingIntent(
                session->getMap()->getFormatProfile());
          }
          if (!*suppressModifiedInvalidation && ctx.rendering_manager) {
            if (auto *state =
                    ctx.rendering_manager->getRenderState(session->getID())) {
              state->invalidateAll();
            }
          }
        }
      });
}

} // namespace

void CallbackMediator::wireAll(Context &ctx) {
  if (ctx.ingame_box && ctx.set_outfit) {
    ctx.set_outfit->setAppSettings(ctx.app_settings);
    ctx.ingame_box->setOpenSetOutfitCallback(
        [d = ctx.set_outfit](
            const Domain::PreviewPlayerProfile &cur,
            Services::ClientDataService *cd, Services::SpriteManager *sm,
            std::function<void(const Domain::PreviewPlayerProfile &)>
                on_apply) { d->open(cur, cd, sm, std::move(on_apply)); });
  }

  wirePlatformCallbacks(ctx);
  wireTabCallbacks(ctx);
  wireMapOperationCallbacks(ctx);
  wireMenuCallbacks(ctx);
  wireSecondaryClientCallbacks(ctx);
  wireRibbonCallbacks(ctx);
  wireCleanupCallbacks(ctx);
  wireInputCallbacks(ctx);
  wireMinimapCallbacks(ctx);
  if (ctx.dialogs) {
    auto &parity_ctrl = ctx.dialogs->map_parity_validator_controller;
    parity_ctrl.setLiveContextProvider([ctx]() {
      auto *session =
          ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
      return buildParityLiveContext(ctx, session);
    });
    parity_ctrl.setCallbacks(
        Presentation::MapParityValidatorController::Callbacks{
            .on_jump_to_pos =
                [mp = ctx.map_panel](const Domain::Position &pos) {
                  if (mp) {
                    mp->centerOnTile(pos);
                  }
                },
            .on_notify =
                [notify = ctx.on_notification](Core::NotificationLevel level,
                                               std::string_view message) {
                  if (!notify) {
                    return;
                  }
                  using NT = AppLogic::MapOperationHandler::NotificationType;
                  NT nt = NT::Info;
                  switch (level) {
                  case Core::NotificationLevel::Success:
                    nt = NT::Success;
                    break;
                  case Core::NotificationLevel::Error:
                    nt = NT::Error;
                    break;
                  case Core::NotificationLevel::Warning:
                    nt = NT::Warning;
                    break;
                  case Core::NotificationLevel::Info:
                    nt = NT::Info;
                    break;
                  }
                  notify(static_cast<int>(nt), std::string(message));
                },
            .on_map_mutated =
                [tab_mgr = ctx.tab_manager, rm = ctx.rendering_manager](
                    Presentation::MapParityValidatorController::SessionID sid,
                    std::span<const Domain::Position> positions,
                    bool props_changed) {
                  if (!tab_mgr) {
                    return;
                  }
                  AppLogic::EditorSession *target = nullptr;
                  for (int i = 0; i < tab_mgr->getTabCount(); ++i) {
                    if (auto *s = tab_mgr->getSession(i);
                        s && s->getID() == sid) {
                      target = s;
                      break;
                    }
                  }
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
            .on_focus_session =
                [tab_mgr = ctx.tab_manager](
                    Presentation::MapParityValidatorController::SessionID sid) {
                  if (!tab_mgr || sid == 0u) {
                    return;
                  }
                  for (int i = 0; i < tab_mgr->getTabCount(); ++i) {
                    if (auto *s = tab_mgr->getSession(i);
                        s && s->getID() == sid) {
                      tab_mgr->setActiveTab(i);
                      return;
                    }
                  }
                },
        });
  }
  if (ctx.map_panel && ctx.dialogs) {
    ctx.map_panel->setParityValidator(
        &ctx.dialogs->map_parity_validator_controller.getValidator());
  }
  if (ctx.workspace_controller) {
    ctx.workspace_controller->setParitySessionBoundCallback(
        [ctx](AppLogic::EditorSession *session) {
          bindParityValidatorSession(ctx, session);
        });
    ctx.workspace_controller->setParitySessionUnboundCallback([ctx]() {
      if (ctx.dialogs) {
        ctx.dialogs->map_parity_validator_controller.resetSessionState();
      }
      if (ctx.main_window) {
        ctx.main_window->setActiveMapStatusPill({});
      }
    });
  }

  if (ctx.map_properties_controller) {
    ctx.map_properties_controller->setCatalogProvider(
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
    ctx.map_properties_controller->setDetectedFluidMappingProvider(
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
    ctx.map_properties_controller->setWorkspaceIntentLockedProvider(
        [tabs = ctx.tab_manager]() -> bool {
          return tabs && tabs->getTabCount() > 1;
        });
    ctx.map_properties_controller->setClientVersionProvider(
        [vm = ctx.version_manager]() -> const Domain::ClientVersion * {
          return vm ? vm->getLoadedClientSnapshot() : nullptr;
        });
    ctx.map_properties_controller->setZoneCodecRegistry(
        ctx.map_operations ? ctx.map_operations->getZoneCodecRegistry()
                           : nullptr);
    ctx.map_properties_controller->setSaveConvertedCopyCallback(
        [ops = ctx.map_operations](const Domain::MapFormatProfile &profile,
                                   uint32_t items_major, uint32_t items_minor,
                                   bool remap_fluid_subtypes) {
          if (ops) {
            ops->handleSaveConvertedCopy(profile, items_major, items_minor,
                                         remap_fluid_subtypes);
          }
        });
  }

  PropertiesWiring::wire(makePropertiesWiringContext(ctx));
  SearchMediator::wire(makeSearchMediatorContext(ctx));
  spdlog::info("CallbackMediator: All callbacks wired");
}

void CallbackMediator::wireInputCallbacks(Context &ctx) {
  if (!ctx.input_controller) return;
  ctx.input_controller->setViewSettings(ctx.view_settings);
  ctx.input_controller->setNotifyCallback(ctx.on_notification);
  if (ctx.version_manager) {
    ctx.input_controller->setSpriteManager(
        ctx.version_manager->getSpriteManager());
  }
  if (ctx.brush_system) {
    ctx.input_controller->setBrushSystem(ctx.brush_system);
  }
}

void openExportMinimapDialog(const CallbackMediator::Context &ctx) {
  if (!ctx.export_minimap) return;
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  std::string base = "minimap";
  if (session && !session->getFilePath().empty()) {
    base = Utils::fromUtf8Path(session->getFilePath().stem());
  }
  const std::string dir =
      ctx.app_settings ? ctx.app_settings->minimapExportDir : "";
  const int16_t floor = ctx.map_panel ? ctx.map_panel->getCurrentFloor() : 7;
  ctx.export_minimap->show(dir, base, floor);
}

void CallbackMediator::wireMinimapCallbacks(Context &ctx) {
  if (!ctx.minimap) return;
  ctx.minimap->setViewportSyncCallback(
      [map_panel = ctx.map_panel](int32_t x, int32_t y, int16_t z) {
        if (!map_panel) return;
        const float off = Rendering::FloorIterator::getFloorOffset(z, z) /
                          Config::Rendering::TILE_SIZE;
        map_panel->setCurrentFloor(z);
        map_panel->setCameraPosition(static_cast<float>(x) + 0.5f - off,
                                     static_cast<float>(y) + 0.5f - off);
      });
  ctx.minimap->setExportMinimapCallback(
      [ctx]() { openExportMinimapDialog(ctx); });
}

void CallbackMediator::wirePlatformCallbacks(Context &ctx) {
  GLFWwindow *native = static_cast<GLFWwindow *>(ctx.window->getNativeHandle());
  ctx.callback_router->initialize(native, ctx.hotkey, [ctx]() {
    return ctx.state_manager->isInState(AppStateManager::State::Editor);
  });
}

void CallbackMediator::wireTabCallbacks(Context &ctx) {
  auto suppressModifiedInvalidation = std::make_shared<bool>(false);

  if (ctx.brush_controller) {
    ctx.brush_controller->setTilesMutatedCallback(
        [ctx, suppressModifiedInvalidation](
            const std::vector<Domain::Position> &positions) {
          if (positions.empty() || !ctx.tab_manager) {
            return;
          }

          auto *session = ctx.tab_manager->getActiveSession();
          if (!session) {
            return;
          }

          session->reconcileSearchResults(positions);
          session->updateUniquenessIndexForTiles(positions);

          if (ctx.rendering_manager) {
            ctx.rendering_manager->invalidateTiles(session->getID(), positions);
          }

          *suppressModifiedInvalidation = true;
          session->setModified(true);
          *suppressModifiedInvalidation = false;
        });
  }

  if (ctx.main_window) {
    ctx.main_window->setCloseTabCallback([ctx](int index) {
      CallbackMediator::requestCloseTabWithUnsavedCheck(ctx, index);
    });
    ctx.main_window->setOpenMapPropertiesCallback(
        [ctx]() { openMapPropertiesDialog(ctx); });
    ctx.main_window->setOpenParityValidatorCallback([ctx]() {
      if (ctx.dialogs) {
        ctx.dialogs->map_parity_validator_controller.open();
      }
    });
  }

  ctx.hotkey->setSaveCallback([ctx]() {
    if (ctx.map_operations) {
      ctx.map_operations->handleSaveMap();
    }
  });
  ctx.hotkey->setNewMapCallback([ctx]() { createInstantUnnamedMap(ctx); });
  ctx.hotkey->setOpenMapCallback([ctx]() {
    if (ctx.map_operations) {
      ctx.map_operations->handleOpenMap();
    }
  });
  ctx.hotkey->setSaveAsMapCallback([ctx]() {
    if (ctx.map_operations) {
      ctx.map_operations->handleSaveAsMap();
    }
  });
  wireCloseMapLogic(ctx, [ctx](std::function<void()> cb) {
    ctx.hotkey->setCloseMapCallback(cb);
  });
  ctx.hotkey->setEditTownsCallback([pwm = ctx.palette_window_manager]() {
    if (pwm) {
      pwm->showOrFocusPalette("hardcoded:town");
    }
  });
  ctx.hotkey->setMapPropertiesCallback(
      [ctx]() { openMapPropertiesDialog(ctx); });

  wireTabSessionCallbacks(ctx, std::move(suppressModifiedInvalidation));
}

} // namespace MapEditor
