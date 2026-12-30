#include "Presentation/Dialogs/TileStackActionDispatcher.h"

#include "Brushes/BrushController.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/ContainerSessionActions.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/TileActionService.h"
#include <cstddef>
#include <spdlog/spdlog.h>
#include <variant>

namespace MapEditor::Presentation::TileStackActionDispatcher {

namespace {

using namespace Services::Properties;
using UI::Properties::TileStackAction;
using UI::Properties::TileStackActionKind;

[[nodiscard]] std::optional<size_t>
findSelectedItemStackIndex(const Domain::Tile &tile,
                           const PropertyTarget &target) noexcept {
  if (target.kind != PropertyTargetKind::Item) {
    return std::nullopt;
  }
  const auto &items = tile.getItems();
  for (size_t i = 0u; i < items.size(); ++i) {
    if (items[i] && items[i]->getInstanceId() == target.instance_id) {
      return i;
    }
  }
  return std::nullopt;
}

[[nodiscard]] uint64_t
resolveItemId(const TileStackAction &action,
              const PropertyTarget &selected_target) noexcept {
  return action.item_instance_id != 0u ? action.item_instance_id
                                       : selected_target.instance_id;
}

[[nodiscard]] PropertyTarget
makeEntityTarget(const Domain::Tile &tile, const Domain::Position &pos,
                 PropertyTargetKind kind, uint64_t action_id) noexcept {
  uint64_t id = action_id;
  if (id == 0u) {
    if (kind == PropertyTargetKind::Creature && tile.getCreature()) {
      id = tile.getCreature()->getInstanceId();
    } else if (kind == PropertyTargetKind::Spawn && tile.getSpawn()) {
      id = tile.getSpawn()->getInstanceId();
    }
  }
  return id != 0u ? PropertyTarget{kind, pos, id, {}} : PropertyTarget{};
}

[[nodiscard]] bool preferLockedDoors(const Context &ctx) noexcept {
  return ctx.brush_controller &&
         ctx.brush_controller->getBrushSettingsService() &&
         ctx.brush_controller->getBrushSettingsService()->getLockDoors();
}

[[nodiscard]] Result applyStackMove(const Domain::ChunkedMap &map,
                                    const Context &ctx, uint64_t item_id,
                                    size_t dst_index) {
  if (!ctx.document || !ctx.history || item_id == 0u) {
    return {};
  }
  const auto plan =
      TileActionService::planTileStackMove(map, ctx.tile_pos, item_id, dst_index);
  const bool applied =
      TileActionService::applyTileStackMove(*ctx.document, *ctx.history, plan)
          .applied;
  if (!applied) {
    return {};
  }
  return Result{
      .handled = true,
      .mutated = true,
      .updated_target =
          PropertyTarget{PropertyTargetKind::Item, ctx.tile_pos, item_id, {}},
  };
}

[[nodiscard]] Result applyDelete(const Domain::ChunkedMap &map,
                                 const Context &ctx,
                                 const PropertyTarget &target) {
  if (!target.isValid()) {
    return {};
  }
  if (ctx.on_delete_target) {
    return Result{.handled = ctx.on_delete_target(target)};
  }
  if (!ctx.document || !ctx.history) {
    return {};
  }
  const auto plan = TileActionService::planTileEntityDelete(map, target);
  const bool applied =
      TileActionService::applyTileEntityDelete(*ctx.document, *ctx.history, plan)
          .applied;
  return Result{.handled = applied, .mutated = applied};
}

} // namespace

Result dispatch(const TileStackAction &action, const Context &ctx) {
  if (!action.hasAction()) {
    return {};
  }

  switch (action.kind) {
  case TileStackActionKind::None:
  case TileStackActionKind::SelectItem:
  case TileStackActionKind::SelectCreature:
  case TileStackActionKind::SelectSpawn:
    return {};

  case TileStackActionKind::SelectRaw:
    if (action.server_id > 0u && ctx.on_select_raw) {
      ctx.on_select_raw(action.server_id);
      return {.handled = true};
    }
    return {};

  case TileStackActionKind::MapContext:
    if (!std::holds_alternative<std::monostate>(action.context_action) &&
        ctx.on_context_action) {
      return {.handled = ctx.on_context_action(action.context_action)};
    }
    return {};

  default:
    break;
  }

  if (!ctx.document || !ctx.document->getMap()) {
    return {};
  }
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const Domain::Tile *tile = map.getTile(ctx.tile_pos);
  if (!tile) {
    return {};
  }

  const Domain::ItemDefinitionStore *store =
      ContainerSessionActions::resolveItemStore(ctx.client_data);
  const PropertyTarget item_target{PropertyTargetKind::Item, ctx.tile_pos,
                                   action.item_instance_id, {}};

  switch (action.kind) {
  case TileStackActionKind::OpenProperties: {
    const PropertyTarget tgt =
        action.item_instance_id != 0u ? item_target : ctx.selected_target;
    if (PropertyPlanner::isTargetAlive(map, tgt) && ctx.on_open_properties) {
      ctx.on_open_properties(tgt);
      return {.handled = true};
    }
    return {};
  }

  case TileStackActionKind::OpenCreatureProperties:
  case TileStackActionKind::OpenSpawnProperties: {
    const auto kind =
        (action.kind == TileStackActionKind::OpenCreatureProperties)
            ? PropertyTargetKind::Creature
            : PropertyTargetKind::Spawn;
    const PropertyTarget tgt =
        makeEntityTarget(*tile, ctx.tile_pos, kind, action.item_instance_id);
    if (!PropertyPlanner::isTargetAlive(map, tgt)) {
      return {};
    }
    Result res{.updated_target = tgt};
    if (ctx.on_open_properties) {
      ctx.on_open_properties(tgt);
      res.handled = true;
    }
    return res;
  }

  case TileStackActionKind::MoveUp:
  case TileStackActionKind::MoveDown: {
    if (action.is_ground) {
      return {};
    }
    const auto idx =
        action.item_instance_id != 0u
            ? std::optional<size_t>(action.stack_index)
            : findSelectedItemStackIndex(*tile, ctx.selected_target);
    if (!idx) {
      return {};
    }
    const bool up = (action.kind == TileStackActionKind::MoveUp);
    if (up && *idx > 0u) {
      return applyStackMove(map, ctx,
                            resolveItemId(action, ctx.selected_target),
                            *idx - 1u);
    }
    if (!up && *idx + 1u < tile->getItemCount()) {
      return applyStackMove(map, ctx,
                            resolveItemId(action, ctx.selected_target),
                            *idx + 1u);
    }
    return {};
  }

  case TileStackActionKind::MoveItemToIndex:
    if (action.is_ground) {
      return {};
    }
    return applyStackMove(map, ctx, action.item_instance_id,
                          action.target_stack_index);

  case TileStackActionKind::Rotate: {
    const uint64_t id = resolveItemId(action, ctx.selected_target);
    if (id == 0u || !ctx.history) {
      return {};
    }
    const PropertyTarget tgt{PropertyTargetKind::Item, ctx.tile_pos, id, {}};
    const auto plan = TileActionService::planItemRotate(map, tgt, store);
    bool applied = false;
    if (plan.has_changes) {
      applied =
          TileActionService::applyItemRotate(*ctx.document, *ctx.history, plan)
              .applied;
    } else if (const auto door_plan = TileActionService::planDoorSwitch(
                   map, tgt, ctx.brushes, ctx.client_data,
                   preferLockedDoors(ctx));
               door_plan.use_wall_brush && door_plan.has_changes) {
      applied = TileActionService::applyDoorSwitch(
                    *ctx.document, *ctx.history, door_plan, ctx.mutable_brushes,
                    store)
                    .applied;
    }
    if (!applied && ctx.show_notifications && ctx.notify_noop_actions) {
      if (ctx.feedback) {
        ctx.feedback->postStatus({
            .severity = Core::UserFeedback::Severity::Info,
            .summary = "Selected item cannot be rotated.",
            .source = "Properties",
        });
      } else {
        spdlog::info("Selected item cannot be rotated.");
      }
    }
    return {.handled = applied, .mutated = applied};
  }

  case TileStackActionKind::SwitchDoor: {
    const uint64_t id = resolveItemId(action, ctx.selected_target);
    if (id == 0u || !ctx.history) {
      return {};
    }
    const PropertyTarget tgt{PropertyTargetKind::Item, ctx.tile_pos, id, {}};
    const auto plan = TileActionService::planDoorSwitch(
        map, tgt, ctx.brushes, ctx.client_data, preferLockedDoors(ctx));
    const bool applied =
        TileActionService::applyDoorSwitch(*ctx.document, *ctx.history, plan,
                                           ctx.mutable_brushes, store)
            .applied;
    if (!applied && ctx.show_notifications && ctx.notify_noop_actions) {
      if (ctx.feedback) {
        ctx.feedback->postStatus({
            .severity = Core::UserFeedback::Severity::Info,
            .summary = "Selected item is not a switchable door.",
            .source = "Properties",
        });
      } else {
        spdlog::info("Selected item is not a switchable door.");
      }
    }
    return {.handled = applied, .mutated = applied};
  }

  case TileStackActionKind::Delete:
    return applyDelete(map, ctx,
                       action.item_instance_id != 0u ? item_target
                                                     : ctx.selected_target);

  case TileStackActionKind::DeleteCreature:
    return applyDelete(map, ctx,
                       makeEntityTarget(*tile, ctx.tile_pos,
                                        PropertyTargetKind::Creature,
                                        action.item_instance_id));

  case TileStackActionKind::DeleteSpawn:
    return applyDelete(map, ctx,
                       makeEntityTarget(*tile, ctx.tile_pos,
                                        PropertyTargetKind::Spawn,
                                        action.item_instance_id));

  case TileStackActionKind::None:
  case TileStackActionKind::SelectItem:
  case TileStackActionKind::SelectCreature:
  case TileStackActionKind::SelectSpawn:
  case TileStackActionKind::SelectRaw:
  case TileStackActionKind::MapContext:
    return {};
  }

  return {};
}

} // namespace MapEditor::Presentation::TileStackActionDispatcher
