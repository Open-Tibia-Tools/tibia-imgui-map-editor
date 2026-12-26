#include "Presentation/Dialogs/BrowseFieldController.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/NotificationHelper.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include <variant>

namespace MapEditor::Presentation {

namespace {

using namespace Services::Properties;

[[nodiscard]] const Domain::ItemDefinitionStore *
resolveStore(const Services::ClientDataService *client_data) noexcept {
  return client_data ? &client_data->getItemDefinitionStore() : nullptr;
}

} // namespace

bool BrowseFieldController::openForTile(const Domain::Position &pos,
                                        const OpenContext &ctx) {
  if (!ctx.dialog || !ctx.map || !pos.isValid()) {
    return false;
  }

  tile_pos_ = pos;
  session_id_ = ctx.session_id;
  open_ = true;
  active_dialog_ = ctx.dialog;
  ctx.dialog->open(ctx.initial_item_instance_id);
  return true;
}

void BrowseFieldController::cancel(UI::BrowseFieldDialog *dialog) noexcept {
  UI::BrowseFieldDialog *target = dialog ? dialog : active_dialog_;
  if (target) {
    target->close();
  }
  open_ = false;
  session_id_ = 0u;
  tile_pos_ = {};
  active_dialog_ = nullptr;
}

void BrowseFieldController::cancelIfSession(
    SessionID session_id, UI::BrowseFieldDialog *dialog) noexcept {
  if (open_ && session_id_ == session_id) {
    cancel(dialog);
  }
}

void BrowseFieldController::processFrame(const ProcessContext &ctx) {
  if (!open_ || !ctx.dialog) {
    return;
  }
  if (!ctx.document || !ctx.document->getMap() ||
      ctx.active_session_id != session_id_) {
    cancel(ctx.dialog);
    return;
  }

  active_dialog_ = ctx.dialog;
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const Domain::Tile *tile = map.getTile(tile_pos_);
  const Domain::ItemDefinitionStore *store = resolveStore(ctx.client_data);

  bool can_select_raw = false;
  bool can_switch_door = false;
  bool can_rotate = false;

  if (tile) {
    const uint64_t sel_id = ctx.dialog->getSelectedInstanceId();
    const Domain::Item *sel_item =
        sel_id != 0u ? PropertyPlanner::findItemByInstanceId(*tile, sel_id)
                     : nullptr;
    if (!sel_item) {
      if (tile->getGround()) {
        sel_item = tile->getGround();
      } else if (tile->getItemCount() > 0u) {
        sel_item = tile->getItem(0u);
      }
    }
    if (sel_item) {
      const uint32_t sid = sel_item->getServerId();
      const bool has_raw_handler =
          static_cast<bool>(ctx.on_select_raw) ||
          static_cast<bool>(ctx.on_context_action) ||
          (ctx.context_dispatch != nullptr &&
           ctx.context_dispatch->brush_controller != nullptr &&
           ctx.context_dispatch->mode_coordinator != nullptr);
      can_select_raw = !sel_item->isInvalidOtbmItem() && sid > 0u &&
                       sid <= 0xFFFFu && has_raw_handler;
      const PropertyTarget sel_target{
          .kind = PropertyTargetKind::Item,
          .pos = tile_pos_,
          .instance_id = sel_item->getInstanceId(),
      };
      can_switch_door = PropertyPlanner::planDoorSwitch(
                            map, sel_target, ctx.brushes, ctx.client_data)
                            .has_changes;
      can_rotate =
          PropertyPlanner::planItemRotate(map, sel_target, store).has_changes;
    }
  }

  const UI::BrowseFieldDialog::RenderContext render_ctx{
      .map = &map,
      .tile = tile,
      .tile_pos = tile_pos_,
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .brushes = ctx.brushes,
      .brush_controller = ctx.brush_controller,
      .technical_items = ctx.technical_items,
      .selected_can_select_raw = can_select_raw,
      .selected_can_switch_door = can_switch_door,
      .selected_can_rotate = can_rotate,
  };

  const auto action = ctx.dialog->render(render_ctx);
  if (action.hasAction()) {
    (void)handleAction(action, ctx);
  }
  if (!ctx.dialog->isOpen() && open_) {
    open_ = false;
    session_id_ = 0u;
    tile_pos_ = {};
    active_dialog_ = nullptr;
  }
}

bool BrowseFieldController::handleAction(const UI::BrowseFieldAction &action,
                                         const ProcessContext &ctx) {
  if (!open_ || !action.hasAction()) {
    return false;
  }

  if (action.kind == UI::BrowseFieldActionKind::Close) {
    cancel(ctx.dialog);
    return true;
  }

  if (!ctx.document || !ctx.document->getMap() ||
      ctx.active_session_id != session_id_) {
    return false;
  }

  Domain::ChunkedMap &map = *ctx.document->getMap();
  const Domain::ItemDefinitionStore *store = resolveStore(ctx.client_data);
  const PropertyTarget target{
      .kind = PropertyTargetKind::Item,
      .pos = tile_pos_,
      .instance_id = action.item_instance_id,
  };

  switch (action.kind) {
  case UI::BrowseFieldActionKind::None:
  case UI::BrowseFieldActionKind::Close:
    return false;

  case UI::BrowseFieldActionKind::OpenProperties:
    if (PropertyPlanner::isTargetAlive(map, target) && ctx.on_open_properties) {
      ctx.on_open_properties(target);
      return true;
    }
    return false;

  case UI::BrowseFieldActionKind::MoveUp: {
    if (!ctx.history || action.is_ground || action.stack_index == 0u) {
      return false;
    }
    const auto plan = PropertyPlanner::planTileStackMove(
        map, tile_pos_, action.item_instance_id, action.stack_index - 1u, store,
        ctx.brushes);
    const auto res =
        PropertyApplier::applyTileStackMove(*ctx.document, *ctx.history, plan);
    if (res.applied && ctx.dialog) {
      ctx.dialog->setSelectedInstanceId(action.item_instance_id);
    }
    return res.applied;
  }

  case UI::BrowseFieldActionKind::MoveDown: {
    if (!ctx.history || action.is_ground) {
      return false;
    }
    const auto plan = PropertyPlanner::planTileStackMove(
        map, tile_pos_, action.item_instance_id, action.stack_index + 1u, store,
        ctx.brushes);
    const auto res =
        PropertyApplier::applyTileStackMove(*ctx.document, *ctx.history, plan);
    if (res.applied && ctx.dialog) {
      ctx.dialog->setSelectedInstanceId(action.item_instance_id);
    }
    return res.applied;
  }

  case UI::BrowseFieldActionKind::MoveItemToIndex: {
    if (!ctx.history || action.is_ground || action.item_instance_id == 0u) {
      return false;
    }
    const auto plan = PropertyPlanner::planTileStackMove(
        map, tile_pos_, action.item_instance_id, action.target_stack_index,
        store, ctx.brushes);
    const auto res =
        PropertyApplier::applyTileStackMove(*ctx.document, *ctx.history, plan);
    if (res.applied && ctx.dialog) {
      ctx.dialog->setSelectedInstanceId(action.item_instance_id);
    }
    return res.applied;
  }

  case UI::BrowseFieldActionKind::SelectRaw:
    if (action.server_id > 0u) {
      if (ctx.context_dispatch) {
        const UI::MapContextAction act =
            UI::ContextActions::SelectBrushCandidateAction{
                .selection = Brushes::ResolvedBrushSelection{
                    .mode = Brushes::BrushPickMode::Raw,
                    .displayName = "RAW Item",
                    .rawItemId = action.server_id,
                    .previewItemId = action.server_id,
                }};
        if (MapContextActionDispatcher::dispatch(act, *ctx.context_dispatch)) {
          return true;
        }
      }
      if (ctx.on_select_raw) {
        ctx.on_select_raw(action.server_id);
        return true;
      }
    }
    return false;

  case UI::BrowseFieldActionKind::MapContext: {
    if (std::holds_alternative<std::monostate>(action.context_action)) {
      return false;
    }
    if (ctx.on_context_action) {
      return ctx.on_context_action(action.context_action);
    }
    if (ctx.context_dispatch) {
      return MapContextActionDispatcher::dispatch(action.context_action,
                                                  *ctx.context_dispatch);
    }
    if (const auto *sel_brush =
            std::get_if<UI::ContextActions::SelectBrushCandidateAction>(
                &action.context_action);
        sel_brush && sel_brush->selection.rawItemId.has_value() &&
        ctx.on_select_raw) {
      ctx.on_select_raw(*sel_brush->selection.rawItemId);
      return true;
    }
    if (const auto *open_props =
            std::get_if<UI::ContextActions::OpenPropertiesAction>(
                &action.context_action);
        open_props && ctx.on_open_properties) {
      ctx.on_open_properties(open_props->target);
      return true;
    }
    const MapContextActionDispatcher::Context fallback{
        .document = ctx.document,
        .history = ctx.history,
        .session_id = ctx.active_session_id,
        .client_data = ctx.client_data,
        .uniqueness_index = ctx.uniqueness_index,
        .show_notifications = ctx.show_notifications,
    };
    return MapContextActionDispatcher::dispatch(action.context_action,
                                                fallback);
  }

  case UI::BrowseFieldActionKind::SwitchDoor: {
    if (!ctx.history) {
      return false;
    }
    const auto plan = PropertyPlanner::planDoorSwitch(
        map, target, ctx.brushes, ctx.client_data);
    const auto res =
        PropertyApplier::applyDoorSwitch(*ctx.document, *ctx.history, plan);
    if (!res.applied && ctx.show_notifications) {
      showInfo("Selected item is not a switchable door.", 2000);
    }
    return res.applied;
  }

  case UI::BrowseFieldActionKind::Rotate: {
    if (!ctx.history) {
      return false;
    }
    const auto plan = PropertyPlanner::planItemRotate(map, target, store);
    if (plan.has_changes) {
      return PropertyApplier::applyItemRotate(*ctx.document, *ctx.history, plan)
          .applied;
    }
    if (ctx.context_dispatch) {
      const UI::MapContextAction act = UI::ContextActions::RotateItemAction{
          .pos = tile_pos_, .instance_id = action.item_instance_id};
      if (MapContextActionDispatcher::dispatch(act, *ctx.context_dispatch)) {
        return true;
      }
    }
    if (ctx.show_notifications) {
      showInfo("Selected item cannot be rotated.", 2000);
    }
    return false;
  }

  case UI::BrowseFieldActionKind::Delete: {
    if (!ctx.history) {
      return false;
    }
    const auto plan = PropertyPlanner::planTileEntityDelete(map, target);
    const auto res = PropertyApplier::applyTileEntityDelete(*ctx.document,
                                                            *ctx.history, plan);
    if (res.applied && ctx.uniqueness_index &&
        ctx.uniqueness_index->isBuilt() && !res.mutated_positions.empty()) {
      ctx.uniqueness_index->onTilesMutated(map, res.mutated_positions);
    }
    return res.applied;
  }

  case UI::BrowseFieldActionKind::OpenCreatureProperties: {
    const Domain::Tile *tile = map.getTile(tile_pos_);
    const uint64_t cid =
        action.item_instance_id != 0u
            ? action.item_instance_id
            : ((tile && tile->getCreature())
                   ? tile->getCreature()->getInstanceId()
                   : 0u);
    const PropertyTarget creature_target{
        .kind = PropertyTargetKind::Creature,
        .pos = tile_pos_,
        .instance_id = cid,
    };
    if (PropertyPlanner::isTargetAlive(map, creature_target) &&
        ctx.on_open_properties) {
      ctx.on_open_properties(creature_target);
      return true;
    }
    return false;
  }

  case UI::BrowseFieldActionKind::OpenSpawnProperties: {
    const Domain::Tile *tile = map.getTile(tile_pos_);
    const uint64_t sid =
        action.item_instance_id != 0u
            ? action.item_instance_id
            : ((tile && tile->getSpawn()) ? tile->getSpawn()->getInstanceId()
                                          : 0u);
    const PropertyTarget spawn_target{
        .kind = PropertyTargetKind::Spawn,
        .pos = tile_pos_,
        .instance_id = sid,
    };
    if (PropertyPlanner::isTargetAlive(map, spawn_target) &&
        ctx.on_open_properties) {
      ctx.on_open_properties(spawn_target);
      return true;
    }
    return false;
  }

  case UI::BrowseFieldActionKind::DeleteCreature: {
    if (!ctx.history) {
      return false;
    }
    const Domain::Tile *tile = map.getTile(tile_pos_);
    const uint64_t cid =
        action.item_instance_id != 0u
            ? action.item_instance_id
            : ((tile && tile->getCreature())
                   ? tile->getCreature()->getInstanceId()
                   : 0u);
    const PropertyTarget creature_target{
        .kind = PropertyTargetKind::Creature,
        .pos = tile_pos_,
        .instance_id = cid,
    };
    const auto plan =
        PropertyPlanner::planTileEntityDelete(map, creature_target);
    const auto res = PropertyApplier::applyTileEntityDelete(*ctx.document,
                                                            *ctx.history, plan);
    return res.applied;
  }

  case UI::BrowseFieldActionKind::DeleteSpawn: {
    if (!ctx.history) {
      return false;
    }
    const Domain::Tile *tile = map.getTile(tile_pos_);
    const uint64_t sid =
        action.item_instance_id != 0u
            ? action.item_instance_id
            : ((tile && tile->getSpawn()) ? tile->getSpawn()->getInstanceId()
                                          : 0u);
    const PropertyTarget spawn_target{
        .kind = PropertyTargetKind::Spawn,
        .pos = tile_pos_,
        .instance_id = sid,
    };
    const auto plan = PropertyPlanner::planTileEntityDelete(map, spawn_target);
    const auto res = PropertyApplier::applyTileEntityDelete(*ctx.document,
                                                            *ctx.history, plan);
    return res.applied;
  }
  }

  return false;
}

} // namespace MapEditor::Presentation
