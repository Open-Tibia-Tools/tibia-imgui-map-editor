#include "Application/MapCallbackWiring.h"

#include <cstdint>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "Application/ClientVersionManager.h"
#include "Application/EditorSession.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/SessionWiringService.h"
#include "Brushes/BrushController.h"
#include "Controllers/MapInputController.h"
#include "Core/Config.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include "Presentation/MainWindow.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/ViewSettings.h"
#include "UI/Dialogs/UnsavedChangesModal.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/MinimapWindow.h"

namespace MapEditor {

namespace {

void saveSessionUiState(const MapCallbackWiring::Context &ctx,
                        AppLogic::EditorSession &old_session) {
  auto &state = old_session.getViewState();
  if (ctx.map_panel) {
    state.camera_x = ctx.map_panel->getCameraPosition().x;
    state.camera_y = ctx.map_panel->getCameraPosition().y;
    state.zoom = ctx.map_panel->getZoom();
    state.current_floor = ctx.map_panel->getCurrentFloor();
  }
  if (ctx.view_settings) {
    state.lighting_enabled = ctx.view_settings->map_lighting_enabled;
    state.server_light_intensity =
        ctx.view_settings->map_server_light_intensity;
    state.server_light_color = ctx.view_settings->map_server_light_color;
    state.client_ambient_percent =
        ctx.view_settings->map_client_ambient_percent;
    state.show_ingame_box = ctx.view_settings->show_ingame_box;
  }
  if (ctx.minimap) {
    ctx.minimap->saveState(old_session.getMinimapState());
  }
  if (ctx.ingame_box) {
    ctx.ingame_box->saveState(old_session.getIngamePreviewState());
  }
  if (ctx.browse_tile) {
    ctx.browse_tile->saveState(old_session);
  }
}

void restoreSessionUiState(const MapCallbackWiring::Context &ctx,
                           AppLogic::EditorSession &session) {
  session.setViewSettings(ctx.view_settings);
  session.setSelectionSettings(
      ctx.selection_settings
          ? ctx.selection_settings
          : (ctx.input_controller
                 ? &ctx.input_controller->getSelectionSettings()
                 : nullptr));
  if (ctx.brush_system) {
    session.setBrushSystem(ctx.brush_system);
  }

  const auto &state = session.getViewState();
  if (ctx.map_panel) {
    if (session.getMap()) {
      ctx.map_panel->setMapBounds(session.getMap()->getWidth(),
                                  session.getMap()->getHeight());
    }
    ctx.map_panel->setZoom(state.zoom);
    ctx.map_panel->setCameraPosition(state.camera_x, state.camera_y);
    ctx.map_panel->setCurrentFloor(static_cast<int16_t>(state.current_floor));
  }
  if (ctx.view_settings) {
    ctx.view_settings->map_lighting_enabled = state.lighting_enabled;
    ctx.view_settings->map_server_light_intensity =
        state.server_light_intensity;
    ctx.view_settings->map_server_light_color = state.server_light_color;
    ctx.view_settings->map_client_ambient_percent =
        state.client_ambient_percent;
    ctx.view_settings->show_ingame_box = state.show_ingame_box;
  }
  if (ctx.minimap) {
    ctx.minimap->setMap(
        session.getMap(),
        ctx.version_manager ? ctx.version_manager->getClientData() : nullptr);
    ctx.minimap->restoreState(session.getMinimapState());
  }
  if (ctx.ingame_box) {
    ctx.ingame_box->restoreState(session.getIngamePreviewState());
  }
  if (ctx.browse_tile) {
    ctx.browse_tile->restoreState(session);
    ctx.browse_tile->reset();
  }
}

void clearSessionUiState(const MapCallbackWiring::Context &ctx) {
  if (ctx.minimap) {
    ctx.minimap->setMap(nullptr, nullptr);
  }
  if (ctx.browse_tile) {
    ctx.browse_tile->reset();
  }
}

void handleTabChanged(const MapCallbackWiring::Context &ctx, int old_index,
                      int new_index) {
  if (ctx.on_close_properties_dialogs) {
    ctx.on_close_properties_dialogs();
  }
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
    saveSessionUiState(ctx, *old_session);
  }

  auto *session = ctx.tab_manager->getSession(new_index);
  if (ctx.map_panel) {
    ctx.map_panel->setEditorSession(session);
  }
  if (session) {
    restoreSessionUiState(ctx, *session);
  } else {
    clearSessionUiState(ctx);
  }

  if (ctx.mode_coordinator) {
    ctx.mode_coordinator->onTabSwitched();
    SessionWiringService::handleTabSessionSwitch(
        old_session, session, ctx.brush_controller, *ctx.mode_coordinator,
        ctx.palette_window_manager, ctx.rendering_manager,
        ctx.version_manager ? ctx.version_manager->getClientData() : nullptr);
  }

