#include "Application/MapCallbackWiring.h"

#include <cstdint>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/DialogCallbackWiring.h"
#include "Application/EditorSession.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/PropertiesWiring.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Application/SessionWiringService.h"
#include "Application/UIComponentContainer.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/MapInputController.h"
#include "Core/Config.h"
#include "Core/FloorIterator.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include "Presentation/MainWindow.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/SettingsRegistry.h"
#include "Services/ViewSettings.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/MinimapWindow.h"

namespace MapEditor {

namespace {

void saveSessionUiState(const AppWiringContext &ctx,
                        AppLogic::EditorSession &old_session) {
  auto *ui = ctx.ui;
  auto *view_settings =
      ctx.settings_registry ? &ctx.settings_registry->getViewSettings()
                            : nullptr;
  auto &state = old_session.getViewState();
  if (ui && ui->map_panel) {
    state.camera_x = ui->map_panel->getCameraPosition().x;
    state.camera_y = ui->map_panel->getCameraPosition().y;
    state.zoom = ui->map_panel->getZoom();
    state.current_floor = ui->map_panel->getCurrentFloor();
  }
  if (view_settings) {
    state.lighting_enabled = view_settings->map_lighting_enabled;
    state.server_light_intensity = view_settings->map_server_light_intensity;
    state.server_light_color = view_settings->map_server_light_color;
    state.client_ambient_percent = view_settings->map_client_ambient_percent;
    state.show_ingame_box = view_settings->show_ingame_box;
  }
  if (ui && ui->minimap_window) {
    ui->minimap_window->saveState(old_session.getMinimapState());
  }
  if (ui && ui->ingame_box_window) {
    ui->ingame_box_window->saveState(old_session.getIngamePreviewState());
  }
  if (ui && ui->browse_tile_window) {
    ui->browse_tile_window->saveState(old_session);
  }
}

void restoreSessionUiState(const AppWiringContext &ctx,
                           AppLogic::EditorSession &session) {
  auto *ui = ctx.ui;
  auto *sr = ctx.settings_registry;
  auto *view_settings = sr ? &sr->getViewSettings() : nullptr;
  auto *selection_settings = sr ? &sr->getSelectionSettings() : nullptr;

  session.setViewSettings(view_settings);
  session.setSelectionSettings(
      selection_settings
          ? selection_settings
          : ((ui && ui->input_controller)
                 ? &ui->input_controller->getSelectionSettings()
                 : nullptr));
  if (ctx.brush_system) {
    session.setBrushSystem(ctx.brush_system);
  }

  const auto &state = session.getViewState();
  if (ui && ui->map_panel) {
    if (session.getMap()) {
      ui->map_panel->setMapBounds(session.getMap()->getWidth(),
                                  session.getMap()->getHeight());
    }
    ui->map_panel->setZoom(state.zoom);
    ui->map_panel->setCameraPosition(state.camera_x, state.camera_y);
    ui->map_panel->setCurrentFloor(static_cast<int16_t>(state.current_floor));
  }
  if (view_settings) {
    view_settings->map_lighting_enabled = state.lighting_enabled;
    view_settings->map_server_light_intensity = state.server_light_intensity;
    view_settings->map_server_light_color = state.server_light_color;
    view_settings->map_client_ambient_percent = state.client_ambient_percent;
    view_settings->show_ingame_box = state.show_ingame_box;
  }
  if (ui && ui->minimap_window) {
    ui->minimap_window->setMap(
        session.getMap(),
        ctx.version_manager ? ctx.version_manager->getClientData() : nullptr);
    ui->minimap_window->restoreState(session.getMinimapState());
  }
  if (ui && ui->ingame_box_window) {
    ui->ingame_box_window->restoreState(session.getIngamePreviewState());
  }
  if (ui && ui->browse_tile_window) {
    ui->browse_tile_window->restoreState(session);
    ui->browse_tile_window->reset();
  }
}

void clearSessionUiState(const AppWiringContext &ctx) {
  if (!ctx.ui) {
    return;
  }
  if (ctx.ui->minimap_window) {
    ctx.ui->minimap_window->setMap(nullptr, nullptr);
  }
  if (ctx.ui->browse_tile_window) {
    ctx.ui->browse_tile_window->reset();
  }
}

void handleTabChanged(const AppWiringContext &ctx, int old_index,
                      int new_index) {
  auto *old_session =
      (old_index >= 0) ? ctx.tab_manager->getSession(old_index) : nullptr;
  if (old_session) {
    PropertiesWiring::flushBrowseTileEdit(ctx, old_session);
  }
  PropertiesWiring::cancelForTabSwitch(ctx.dialogs);
  if (ctx.ui && ctx.ui->input_controller) {
    ctx.ui->input_controller->resetInputState(old_session);
    if (ctx.version_manager) {
      ctx.ui->input_controller->setClientDataService(
          ctx.version_manager->getClientData());
      ctx.ui->input_controller->setSpriteManager(
          ctx.version_manager->getSpriteManager());
    }
  }
  if (old_session) {
    saveSessionUiState(ctx, *old_session);
  }

  auto *session = ctx.tab_manager->getSession(new_index);
  if (ctx.ui && ctx.ui->map_panel) {
    ctx.ui->map_panel->setEditorSession(session);
  }
  if (session) {
    restoreSessionUiState(ctx, *session);
    if (ctx.ui && ctx.ui->main_window) {
      ctx.ui->main_window->requestFocusActiveTab();
    }
  } else {
    clearSessionUiState(ctx);
  }

  if (ctx.mode_coordinator) {
    ctx.mode_coordinator->onTabSwitched();
    SessionWiringService::handleTabSessionSwitch(
        old_session, session,
        ctx.brush_system ? &ctx.brush_system->getController() : nullptr,
        *ctx.mode_coordinator,
        ctx.ui ? ctx.ui->palette_window_manager.get() : nullptr,
        ctx.rendering_manager,
        ctx.version_manager ? ctx.version_manager->getClientData() : nullptr);
  }

  if (ctx.search_mediator) {
    ctx.search_mediator->onTabChanged(session);
  }
  if (ctx.replace_mediator) {
    ctx.replace_mediator->onTabChanged(session);
  }
  DialogCallbackWiring::bindParityValidatorSession(ctx, session);
}

void wireTabAndSessionCallbacks(const AppWiringContext &ctx) {
  MapCallbackWiring::wireBrushController(
      ctx.brush_system ? &ctx.brush_system->getController() : nullptr,
      ctx.tab_manager);

  if (ctx.ui && ctx.ui->main_window) {
    ctx.ui->main_window->setCloseTabCallback([cf = ctx.close_flow](int index) {
      if (cf) {
        cf->requestCloseTabByIndex(index);
      }
    });
  }

  if (!ctx.tab_manager) {
    return;
  }

  ctx.tab_manager->setTabChangedCallback(
      [ctx](int old_index, int new_index) {
        handleTabChanged(ctx, old_index, new_index);
      });

  // Pure render-cache invalidation ONLY - never mutates dirty state so
  // MapInstance::undo()/redo() stay strictly in control of modified_.
  ctx.tab_manager->setSessionTilesMutatedCallback(
      [rm = ctx.rendering_manager](
          AppLogic::EditorSession::SessionID session_id,
          std::span<const Domain::Position> positions) {
        if (positions.empty() || !rm || session_id == 0u) {
          return;
        }
        rm->invalidateTiles(session_id, positions);
      });

  // Dirty-state transitions NEVER trigger RenderState::invalidateAll().
  ctx.tab_manager->setSessionModifiedCallback(
      [tabs = ctx.tab_manager, vm = ctx.version_manager](
          AppLogic::EditorSession::SessionID session_id, bool /*modified*/) {
        if (!tabs || !vm || tabs->getTabCount() != 1) {
          return;
        }
        if (auto *session = tabs->findSessionById(session_id);
            session && session->getMap()) {
          vm->setWorkspaceMappingIntent(session->getMap()->getFormatProfile());
        }
      });

  ctx.tab_manager->setSessionFormatProfileChangedCallback(
      [tabs = ctx.tab_manager, vm = ctx.version_manager](
          AppLogic::EditorSession::SessionID session_id) {
        if (!tabs || !vm) {
          return;
        }
        if (auto *session = tabs->findSessionById(session_id);
            session && session->getMap()) {
          const auto &profile = session->getMap()->getFormatProfile();
          if (tabs->getTabCount() == 1) {
            vm->setWorkspaceMappingIntent(profile);
          }
          if (auto *sm = vm->getSpriteManager();
              sm && tabs->getActiveSession() == session) {
            sm->setActiveFluidMapping(profile.fluid_mapping);
          }
        }
      });

  ctx.tab_manager->setSessionMapBoundsChangedCallback(
      [tabs = ctx.tab_manager,
       map_panel = ctx.ui ? ctx.ui->map_panel.get() : nullptr,
       minimap = ctx.ui ? ctx.ui->minimap_window.get() : nullptr](
          AppLogic::EditorSession::SessionID session_id, uint16_t width,
          uint16_t height) {
        if (!tabs) {
          return;
        }
        const auto *active = tabs->getActiveSession();
        if (!active || active->getID() != session_id) {
          return;
        }
        if (map_panel) {
          map_panel->setMapBounds(width, height);
        }
        if (minimap) {
          minimap->forceRefresh();
        }
      });
}

void wireMapOperationCallbacks(const AppWiringContext &ctx) {
  auto *map_operations = ctx.ui ? ctx.ui->map_operations.get() : nullptr;
  if (!map_operations) {
    return;
  }
  map_operations->setClientVersionManager(ctx.version_manager);
  map_operations->setMapLoadedCallback(
      [tabs = ctx.tab_manager, dlgs = ctx.dialogs,
       sw = ctx.session_wiring](auto map, auto client_data,
                                auto sprite_manager, const auto &center) {
        const bool is_second_map_in_workspace =
            (client_data == nullptr) && tabs && tabs->getTabCount() > 0;
        if (is_second_map_in_workspace) {
          PropertiesWiring::cancelForTabSwitch(dlgs);
        } else {
          PropertiesWiring::cancelAll(dlgs);
        }
        if (sw) {
          sw->activateLoadedMap(std::move(map), std::move(client_data),
                                std::move(sprite_manager), center);
        }
      });
}

void wireInputCallbacks(const AppWiringContext &ctx) {
  auto *input_controller = ctx.ui ? ctx.ui->input_controller.get() : nullptr;
  if (!input_controller) {
    return;
  }
  input_controller->setViewSettings(
      ctx.settings_registry ? &ctx.settings_registry->getViewSettings()
                            : nullptr);
  if (ctx.version_manager) {
    input_controller->setSpriteManager(
        ctx.version_manager->getSpriteManager());
  }
  if (ctx.brush_system) {
    input_controller->setBrushSystem(ctx.brush_system);
  }
}

void wireMinimapCallbacks(const AppWiringContext &ctx) {
  auto *minimap = ctx.ui ? ctx.ui->minimap_window.get() : nullptr;
  if (!minimap) {
    return;
  }
  minimap->setViewportSyncCallback(
      [map_panel = ctx.ui->map_panel.get()](int32_t x, int32_t y, int16_t z) {
        if (!map_panel) {
          return;
        }
        const float off = Core::FloorIterator::getFloorOffset(z, z) /
                          Config::Rendering::TILE_SIZE;
        map_panel->setCurrentFloor(z);
        map_panel->setCameraPosition(static_cast<float>(x) + 0.5f - off,
                                     static_cast<float>(y) + 0.5f - off);
      });
  minimap->setExportMinimapCallback(
      [ctx]() { DialogCallbackWiring::openExportMinimap(ctx); });
}

} // namespace

void MapCallbackWiring::wireBrushController(
    Brushes::BrushController *brush_controller,
    AppLogic::MapTabManager *tab_manager) {
  if (!brush_controller) {
    return;
  }

  brush_controller->setSessionTilesMutatedCallback(
      [bc = brush_controller, tabs = tab_manager](
          uint64_t session_id,
          const std::vector<Domain::Position> &positions) {
        if (positions.empty() || !tabs || session_id == 0u) {
          return;
        }
        auto *session = tabs->findSessionById(session_id);
        if (!session) {
          return;
        }
        if (bc && bc->isInStroke()) {
          session->notifyTilesVisualRollback(positions);
          return;
        }
        session->notifyTilesMutated(positions);
      });

  brush_controller->setSessionTilesVisualRollbackCallback(
      [tabs = tab_manager](uint64_t session_id,
                           const std::vector<Domain::Position> &positions) {
        if (positions.empty() || !tabs || session_id == 0u) {
          return;
        }
        if (auto *session = tabs->findSessionById(session_id)) {
          session->notifyTilesVisualRollback(positions);
        }
      });

  brush_controller->setSessionStrokeCommittedCallback(
      [tabs = tab_manager](uint64_t session_id) {
        if (!tabs || session_id == 0u) {
          return;
        }
        if (auto *session = tabs->findSessionById(session_id)) {
          session->setModified(true);
        }
      });
}

void MapCallbackWiring::wire(const AppWiringContext &ctx) {
  wireTabAndSessionCallbacks(ctx);
  wireMapOperationCallbacks(ctx);
  wireInputCallbacks(ctx);
  wireMinimapCallbacks(ctx);
}

void MapCallbackWiring::createInstantUnnamedMap(const AppWiringContext &ctx) {
  auto *map_operations = ctx.ui ? ctx.ui->map_operations.get() : nullptr;
  if (!ctx.tab_manager || !map_operations ||
      (ctx.close_flow && ctx.close_flow->isTabMutationFrozen())) {
    return;
  }
  auto *session = ctx.tab_manager->getActiveSession();
  if (!session || !session->getMap()) {
    return;
  }
  auto *map = session->getMap();
  uint32_t num = ctx.tab_manager->nextUnnamedNumber();
  Domain::NewMapConfig config;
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
  map_operations->handleNewMapDirect(config);
}

} // namespace MapEditor
