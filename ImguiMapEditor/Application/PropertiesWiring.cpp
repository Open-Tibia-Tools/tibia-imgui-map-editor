#include "Application/PropertiesWiring.h"

#include "Application/ClientVersionManager.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Controllers/SearchController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/ICanvasModeService.h"
#include "Domain/Search/SearchTypes.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Passes/TeleportPreviewRenderer.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include <spdlog/spdlog.h>
#include <string>

namespace MapEditor {

namespace {

using namespace Services::Properties;

[[nodiscard]] Services::ClientDataService *
resolveClientData(const PropertiesWiring::Context &ctx,
                  const AppLogic::EditorSession *session) noexcept {
  if (ctx.version_manager && ctx.version_manager->getClientData()) {
    return ctx.version_manager->getClientData();
  }
  return session ? session->getClientData() : nullptr;
}

[[nodiscard]] const Brushes::BrushRegistry *
resolveBrushRegistry(const PropertiesWiring::Context &ctx) noexcept {
  if (ctx.brush_system) {
    return &ctx.brush_system->getRegistry();
  }
  return ctx.brush_controller ? ctx.brush_controller->getBrushRegistry()
                              : nullptr;
}

[[nodiscard]] Brushes::BrushRegistry *
resolveMutableBrushRegistry(const PropertiesWiring::Context &ctx) noexcept {
  return ctx.brush_system ? &ctx.brush_system->getRegistry() : nullptr;
}

} // namespace

void PropertiesWiring::selectRawBrush(const Context &ctx, uint16_t server_id) {
  Brushes::BrushRegistry *reg = resolveMutableBrushRegistry(ctx);
  if (!reg || !ctx.mode_coordinator || server_id == 0u) {
    return;
  }
  if (auto *raw = reg->getOrCreateRAWBrush(server_id)) {
    ctx.mode_coordinator->activateBrush(raw,
                                        Core::BrushActivationReason::UserPick);
    if (ctx.palette_window_manager) {
      ctx.palette_window_manager->jumpToBrush("", "", raw);
    }
    const auto *active =
        ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    const auto *cd = resolveClientData(ctx, active);
    const auto meta = UI::resolveBrushDisplayMeta(raw, reg, cd);
    const std::string label =
        meta.displayName.empty() ? raw->getName() : meta.displayName;
    spdlog::info("Selected brush: {}", label);
  }
}

bool PropertiesWiring::openEntityProperties(const Context &ctx,
                                            const PropertyTarget &target) {
  if (!ctx.dialogs || !ctx.tab_manager || !target.isValid()) {
    return false;
  }
  auto *session = ctx.tab_manager->getActiveSession();
  if (!session || !session->getMap()) {
    return false;
  }
  return ctx.dialogs->entity_properties_controller.openForTarget(
      target,
      Presentation::EntityPropertiesController::OpenContext{
          .window = &ctx.dialogs->entity_properties,
          .confirm_dialog = &ctx.dialogs->properties_confirm,
          .find_item_dialog = &ctx.dialogs->find_item,
          .map = session->getMap(),
          .client_data = resolveClientData(ctx, session),
          .brushes = resolveBrushRegistry(ctx),
          .uniqueness_index = &session->getUniquenessIndex(),
          .session_id = session->getID(),
          .map_mutation_epoch = session->getMapMutationEpoch(),
          .show_notifications = true,
      });
}

void PropertiesWiring::cancelAll(DialogContainer *dialogs) noexcept {
  if (!dialogs) {
    return;
  }
  dialogs->entity_properties_controller.cancel(
      &dialogs->entity_properties, &dialogs->properties_confirm,
      &dialogs->find_item);
  dialogs->browse_tile_controller.cancel(&dialogs->browse_tile_confirm);
  dialogs->browse_field_controller.cancel(&dialogs->browse_field);
  dialogs->map_properties_controller.cancel(&dialogs->map_properties);
  dialogs->bulk_spawn_controller.cancel(&dialogs->bulk_spawn_value);
}

void PropertiesWiring::cancelForSession(DialogContainer *dialogs,
                                        uint64_t session_id) noexcept {
  if (!dialogs) {
    return;
  }
  dialogs->entity_properties_controller.cancelIfSession(
      session_id, &dialogs->entity_properties, &dialogs->properties_confirm,
      &dialogs->find_item);
  dialogs->browse_tile_controller.cancelIfSession(
      session_id, &dialogs->browse_tile_confirm);
  dialogs->browse_field_controller.cancelIfSession(session_id,
                                                   &dialogs->browse_field);
  dialogs->map_properties_controller.cancelIfSession(session_id,
                                                     &dialogs->map_properties);
  dialogs->bulk_spawn_controller.cancelIfSession(session_id,
                                                 &dialogs->bulk_spawn_value);
  dialogs->search_clear_controller.cancelIfSession(
      session_id, &dialogs->search_clear_confirm);
  dialogs->map_parity_validator_controller.detachSession(session_id);
}

void PropertiesWiring::wire(const Context &ctx) {
  if (ctx.input_controller) {
    ctx.input_controller->setAppSettings(ctx.app_settings);
    ctx.input_controller->setOpenPropertyTargetCallback(
        [ctx](const PropertyTarget &target) {
          (void)openEntityProperties(ctx, target);
        });
    ctx.input_controller->setTeleportPickHooks(
        Controllers::MapInputController::TeleportPickHooks{
            .is_picking =
                [dialogs = ctx.dialogs]() {
                  return dialogs && dialogs->entity_properties_controller
                                        .isPickingTeleportDestination();
                },
            .on_pick =
                [dialogs = ctx.dialogs](const Domain::Position &pos) {
                  return dialogs && dialogs->entity_properties_controller
                                        .handleTeleportPickClick(pos);
                },
            .on_cancel =
                [dialogs = ctx.dialogs]() {
                  if (dialogs) {
                    dialogs->entity_properties_controller
                        .cancelTeleportPicking();
                  }
                },
        });
  }

  if (ctx.hotkey) {
    ctx.hotkey->setFocusBrowseTileCallback([bt = ctx.browse_tile]() {
      if (bt) bt->requestFocus();
    });
    ctx.hotkey->setTeleportPickCancelHooks(
        AppLogic::HotkeyController::TeleportPickCancelHooks{
            .is_picking =
                [dialogs = ctx.dialogs]() {
                  return dialogs && dialogs->entity_properties_controller
                                        .isPickingTeleportDestination();
                },
            .cancel =
                [dialogs = ctx.dialogs]() {
                  if (dialogs) {
                    dialogs->entity_properties_controller
                        .cancelTeleportPicking();
                  }
                },
        });
  }

  if (ctx.workspace_controller) {
    ctx.workspace_controller->setClosePropertiesDialogsCallback(
        [dialogs = ctx.dialogs]() { cancelAll(dialogs); });
  }
}

Core::TeleportPreviewProvider PropertiesWiring::buildTeleportPreviewProvider(
    const Context &ctx, AppLogic::EditorSession *active) {
  Core::TeleportPreviewProvider provider{};
  if (!active || !active->getMap() || !ctx.rendering_manager) {
    return provider;
  }

  const Domain::ChunkedMap *map = active->getMap();
  const uint64_t session_id = active->getID();
  const Services::ClientDataService *client_data =
      resolveClientData(ctx, active);
  const Services::ViewSettings *view_settings = ctx.view_settings;
  const Rendering::AnimationTicks ticks =
      ctx.anim_ticks ? *ctx.anim_ticks : Rendering::AnimationTicks{};
  Rendering::RenderingManager *rm = ctx.rendering_manager;
  UI::MinimapWindow *minimap = ctx.minimap;

  provider.acquire_game_preview =
      [rm, map, session_id, view_settings, ticks](
          const Domain::Position &dest, int w,
          int h) -> Core::TeleportPreviewTexture {
    if (!rm || !map) return {};
    auto *tp = rm->getOrCreateTeleportPreview();
    auto *frame_ctx = rm->getFrameContext();
    if (!tp || !frame_ctx) return {};
    const Services::ViewSettings fallback_vs{};
    return tp->renderGamePreview(*frame_ctx, session_id, *map, dest,
                                 view_settings ? *view_settings : fallback_vs,
                                 ticks, w, h);
  };

  if (minimap) {
    provider.acquire_minimap_preview =
        [rm, minimap, map, client_data, session_id, view_settings](
            const Domain::Position &dest, int zoom_step, int w,
            int h) -> Core::TeleportPreviewTexture {
      if (!rm || !minimap || !map) return {};
      auto *tp = rm->getOrCreateTeleportPreview();
      auto *frame_ctx = rm->getFrameContext();
      if (!tp || !frame_ctx) return {};
      const bool show_all =
          view_settings ? view_settings->show_all_floors : true;
      const auto vis_mode = view_settings
                                ? view_settings->floor_visibility_mode
                                : Core::FloorVisibilityMode::ClientVisible;
      return tp->renderMinimapPreview(*frame_ctx, session_id, *map, client_data,
                                      minimap->getRenderer(), dest, zoom_step,
                                      show_all, vis_mode, w, h);
    };
  }

  return provider;
}

Presentation::EntityPropertiesController::ProcessContext
PropertiesWiring::buildEntityProcessContext(const Context &ctx,
                                            AppLogic::EditorSession *active) {
  return Presentation::EntityPropertiesController::ProcessContext{
      .window = ctx.dialogs ? &ctx.dialogs->entity_properties : nullptr,
      .confirm_dialog = ctx.dialogs ? &ctx.dialogs->properties_confirm : nullptr,
      .find_item_dialog = ctx.dialogs ? &ctx.dialogs->find_item : nullptr,
      .document = active,
      .history = active,
      .client_data = resolveClientData(ctx, active),
      .sprite_manager = ctx.version_manager
                            ? ctx.version_manager->getSpriteManager()
                            : nullptr,
      .brushes = resolveBrushRegistry(ctx),
      .brush_controller = ctx.brush_controller,
      .technical_items = ctx.technical_items,
      .app_settings = ctx.app_settings,
      .uniqueness_index = active ? &active->getUniquenessIndex() : nullptr,
      .active_session_id = active ? active->getID() : 0u,
      .on_jump_to_pos =
          [mp = ctx.map_panel](const Domain::Position &pos) {
            if (mp) mp->centerOnTile(pos);
          },
      .on_context_action =
          [ctx, active](const UI::MapContextAction &action) -> bool {
            if (!active) return false;
            return Presentation::MapContextActionDispatcher::dispatch(
                action, buildContextMenuDispatchContext(ctx, *active));
          },
      .teleport_preview_provider = buildTeleportPreviewProvider(ctx, active),
      .show_notifications = true,
  };
}

Presentation::MapContextActionDispatcher::Context
PropertiesWiring::buildContextMenuDispatchContext(
    const Context &ctx, AppLogic::EditorSession &active) {
  return Presentation::MapContextActionDispatcher::Context{
      .document = &active,
      .history = &active,
      .paste = &active,
      .session_id = active.getID(),
      .clipboard = ctx.clipboard,
      .client_data = resolveClientData(ctx, &active),
      .view_settings = ctx.view_settings,
      .uniqueness_index = &active.getUniquenessIndex(),
      .brush_controller = ctx.brush_controller,
      .brush_registry = resolveMutableBrushRegistry(ctx),
      .mode_coordinator = ctx.mode_coordinator,
      .map_panel = ctx.map_panel,
      .browse_tile = ctx.browse_tile,
      .palette_window_manager = ctx.palette_window_manager,
      .entity_properties_controller =
          ctx.dialogs ? &ctx.dialogs->entity_properties_controller : nullptr,
      .entity_properties_window =
          ctx.dialogs ? &ctx.dialogs->entity_properties : nullptr,
      .properties_confirm =
          ctx.dialogs ? &ctx.dialogs->properties_confirm : nullptr,
      .find_item_dialog = ctx.dialogs ? &ctx.dialogs->find_item : nullptr,
      .browse_field_controller =
          ctx.dialogs ? &ctx.dialogs->browse_field_controller : nullptr,
      .browse_field_dialog = ctx.dialogs ? &ctx.dialogs->browse_field : nullptr,
      .bulk_spawn_controller =
          ctx.dialogs ? &ctx.dialogs->bulk_spawn_controller : nullptr,
      .bulk_spawn_dialog =
          ctx.dialogs ? &ctx.dialogs->bulk_spawn_value : nullptr,
      .on_search_item =
          [sc = ctx.search_controller, sid = active.getID()](uint32_t sid_val) {
            if (sc && sid_val > 0u) {
              sc->startItemSearch(sid, sid_val,
                                  Domain::Search::SearchScope::Map);
            }
          },
      .on_search_creature =
          [sc = ctx.search_controller,
           sid = active.getID()](const std::string &name) {
            if (sc && !name.empty()) {
              sc->startCreatureSearch(sid, name,
                                      Domain::Search::SearchScope::Map);
            }
          },
      .on_replace_selected_tiles = ctx.on_replace_selected_tiles,
      .show_notifications = true,
  };
}

void PropertiesWiring::processBrowseTileFrame(const Context &ctx,
                                              AppLogic::EditorSession *active) {
  if (!ctx.dialogs || !ctx.browse_tile) {
    return;
  }
  ctx.dialogs->browse_tile_controller.processFrame(
      Presentation::BrowseTileController::ProcessContext{
          .window = ctx.browse_tile,
          .confirm_dialog = &ctx.dialogs->browse_tile_confirm,
          .document = active,
          .history = active,
          .client_data = resolveClientData(ctx, active),
          .sprite_manager = ctx.version_manager
                                ? ctx.version_manager->getSpriteManager()
                                : nullptr,
          .technical_items = ctx.technical_items,
          .brushes = resolveBrushRegistry(ctx),
          .mutable_brushes = resolveMutableBrushRegistry(ctx),
          .brush_controller = ctx.brush_controller,
          .app_settings = ctx.app_settings,
          .view_settings = ctx.view_settings,
          .selection_settings =
              active ? active->getSelectionSettings() : ctx.selection_settings,
          .uniqueness_index = active ? &active->getUniquenessIndex() : nullptr,
          .active_session_id = active ? active->getID() : 0u,
          .p_visible =
              ctx.view_settings ? &ctx.view_settings->show_browse_tile : nullptr,
          .on_open_properties =
              [ctx](const PropertyTarget &target) {
                (void)openEntityProperties(ctx, target);
              },
          .on_jump_to_pos =
              [mp = ctx.map_panel](const Domain::Position &pos) {
                if (mp) mp->centerOnTile(pos);
              },
          .on_pick_teleport_on_map =
              [ctx](const PropertyTarget &target) {
                if (openEntityProperties(ctx, target) && ctx.dialogs) {
                  ctx.dialogs->entity_properties_controller
                      .startTeleportPicking();
                }
              },
          .on_open_container_add =
              [ctx](const Domain::Position &pos,
                    uint64_t container_instance_id) {
                if (!ctx.dialogs || !ctx.tab_manager) return;
                auto *session = ctx.tab_manager->getActiveSession();
                if (!session || !session->getMap()) return;
                ctx.dialogs->entity_properties_controller
                    .requestDirectContainerItemPick(
                        {.session_id = session->getID(),
                         .pos = pos,
                         .container_instance_id = container_instance_id},
                        &ctx.dialogs->find_item, ctx.app_settings);
              },
          .on_select_raw = [ctx](uint16_t sid) { selectRawBrush(ctx, sid); },
          .on_context_action =
              [ctx, active](const UI::MapContextAction &action) -> bool {
                if (!active) return false;
                return Presentation::MapContextActionDispatcher::dispatch(
                    action, buildContextMenuDispatchContext(ctx, *active));
              },
          .show_notifications = true,
      });
}

void PropertiesWiring::processDialogsFrame(const Context &ctx,
                                           AppLogic::EditorSession *active) {
  if (!ctx.dialogs) {
    return;
  }

  ctx.dialogs->map_properties_controller.processFrame(
      Presentation::MapPropertiesController::ProcessContext{
          .dialog = &ctx.dialogs->map_properties,
          .document = active,
          .history = active,
          .active_session_id = active ? active->getID() : 0u,
          .show_notifications = true,
      });

  ctx.dialogs->entity_properties_controller.processFrame(
      buildEntityProcessContext(ctx, active));

  ctx.dialogs->browse_field_controller.processFrame(
      Presentation::BrowseFieldController::ProcessContext{
          .dialog = &ctx.dialogs->browse_field,
          .document = active,
          .history = active,
          .client_data = resolveClientData(ctx, active),
          .sprite_manager = ctx.version_manager
                                ? ctx.version_manager->getSpriteManager()
                                : nullptr,
          .brushes = resolveBrushRegistry(ctx),
          .mutable_brushes = resolveMutableBrushRegistry(ctx),
          .brush_controller = ctx.brush_controller,
          .technical_items = ctx.technical_items,
          .active_session_id = active ? active->getID() : 0u,
          .on_open_properties =
              [ctx](const PropertyTarget &target) {
                (void)openEntityProperties(ctx, target);
              },
          .on_select_raw = [ctx](uint16_t sid) { selectRawBrush(ctx, sid); },
          .on_context_action =
              [ctx, active](const UI::MapContextAction &action) -> bool {
                if (!active) return false;
                return Presentation::MapContextActionDispatcher::dispatch(
                    action, buildContextMenuDispatchContext(ctx, *active));
              },
          .show_notifications = true,
      });
}

} // namespace MapEditor