  if (ctx.on_tab_session_switched) {
    ctx.on_tab_session_switched(session);
  }
}

void wireTabAndSessionCallbacks(const MapCallbackWiring::Context &ctx) {
  auto suppress_modified_invalidation = std::make_shared<bool>(false);

  if (ctx.brush_controller) {
    ctx.brush_controller->setTilesMutatedCallback(
        [tabs = ctx.tab_manager, rm = ctx.rendering_manager,
         suppress_modified_invalidation](
            const std::vector<Domain::Position> &positions) {
          if (positions.empty() || !tabs) {
            return;
          }
          auto *session = tabs->getActiveSession();
          if (!session) {
            return;
          }
          session->reconcileSearchResults(positions);
          session->updateUniquenessIndexForTiles(positions);
          if (rm) {
            rm->invalidateTiles(session->getID(), positions);
          }
          *suppress_modified_invalidation = true;
          session->setModified(true);
          *suppress_modified_invalidation = false;
        });
  }

  if (ctx.main_window) {
    const MapCallbackWiring::CloseTabContext close_ctx{
        .tab_manager = ctx.tab_manager,
        .map_operations = ctx.map_operations,
        .unsaved_modal = ctx.unsaved_modal,
        .request_close_tab = ctx.request_close_tab,
        .on_close_properties_dialogs = ctx.on_close_properties_dialogs,
    };
    ctx.main_window->setCloseTabCallback([close_ctx](int index) {
      MapCallbackWiring::requestCloseTabWithUnsavedCheck(close_ctx, index);
    });
  }

  if (!ctx.tab_manager) {
    return;
  }

  ctx.tab_manager->setTabChangedCallback(
      [ctx](int old_index, int new_index) {
        handleTabChanged(ctx, old_index, new_index);
      });

  ctx.tab_manager->setSessionTilesMutatedCallback(
      [tabs = ctx.tab_manager, rm = ctx.rendering_manager,
       suppress_modified_invalidation](
          std::span<const Domain::Position> positions) {
        if (positions.empty() || !tabs) {
          return;
        }
        auto *session = tabs->getActiveSession();
        if (!session) {
          return;
        }
        if (rm) {
          rm->invalidateTiles(session->getID(), positions);
        }
        *suppress_modified_invalidation = true;
        session->setModified(true);
        *suppress_modified_invalidation = false;
      });

  ctx.tab_manager->setSessionModifiedCallback(
      [tabs = ctx.tab_manager, vm = ctx.version_manager,
       rm = ctx.rendering_manager,
       suppress_modified_invalidation](bool /*modified*/) {
        if (auto *session = tabs->getActiveSession()) {
          if (vm && tabs->getTabCount() == 1 && session->getMap()) {
            vm->setWorkspaceMappingIntent(
                session->getMap()->getFormatProfile());
          }
          if (!*suppress_modified_invalidation && rm) {
            if (auto *state = rm->getRenderState(session->getID())) {
              state->invalidateAll();
            }
          }
        }
      });
}

void wireMapOperationCallbacks(const MapCallbackWiring::Context &ctx) {
  if (!ctx.map_operations) {
    return;
  }
  ctx.map_operations->setClientVersionManager(ctx.version_manager);
  ctx.map_operations->setMapLoadedCallback(
      [on_close_props = ctx.on_close_properties_dialogs,
       on_map_loaded = ctx.on_map_loaded](auto map, auto client_data,
                                          auto sprite_manager,
                                          const auto &center) {
        if (on_close_props) {
          on_close_props();
        }
        if (on_map_loaded) {
          on_map_loaded(std::move(map), std::move(client_data),
                        std::move(sprite_manager), center);
        }
      });
}

void wireInputCallbacks(const MapCallbackWiring::Context &ctx) {
  if (!ctx.input_controller) {
    return;
  }
  ctx.input_controller->setViewSettings(ctx.view_settings);
  if (ctx.version_manager) {
    ctx.input_controller->setSpriteManager(
        ctx.version_manager->getSpriteManager());
  }
  if (ctx.brush_system) {
    ctx.input_controller->setBrushSystem(ctx.brush_system);
  }
}

void wireMinimapCallbacks(const MapCallbackWiring::Context &ctx) {
  if (!ctx.minimap) {
    return;
  }
  ctx.minimap->setViewportSyncCallback(
      [map_panel = ctx.map_panel](int32_t x, int32_t y, int16_t z) {
        if (!map_panel) {
          return;
        }
        const float off = Rendering::FloorIterator::getFloorOffset(z, z) /
                          Config::Rendering::TILE_SIZE;
        map_panel->setCurrentFloor(z);
        map_panel->setCameraPosition(static_cast<float>(x) + 0.5f - off,
                                     static_cast<float>(y) + 0.5f - off);
      });
  ctx.minimap->setExportMinimapCallback(
      [on_open_export = ctx.on_open_export_minimap]() {
        if (on_open_export) {
          on_open_export();
        }
      });
}

} // namespace

void MapCallbackWiring::wire(const Context &ctx) {
  wireTabAndSessionCallbacks(ctx);
  wireMapOperationCallbacks(ctx);
  wireInputCallbacks(ctx);
  wireMinimapCallbacks(ctx);
}

void MapCallbackWiring::createInstantUnnamedMap(const NewMapContext &ctx) {
  if (!ctx.tab_manager || !ctx.map_operations) {
    return;
  }
  auto *session = ctx.tab_manager->getActiveSession();
  if (!session || !session->getMap()) {
    return;
  }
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

void MapCallbackWiring::requestCloseTabWithUnsavedCheck(
    const CloseTabContext &ctx, int index) {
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
      if (ctx.on_close_properties_dialogs) {
        ctx.on_close_properties_dialogs();
      }
      if (ctx.request_close_tab) {
        ctx.request_close_tab(live_index);
      }
    }
  };

  if (session->isModified() && ctx.unsaved_modal && ctx.map_operations) {
    ctx.unsaved_modal->setSaveCallback(
        [ops = ctx.map_operations, target_sid, perform_close]() {
          ops->saveSessionAsync(target_sid, [perform_close](bool saved) {
            if (saved) {
              perform_close();
            }
          });
        });
    ctx.unsaved_modal->setDiscardCallback(perform_close);
    ctx.unsaved_modal->show(session->getDisplayName());
  } else {
    perform_close();
  }
}

} // namespace MapEditor
