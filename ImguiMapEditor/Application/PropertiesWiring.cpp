#include "Application/PropertiesWiring.h"

#include "Application/ClientVersionManager.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Application/ReplaceMediator.h"
#include "Application/UIComponentContainer.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Controllers/SearchController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/ICanvasModeService.h"
#include "Domain/Search/SearchTypes.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Passes/TeleportPreviewRenderer.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/SettingsRegistry.h"
#include "Services/ViewSettings.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include <functional>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>

namespace MapEditor {

namespace {

using namespace Services::Properties;

[[nodiscard]] Services::ClientDataService *
resolveClientData(const AppWiringContext &ctx,
                  const AppLogic::EditorSession *session) noexcept {
  if (ctx.version_manager && ctx.version_manager->getClientData()) {
    return ctx.version_manager->getClientData();
  }
  return session ? session->getClientData() : nullptr;
}

[[nodiscard]] const Brushes::BrushRegistry *
resolveBrushRegistry(const AppWiringContext &ctx) noexcept {
  return ctx.brush_system ? &ctx.brush_system->getRegistry() : nullptr;
}

[[nodiscard]] Brushes::BrushRegistry *
resolveMutableBrushRegistry(const AppWiringContext &ctx) noexcept {
  return ctx.brush_system ? &ctx.brush_system->getRegistry() : nullptr;
}

[[nodiscard]] Brushes::BrushController *
resolveBrushController(const AppWiringContext &ctx) noexcept {
  return ctx.brush_system ? &ctx.brush_system->getController() : nullptr;
}

} // namespace

void PropertiesWiring::selectRawBrush(const AppWiringContext &ctx,
                                      uint16_t server_id) {
  Brushes::BrushRegistry *reg = resolveMutableBrushRegistry(ctx);
  if (!reg || !ctx.mode_coordinator || server_id == 0u) {
    return;
  }
  if (auto *raw = reg->getOrCreateRAWBrush(server_id)) {
    ctx.mode_coordinator->activateBrush(raw,
                                        Core::BrushActivationReason::UserPick);
    if (ctx.ui && ctx.ui->palette_window_manager) {
      ctx.ui->palette_window_manager->jumpToBrush("", "", raw);
    }
    const auto *active =
        ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    const auto *cd = resolveClientData(ctx, active);
    const auto meta = UI::resolveBrushDisplayMeta(raw, reg, cd);
    const std::string label =
        meta.displayName.empty() ? raw->getName() : meta.displayName;
    if (ctx.feedback_service) {
      ctx.feedback_service->postStatus({
          .severity = Core::UserFeedback::Severity::Info,
          .summary = "Selected brush: " + label,
          .source = "Properties",
      });
    } else {
      spdlog::info("Selected brush: {}", label);
    }
  }
}

bool PropertiesWiring::openEntityProperties(const AppWiringContext &ctx,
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
          .find_item_dialog = &ctx.dialogs->find_item,
          .map = session->getMap(),
          .client_data = resolveClientData(ctx, session),
          .brushes = resolveBrushRegistry(ctx),
          .uniqueness_index = &session->getUniquenessIndex(),
          .session_id = session->getID(),
          .map_mutation_epoch = session->getMapMutationEpoch(),
          .show_notifications = true,
          .document = session,
          .history = session,
          .feedback = ctx.feedback_service,
      });
}

void PropertiesWiring::cancelAll(DialogContainer *dialogs) {
  if (!dialogs) {
    return;
  }
  dialogs->entity_properties_controller.cancel(&dialogs->entity_properties,
                                               &dialogs->find_item);
  dialogs->browse_tile_controller.cancel();
  dialogs->browse_field_controller.cancel(&dialogs->browse_field);
  dialogs->map_properties_controller.cancel(&dialogs->map_properties);
  dialogs->bulk_spawn_controller.cancel(&dialogs->bulk_spawn_value);
  dialogs->set_outfit.close();
  dialogs->spawn_validator_dialog.resetSessionState();
}

void PropertiesWiring::cancelForTabSwitch(DialogContainer *dialogs) {
  if (!dialogs) {
    return;
  }
  dialogs->entity_properties_controller.cancel(&dialogs->entity_properties,
                                               &dialogs->find_item);
  dialogs->browse_tile_controller.cancel();
  dialogs->browse_field_controller.cancel(&dialogs->browse_field);
  dialogs->map_properties_controller.cancel(&dialogs->map_properties);
  dialogs->bulk_spawn_controller.cancel(&dialogs->bulk_spawn_value);
}

void PropertiesWiring::cancelForSession(DialogContainer *dialogs,
                                        uint64_t session_id) {
  if (!dialogs) {
    return;
  }
  dialogs->entity_properties_controller.cancelIfSession(
      session_id, &dialogs->entity_properties, &dialogs->find_item);
  dialogs->browse_tile_controller.cancelIfSession(session_id);
  dialogs->browse_field_controller.cancelIfSession(session_id,
                                                   &dialogs->browse_field);
  dialogs->map_properties_controller.cancelIfSession(session_id,
                                                     &dialogs->map_properties);
  dialogs->bulk_spawn_controller.cancelIfSession(session_id,
                                                 &dialogs->bulk_spawn_value);
  dialogs->search_clear_controller.cancelIfSession(session_id);
  dialogs->map_parity_validator_controller.detachSession(session_id);
  dialogs->spawn_validator_dialog.detachSession(session_id);
}

void PropertiesWiring::wire(const AppWiringContext &ctx) {
  auto *ui = ctx.ui;
  if (ui && ui->input_controller) {
    ui->input_controller->setAppSettings(
        ctx.settings_registry ? &ctx.settings_registry->getAppSettings()
                              : nullptr);
    ui->input_controller->setOpenPropertyTargetCallback(
        [ctx](const PropertyTarget &target) {
          (void)openEntityProperties(ctx, target);
        });
    ui->input_controller->setTeleportPickHooks(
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

  if (ui && ui->hotkey_controller) {
    ui->hotkey_controller->setFocusBrowseTileCallback(
        [bt = ui->browse_tile_window.get()]() {
          if (bt) bt->requestFocus();
        });
    ui->hotkey_controller->setTeleportPickCancelHooks(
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

  if (ctx.dialogs) {
    ctx.dialogs->entity_properties_controller.setFeedbackSink(
        ctx.feedback_service);
    ctx.dialogs->browse_tile_controller.setFeedbackSink(ctx.feedback_service);
  }

  if (ui && ui->workspace_controller) {
    ui->workspace_controller->setClosePropertiesDialogsCallback(
        [dialogs = ctx.dialogs]() { cancelAll(dialogs); });
  }
}

Core::TeleportPreviewProvider PropertiesWiring::buildTeleportPreviewProvider(
    const AppWiringContext &ctx, AppLogic::EditorSession *active,
    const Rendering::AnimationTicks *anim_ticks) {
  Core::TeleportPreviewProvider provider{};
  if (!ctx.dialogs || !ctx.dialogs->entity_properties_controller.isOpen() ||
      !active || !active->getMap() || !ctx.rendering_manager) {
    return provider;
  }

  provider.acquire_game_preview =
      [&ctx, active, anim_ticks](const Domain::Position &dest, int w,
                                 int h) -> Core::TeleportPreviewTexture {
    auto *rm = ctx.rendering_manager;
    const Domain::ChunkedMap *map = active ? active->getMap() : nullptr;
    if (!rm || !map) return {};
    auto *tp = rm->getOrCreateTeleportPreview();
    auto *frame_ctx = rm->getFrameContext();
    if (!tp || !frame_ctx) return {};
    const Services::ViewSettings fallback_vs{};
    const auto *view_settings =
        ctx.settings_registry ? &ctx.settings_registry->getViewSettings()
                              : nullptr;
    const Rendering::AnimationTicks ticks =
        anim_ticks ? *anim_ticks : Rendering::AnimationTicks{};
    return tp->renderGamePreview(
        *frame_ctx, active->getID(), *map, dest,
        view_settings ? *view_settings : fallback_vs, ticks, w, h);
  };

  if (auto *minimap = ctx.ui ? ctx.ui->minimap_window.get() : nullptr) {
    provider.acquire_minimap_preview =
        [&ctx, active, minimap](const Domain::Position &dest, int zoom_step,
                                int w, int h) -> Core::TeleportPreviewTexture {
      auto *rm = ctx.rendering_manager;
      const Domain::ChunkedMap *map = active ? active->getMap() : nullptr;
      if (!rm || !minimap || !map) return {};
      auto *tp = rm->getOrCreateTeleportPreview();
      auto *frame_ctx = rm->getFrameContext();
      if (!tp || !frame_ctx) return {};
      const Services::ViewSettings *view_settings =
          ctx.settings_registry ? &ctx.settings_registry->getViewSettings()
                                : nullptr;
      const bool show_all =
          view_settings ? view_settings->show_all_floors : true;
      const auto vis_mode = view_settings
                                ? view_settings->floor_visibility_mode
                                : Core::FloorVisibilityMode::ClientVisible;
      return tp->renderMinimapPreview(*frame_ctx, active->getID(), *map,
                                      resolveClientData(ctx, active),
                                      minimap->getRenderer(), dest, zoom_step,
                                      show_all, vis_mode, w, h);
    };
  }

  return provider;
}

Presentation::EntityPropertiesController::ProcessContext
PropertiesWiring::buildEntityProcessContext(
    const AppWiringContext &ctx, AppLogic::EditorSession *active,
    const Rendering::AnimationTicks *anim_ticks) {
  auto *sr = ctx.settings_registry;
  auto *map_panel = ctx.ui ? ctx.ui->map_panel.get() : nullptr;
  return Presentation::EntityPropertiesController::ProcessContext{
      .window = ctx.dialogs ? &ctx.dialogs->entity_properties : nullptr,
      .find_item_dialog = ctx.dialogs ? &ctx.dialogs->find_item : nullptr,
      .document = active,
      .history = active,
      .client_data = resolveClientData(ctx, active),
      .sprite_manager = ctx.version_manager
                            ? ctx.version_manager->getSpriteManager()
                            : nullptr,
      .brushes = resolveBrushRegistry(ctx),
      .brush_controller = resolveBrushController(ctx),
      .technical_items = sr ? &sr->getTechnicalItems() : nullptr,
      .app_settings = sr ? &sr->getAppSettings() : nullptr,
      .uniqueness_index = active ? &active->getUniquenessIndex() : nullptr,
      .active_session_id = active ? active->getID() : 0u,
      .on_jump_to_pos =
          [map_panel](const Domain::Position &pos) {
            if (map_panel) map_panel->centerOnTile(pos);
          },
      .on_context_action =
          [&ctx, active](const UI::MapContextAction &action) -> bool {
            if (!active) return false;
            return Presentation::MapContextActionDispatcher::dispatch(
                action, buildContextMenuDispatchContext(ctx, *active));
          },
      .teleport_preview_provider =
          buildTeleportPreviewProvider(ctx, active, anim_ticks),
      .show_notifications = true,
      .feedback = ctx.feedback_service,
  };
}

Presentation::MapContextActionDispatcher::Context
PropertiesWiring::buildContextMenuDispatchContext(
    const AppWiringContext &ctx, AppLogic::EditorSession &active) {
  auto *ui = ctx.ui;
  auto *sr = ctx.settings_registry;
  auto *sc = ui ? ui->search_controller.get() : nullptr;
  return Presentation::MapContextActionDispatcher::Context{
      .document = &active,
      .history = &active,
      .paste = &active,
      .session_id = active.getID(),
      .clipboard = ctx.tab_manager ? &ctx.tab_manager->getClipboard() : nullptr,
      .client_data = resolveClientData(ctx, &active),
      .view_settings = sr ? &sr->getViewSettings() : nullptr,
      .uniqueness_index = &active.getUniquenessIndex(),
      .brush_controller = resolveBrushController(ctx),
      .brush_registry = resolveMutableBrushRegistry(ctx),
      .mode_coordinator = ctx.mode_coordinator,
      .map_panel = ui ? ui->map_panel.get() : nullptr,
      .browse_tile = ui ? ui->browse_tile_window.get() : nullptr,
      .palette_window_manager =
          ui ? ui->palette_window_manager.get() : nullptr,
      .entity_properties_controller =
          ctx.dialogs ? &ctx.dialogs->entity_properties_controller : nullptr,
      .entity_properties_window =
          ctx.dialogs ? &ctx.dialogs->entity_properties : nullptr,
      .find_item_dialog = ctx.dialogs ? &ctx.dialogs->find_item : nullptr,
      .browse_field_controller =
          ctx.dialogs ? &ctx.dialogs->browse_field_controller : nullptr,
      .browse_field_dialog = ctx.dialogs ? &ctx.dialogs->browse_field : nullptr,
      .bulk_spawn_controller =
          ctx.dialogs ? &ctx.dialogs->bulk_spawn_controller : nullptr,
      .bulk_spawn_dialog =
          ctx.dialogs ? &ctx.dialogs->bulk_spawn_value : nullptr,
      .on_search_item =
          [sc, sid = active.getID()](uint32_t sid_val) {
            if (sc && sid_val > 0u) {
              sc->startItemSearch(sid, sid_val,
                                  Domain::Search::SearchScope::Map);
            }
          },
      .on_search_creature =
          [sc, sid = active.getID()](const std::string &name) {
            if (sc && !name.empty()) {
              sc->startCreatureSearch(sid, name,
                                      Domain::Search::SearchScope::Map);
            }
          },
      .on_replace_selected_tiles =
          ctx.replace_mediator
              ? std::function<void()>([rm = ctx.replace_mediator]() {
                  rm->openForActiveSelectedItems();
                })
              : std::function<void()>{},
      .show_notifications = true,
      .feedback = ctx.feedback_service,
  };
}

void PropertiesWiring::flushBrowseTileEdit(const AppWiringContext &ctx,
                                           AppLogic::EditorSession *session) {
  auto *browse_tile = ctx.ui ? ctx.ui->browse_tile_window.get() : nullptr;
  if (!ctx.dialogs || !browse_tile || !session || !session->getMap() ||
      !browse_tile->hasUncommittedEdit()) {
    return;
  }
  auto *sr = ctx.settings_registry;
  (void)ctx.dialogs->browse_tile_controller.flushPendingEdit(
      Presentation::BrowseTileController::ProcessContext{
          .window = browse_tile,
          .document = session,
          .history = session,
          .client_data = resolveClientData(ctx, session),
          .sprite_manager = ctx.version_manager
                                ? ctx.version_manager->getSpriteManager()
                                : nullptr,
          .technical_items = sr ? &sr->getTechnicalItems() : nullptr,
          .brushes = resolveBrushRegistry(ctx),
          .mutable_brushes = resolveMutableBrushRegistry(ctx),
          .brush_controller = resolveBrushController(ctx),
          .app_settings = sr ? &sr->getAppSettings() : nullptr,
          .view_settings = sr ? &sr->getViewSettings() : nullptr,
          .selection_settings =
              session->getSelectionSettings()
                  ? session->getSelectionSettings()
                  : (sr ? &sr->getSelectionSettings() : nullptr),
          .uniqueness_index = &session->getUniquenessIndex(),
          .active_session_id = session->getID(),
          .show_notifications = true,
          .feedback = ctx.feedback_service,
      });
}

void PropertiesWiring::processBrowseTileFrame(const AppWiringContext &ctx,
                                              AppLogic::EditorSession *active,
                                              bool op_running,
                                              bool registries_busy) {
  auto *browse_tile = ctx.ui ? ctx.ui->browse_tile_window.get() : nullptr;
  if (!ctx.dialogs || !browse_tile) {
    return;
  }
  auto *sr = ctx.settings_registry;
  auto *app_settings = sr ? &sr->getAppSettings() : nullptr;
  auto *view_settings = sr ? &sr->getViewSettings() : nullptr;
  auto *p_visible = view_settings ? &view_settings->show_browse_tile : nullptr;
  if (op_running || registries_busy) {
    const Domain::ChunkedMap *map =
        (!registries_busy && active) ? active->getMap() : nullptr;
    const Services::Selection::SelectionService *selection =
        (!registries_busy && active) ? &active->getSelectionService() : nullptr;
    const UI::BrowseTileWindow::RenderContext render_ctx{
        .session_id = active ? active->getID() : 0u,
        .map = map,
        .selection = selection,
        .client_data =
            registries_busy ? nullptr : resolveClientData(ctx, active),
        .sprite_manager = (!registries_busy && ctx.version_manager)
                              ? ctx.version_manager->getSpriteManager()
                              : nullptr,
        .technical_items = sr ? &sr->getTechnicalItems() : nullptr,
        .brushes = registries_busy ? nullptr : resolveBrushRegistry(ctx),
        .brush_controller =
            registries_busy ? nullptr : resolveBrushController(ctx),
        .app_settings = app_settings,
        .view_settings = view_settings,
        .selection_settings =
            active ? active->getSelectionSettings()
                   : (sr ? &sr->getSelectionSettings() : nullptr),
        .map_mutation_epoch = active ? active->getMapMutationEpoch() : 0u,
        .has_session = (map != nullptr),
        .can_open_properties = false,
        .can_pick_teleport = false,
        .can_add_container_item = false,
        .on_action = {},
    };
    (void)browse_tile->render(render_ctx, p_visible);
    return;
  }
  auto *map_panel = ctx.ui->map_panel.get();
  ctx.dialogs->browse_tile_controller.processFrame(
      Presentation::BrowseTileController::ProcessContext{
          .window = browse_tile,
          .document = active,
          .history = active,
          .client_data = resolveClientData(ctx, active),
          .sprite_manager = ctx.version_manager
                                ? ctx.version_manager->getSpriteManager()
                                : nullptr,
          .technical_items = sr ? &sr->getTechnicalItems() : nullptr,
          .brushes = resolveBrushRegistry(ctx),
          .mutable_brushes = resolveMutableBrushRegistry(ctx),
          .brush_controller = resolveBrushController(ctx),
          .app_settings = app_settings,
          .view_settings = view_settings,
          .selection_settings =
              active ? active->getSelectionSettings()
                     : (sr ? &sr->getSelectionSettings() : nullptr),
          .uniqueness_index = active ? &active->getUniquenessIndex() : nullptr,
          .active_session_id = active ? active->getID() : 0u,
          .p_visible = p_visible,
          .on_open_properties =
              [&ctx](const PropertyTarget &target) {
                (void)openEntityProperties(ctx, target);
              },
          .on_jump_to_pos =
              [map_panel](const Domain::Position &pos) {
                if (map_panel) map_panel->centerOnTile(pos);
              },
          .on_pick_teleport_on_map =
              [&ctx](const PropertyTarget &target) {
                if (openEntityProperties(ctx, target) && ctx.dialogs) {
                  ctx.dialogs->entity_properties_controller
                      .startTeleportPicking();
                }
              },
          .on_open_container_add =
              [&ctx, app_settings](const Domain::Position &pos,
                                   uint64_t container_instance_id) {
                if (!ctx.dialogs || !ctx.tab_manager) return;
                auto *session = ctx.tab_manager->getActiveSession();
                if (!session || !session->getMap()) return;
                ctx.dialogs->entity_properties_controller
                    .requestDirectContainerItemPick(
                        {.session_id = session->getID(),
                         .pos = pos,
                         .container_instance_id = container_instance_id},
                        &ctx.dialogs->find_item, app_settings);
              },
          .on_select_raw = [&ctx](uint16_t sid) { selectRawBrush(ctx, sid); },
          .on_context_action =
              [&ctx, active](const UI::MapContextAction &action) -> bool {
                if (!active) return false;
                return Presentation::MapContextActionDispatcher::dispatch(
                    action, buildContextMenuDispatchContext(ctx, *active));
              },
          .show_notifications = true,
          .feedback = ctx.feedback_service,
      });
}

void PropertiesWiring::processDialogsFrame(
    const AppWiringContext &ctx, AppLogic::EditorSession *active,
    const Rendering::AnimationTicks *anim_ticks, bool read_only) {
  if (!ctx.dialogs) {
    return;
  }

  auto *sr = ctx.settings_registry;
  if (read_only) {
    if (ctx.dialogs->map_properties.isOpen()) {
      (void)ctx.dialogs->map_properties.render(/*modal_popup_open=*/true);
    }

    auto *map = active ? active->getMap() : nullptr;
    auto *client_data = resolveClientData(ctx, active);
    auto *sprite_manager = ctx.version_manager
                               ? ctx.version_manager->getSpriteManager()
                               : nullptr;
    const auto *brushes = resolveBrushRegistry(ctx);
    const auto *brush_controller = resolveBrushController(ctx);
    const auto *technical_items = sr ? &sr->getTechnicalItems() : nullptr;
    const auto *app_settings = sr ? &sr->getAppSettings() : nullptr;

    auto &epc = ctx.dialogs->entity_properties_controller;
    if (epc.isOpen() && map) {
      const auto &target = epc.getTarget();
      const auto &container = epc.getContainerSession();
      const Domain::Tile *tile = map->getTile(target.pos);
      const Domain::Item *item =
          (target.kind == PropertyTargetKind::Item)
              ? (container.isOpen()
                     ? container.getActiveItem()
                     : PropertyPlanner::findItemByInstanceId(
                           *map, target.pos, target.instance_id))
              : nullptr;
      ItemPropertyCapabilities item_caps{};
      if (item) {
        const Domain::Tile *caps_tile =
            container.isOpen() ? map->getTile(container.getTilePosition())
                               : tile;
        const auto *store =
            client_data ? &client_data->getItemDefinitionStore() : nullptr;
        item_caps = PropertyCapabilityResolver::resolveItemCapabilities(
            *item, caps_tile, store, *map, brushes);
      }
      const auto &validation = epc.getValidation();
      const auto tp_provider =
          buildTeleportPreviewProvider(ctx, active, anim_ticks);
      const bool has_tp_provider =
          static_cast<bool>(tp_provider.acquire_game_preview) ||
          static_cast<bool>(tp_provider.acquire_minimap_preview);
      const UI::EntityPropertiesWindow::RenderContext win_ctx{
          .kind = target.kind,
          .map = map,
          .client_data = client_data,
          .sprite_manager = sprite_manager,
          .brushes = brushes,
          .brush_controller = brush_controller,
          .technical_items = technical_items,
          .app_settings = app_settings,
          .teleport_preview_provider = has_tp_provider ? &tp_provider : nullptr,
          .item = item,
          .item_edit = &epc.getItemEditMutable(),
          .item_caps = item ? &item_caps : nullptr,
          .creature = (target.kind == PropertyTargetKind::Creature && tile)
                          ? tile->findCreatureByInstanceId(target.instance_id)
                          : nullptr,
          .creature_edit = &epc.getCreatureEditMutable(),
          .tile_pos = target.pos,
          .spawn = (target.kind == PropertyTargetKind::Spawn && tile)
                       ? tile->getSpawn()
                       : nullptr,
          .spawn_edit = &epc.getSpawnEditMutable(),
          .container_session = container.isOpen() ? &container : nullptr,
          .item_header_subtitle = epc.getActiveItemSubtitle(),
          .validation = validation.issues.empty() ? nullptr : &validation,
          .teleport_picking_active = epc.isPickingTeleportDestination(),
          .suppress_escape_close = true,
          .use_large_container_icons =
              app_settings ? app_settings->useLargeContainerIcons : true,
          .modal_popup_open = true,
          .has_unsaved_changes = epc.hasUnsavedChanges(),
      };
      (void)ctx.dialogs->entity_properties.render(win_ctx);
    }

    auto &bfc = ctx.dialogs->browse_field_controller;
    if (bfc.isOpen() && map) {
      const auto &tile_pos = bfc.getTilePosition();
      const UI::BrowseFieldDialog::RenderContext bf_ctx{
          .map = map,
          .tile = map->getTile(tile_pos),
          .tile_pos = tile_pos,
          .client_data = client_data,
          .sprite_manager = sprite_manager,
          .brushes = brushes,
          .brush_controller = brush_controller,
          .technical_items = technical_items,
      };
      (void)ctx.dialogs->browse_field.render(bf_ctx);
    }
    return;
  }

  ctx.dialogs->map_properties_controller.processFrame(
      Presentation::MapPropertiesController::ProcessContext{
          .dialog = &ctx.dialogs->map_properties,
          .document = active,
          .history = active,
          .active_session_id = active ? active->getID() : 0u,
          .show_notifications = true,
          .feedback = ctx.feedback_service,
      });

  ctx.dialogs->entity_properties_controller.processFrame(
      buildEntityProcessContext(ctx, active, anim_ticks));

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
          .brush_controller = resolveBrushController(ctx),
          .technical_items = sr ? &sr->getTechnicalItems() : nullptr,
          .active_session_id = active ? active->getID() : 0u,
          .on_open_properties =
              [&ctx](const PropertyTarget &target) {
                (void)openEntityProperties(ctx, target);
              },
          .on_select_raw = [&ctx](uint16_t sid) { selectRawBrush(ctx, sid); },
          .on_context_action =
              [&ctx, active](const UI::MapContextAction &action) -> bool {
                if (!active) return false;
                return Presentation::MapContextActionDispatcher::dispatch(
                    action, buildContextMenuDispatchContext(ctx, *active));
              },
          .show_notifications = true,
          .feedback = ctx.feedback_service,
      });
}

} // namespace MapEditor
