#include "Presentation/Dialogs/BrowseTileController.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/ContainerSessionActions.h"
#include "Presentation/NotificationHelper.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/PropertyValidator.h"
#include "Services/Properties/TileActionService.h"
#include "Services/Selection/SelectionService.h"
#include <utility>
#include <variant>

namespace MapEditor::Presentation {

namespace {

using namespace Services::Properties;

} // namespace

void BrowseTileController::cancel(
    UI::ConfirmationDialog *confirm_dialog) noexcept {
  if (confirm_dialog) {
    confirm_dialog->reset();
  }
  fallback_confirm_.reset();
  warning_queue_.clear();
  pending_item_commit_.reset();
}

void BrowseTileController::cancelIfSession(
    SessionID session_id, UI::ConfirmationDialog *confirm_dialog) noexcept {
  if (pending_item_commit_.has_value() &&
      pending_item_commit_->session_id == session_id) {
    cancel(confirm_dialog);
  }
}

UI::BrowseTile::TileEntityInspector::Context
BrowseTileController::buildInspectorContext(
    const ProcessContext &ctx, const Domain::Position &pos,
    const Domain::Tile *tile) const noexcept {
  return UI::BrowseTile::TileEntityInspector::Context{
      .map = ctx.document ? ctx.document->getMap() : nullptr,
      .tile = tile,
      .tile_pos = pos,
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .technical_items = ctx.technical_items,
      .brushes = ctx.brushes,
      .brush_controller = ctx.brush_controller,
      .app_settings = ctx.app_settings,
      .max_spawn_radius = ctx.max_spawn_radius,
      .map_mutation_epoch =
          ctx.document ? ctx.document->getMapMutationEpoch() : 0u,
      .can_pick_teleport = static_cast<bool>(ctx.on_pick_teleport_on_map),
      .can_add_container_item = static_cast<bool>(ctx.on_open_container_add),
  };
}

std::optional<size_t> BrowseTileController::findSelectedItemStackIndex(
    const Domain::Tile *tile, const PropertyTarget &target) const noexcept {
  if (!tile || target.kind != PropertyTargetKind::Item) {
    return std::nullopt;
  }
  const auto &items = tile->getItems();
  for (size_t i = 0u; i < items.size(); ++i) {
    if (items[i] && items[i]->getInstanceId() == target.instance_id) {
      return i;
    }
  }
  return std::nullopt;
}

void BrowseTileController::processFrame(const ProcessContext &ctx) {
  UI::ConfirmationDialog &confirm_dlg =
      ctx.confirm_dialog ? *ctx.confirm_dialog : fallback_confirm_;

  if (pending_item_commit_.has_value()) {
    if (!ctx.document || !ctx.document->getMap() ||
        ctx.active_session_id != pending_item_commit_->session_id) {
      cancel(ctx.confirm_dialog);
    }
  }

  if (ctx.window) {
    const Domain::ChunkedMap *map =
        ctx.document ? ctx.document->getMap() : nullptr;
    const Services::Selection::SelectionService *selection =
        ctx.history ? &ctx.history->getSelectionService() : nullptr;

    const UI::BrowseTileWindow::RenderContext render_ctx{
        .session_id = ctx.active_session_id,
        .map = map,
        .selection = selection,
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .technical_items = ctx.technical_items,
        .brushes = ctx.brushes,
        .brush_controller = ctx.brush_controller,
        .app_settings = ctx.app_settings,
        .view_settings = ctx.view_settings,
        .selection_settings = ctx.selection_settings,
        .map_mutation_epoch =
            ctx.document ? ctx.document->getMapMutationEpoch() : 0u,
        .max_spawn_radius = ctx.max_spawn_radius,
        .has_session =
            (map != nullptr && ctx.document != nullptr && ctx.history != nullptr),
        .can_open_properties = static_cast<bool>(ctx.on_open_properties),
        .can_pick_teleport = static_cast<bool>(ctx.on_pick_teleport_on_map),
        .can_add_container_item = static_cast<bool>(ctx.on_open_container_add),
        .on_action =
            [this, &ctx](const UI::BrowseTileWindow::FrameAction &act) {
              handleFrameAction(act, ctx);
            },
    };
    (void)ctx.window->render(render_ctx, ctx.p_visible);
  }

  processConfirmationDialog(confirm_dlg, ctx);
}

void BrowseTileController::handleFrameAction(
    const UI::BrowseTileWindow::FrameAction &action,
    const ProcessContext &ctx) {
  if (!action.hasAction()) {
    return;
  }

  if (action.toggle_flag.has_value() && ctx.document && ctx.history &&
      ctx.document->getMap() && ctx.window) {
    const Domain::Position pos = ctx.window->getCurrentPosition();
    const auto plan = TileActionService::planTileFlagToggle(
        *ctx.document->getMap(), pos, action.toggle_flag->flag,
        action.toggle_flag->label ? action.toggle_flag->label : "");
    (void)TileActionService::applyTileFlagToggle(*ctx.document, *ctx.history,
                                                 plan);
  }

  if (action.delete_target.has_value()) {
    deleteTarget(*action.delete_target, ctx);
  }

  if (action.open_properties.has_value() && action.open_properties->isValid() &&
      ctx.on_open_properties) {
    ctx.on_open_properties(*action.open_properties);
  }

  if (action.stack_action.hasAction()) {
    handleStackAction(action.stack_action, ctx);
  }

  if (action.inspector_action.hasAction()) {
    handleInspectorAction(action.inspector_action, ctx);
  }
}

void BrowseTileController::deleteTarget(const PropertyTarget &target,
                                        const ProcessContext &ctx) {
  if (!ctx.window || !ctx.document || !ctx.history || !ctx.document->getMap() ||
      !target.isValid()) {
    return;
  }
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const Domain::Position pos = ctx.window->getCurrentPosition();
  const Domain::Tile *before_tile = map.getTile(pos);
  const bool deleting_selected = (target == ctx.window->getSelectedTarget());
  const PropertyTarget survivor =
      deleting_selected
          ? TileActionService::computeSurvivingTargetAfterDelete(before_tile,
                                                                 target)
          : ctx.window->getSelectedTarget();

  const auto plan = TileActionService::planTileEntityDelete(map, target);
  const auto res =
      TileActionService::applyTileEntityDelete(*ctx.document, *ctx.history, plan);
  if (!res.applied) {
    return;
  }

  const auto &selection = ctx.history->getSelectionService();
  ctx.window->absorbSelectionRevision(&selection);
  if (deleting_selected) {
    ctx.window->setSelectedTarget(survivor);
  }
  const Domain::Tile *live_tile = map.getTile(pos);
  if (live_tile && selection.getUniqueTileCount() == 1u) {
    ctx.window->syncInspector(buildInspectorContext(ctx, pos, live_tile), true);
  } else {
    ctx.window->reset();
  }
}

void BrowseTileController::handleStackAction(
    const UI::Properties::TileStackAction &action, const ProcessContext &ctx) {
  using UI::Properties::TileStackActionKind;
  if (!action.hasAction() || !ctx.window || !ctx.document ||
      !ctx.document->getMap()) {
    return;
  }

  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const Domain::Position pos = ctx.window->getCurrentPosition();
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile) {
    return;
  }

  const PropertyTarget selected = ctx.window->getSelectedTarget();
  const auto resolveItemId = [&]() noexcept -> uint64_t {
    return action.item_instance_id != 0u ? action.item_instance_id
                                         : selected.instance_id;
  };
  const PropertyTarget item_target{PropertyTargetKind::Item, pos,
                                   action.item_instance_id, {}};
  const auto makeEntityTarget = [&](PropertyTargetKind kind) -> PropertyTarget {
    uint64_t id = action.item_instance_id;
    if (id == 0u) {
      if (kind == PropertyTargetKind::Creature && tile->getCreature()) {
        id = tile->getCreature()->getInstanceId();
      } else if (kind == PropertyTargetKind::Spawn && tile->getSpawn()) {
        id = tile->getSpawn()->getInstanceId();
      }
    }
    return id != 0u ? PropertyTarget{kind, pos, id, {}} : PropertyTarget{};
  };
  const auto applyStackMove = [&](uint64_t id, size_t dst_idx) {
    if (!ctx.history || id == 0u) return;
    const auto plan =
        TileActionService::planTileStackMove(map, pos, id, dst_idx);
    if (TileActionService::applyTileStackMove(*ctx.document, *ctx.history, plan)
            .applied) {
      ctx.window->absorbSelectionRevision(&ctx.history->getSelectionService());
      ctx.window->setSelectedTarget(
          {PropertyTargetKind::Item, pos, id, {}});
      if (const Domain::Tile *live = map.getTile(pos)) {
        ctx.window->syncInspector(buildInspectorContext(ctx, pos, live), true);
      }
    }
  };

  switch (action.kind) {
  case TileStackActionKind::None:
  case TileStackActionKind::SelectItem:
  case TileStackActionKind::SelectCreature:
  case TileStackActionKind::SelectSpawn:
    return;

  case TileStackActionKind::OpenProperties: {
    const PropertyTarget tgt =
        action.item_instance_id != 0u ? item_target : selected;
    if (tgt.isValid() && ctx.on_open_properties) {
      ctx.on_open_properties(tgt);
    }
    return;
  }

  case TileStackActionKind::OpenCreatureProperties:
  case TileStackActionKind::OpenSpawnProperties: {
    const auto kind = action.kind == TileStackActionKind::OpenCreatureProperties
                          ? PropertyTargetKind::Creature
                          : PropertyTargetKind::Spawn;
    if (const auto tgt = makeEntityTarget(kind); tgt.isValid()) {
      ctx.window->setSelectedTarget(tgt);
      ctx.window->syncInspector(buildInspectorContext(ctx, pos, tile), true);
      if (ctx.on_open_properties) {
        ctx.on_open_properties(tgt);
      }
    }
    return;
  }

  case TileStackActionKind::MoveUp:
  case TileStackActionKind::MoveDown: {
    if (action.is_ground) return;
    const auto idx = action.item_instance_id != 0u
                         ? std::optional<size_t>(action.stack_index)
                         : findSelectedItemStackIndex(tile, selected);
    if (!idx) return;
    const bool up = (action.kind == TileStackActionKind::MoveUp);
    if (up && *idx > 0u) {
      applyStackMove(resolveItemId(), *idx - 1u);
    } else if (!up && *idx + 1u < tile->getItemCount()) {
      applyStackMove(resolveItemId(), *idx + 1u);
    }
    return;
  }

  case TileStackActionKind::MoveItemToIndex:
    if (!action.is_ground) {
      applyStackMove(action.item_instance_id, action.target_stack_index);
    }
    return;

  case TileStackActionKind::Rotate:
  case TileStackActionKind::SwitchDoor: {
    const uint64_t id = resolveItemId();
    if (id == 0u || !ctx.history) return;
    const Domain::ItemDefinitionStore *store =
        ContainerSessionActions::resolveItemStore(ctx.client_data);
    const PropertyTarget tgt{PropertyTargetKind::Item, pos, id, {}};
    const bool applied =
        (action.kind == TileStackActionKind::Rotate)
            ? TileActionService::applyItemRotate(
                  *ctx.document, *ctx.history,
                  TileActionService::planItemRotate(map, tgt, store))
                  .applied
            : TileActionService::applyDoorSwitch(
                  *ctx.document, *ctx.history,
                  TileActionService::planDoorSwitch(map, tgt, ctx.brushes,
                                                    ctx.client_data),
                  ctx.mutable_brushes, store)
                  .applied;
    if (applied) {
      ctx.window->absorbSelectionRevision(&ctx.history->getSelectionService());
      if (const Domain::Tile *live = map.getTile(pos)) {
        ctx.window->syncInspector(buildInspectorContext(ctx, pos, live), true);
      }
    }
    return;
  }

  case TileStackActionKind::SelectRaw:
    if (action.server_id > 0u && ctx.on_select_raw) {
      ctx.on_select_raw(action.server_id);
    }
    return;

  case TileStackActionKind::Delete:
    deleteTarget(action.item_instance_id != 0u ? item_target : selected, ctx);
    return;

  case TileStackActionKind::DeleteCreature:
    deleteTarget(makeEntityTarget(PropertyTargetKind::Creature), ctx);
    return;

  case TileStackActionKind::DeleteSpawn:
    deleteTarget(makeEntityTarget(PropertyTargetKind::Spawn), ctx);
    return;

  case TileStackActionKind::MapContext:
    if (!std::holds_alternative<std::monostate>(action.context_action) &&
        ctx.on_context_action) {
      (void)ctx.on_context_action(action.context_action);
    }
    return;
  }
}

void BrowseTileController::handleInspectorAction(
    const UI::BrowseTile::TileEntityInspector::InspectorAction &action,
    const ProcessContext &ctx) {
  if (action.commit_item) {
    submitItemCommit(ctx);
  }
  if (action.commit_creature) {
    submitCreatureCommit(ctx);
  }
  if (action.commit_spawn) {
    submitSpawnCommit(ctx);
  }
  if (action.delete_spawn_creature.has_value()) {
    deleteSpawnCreature(*action.delete_spawn_creature, ctx);
  }
  if (action.pick_teleport_on_map.has_value() && ctx.on_pick_teleport_on_map) {
    ctx.on_pick_teleport_on_map(*action.pick_teleport_on_map);
  }
  if (action.jump_to_pos.has_value() && ctx.on_jump_to_pos) {
    ctx.on_jump_to_pos(*action.jump_to_pos);
  }
  if (action.open_container_add.has_value() && ctx.on_open_container_add) {
    ctx.on_open_container_add(action.open_container_add->first,
                              action.open_container_add->second);
  }
  if (action.open_properties.has_value() && ctx.on_open_properties) {
    ctx.on_open_properties(*action.open_properties);
  }
  if (!std::holds_alternative<std::monostate>(action.context_action) &&
      ctx.on_context_action) {
    (void)ctx.on_context_action(action.context_action);
  }
}

void BrowseTileController::submitItemCommit(const ProcessContext &ctx) {
  if (!ctx.window || !ctx.document || !ctx.history || !ctx.document->getMap()) {
    return;
  }
  const PropertyTarget target = ctx.window->getSelectedTarget();
  if (target.kind != PropertyTargetKind::Item || !target.isValid()) {
    return;
  }
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const Domain::Tile *tile = map.getTile(target.pos);
  const Domain::Item *live =
      tile ? PropertyPlanner::findItemByInstanceId(*tile, target.instance_id)
           : nullptr;
  if (!live) {
    return;
  }

  if (ctx.uniqueness_index) {
    ctx.uniqueness_index->ensureBuilt(map);
  }
  const ItemValidationOptions val_opts{
      .warn_duplicate_door_id =
          ctx.app_settings ? ctx.app_settings->warnDuplicateDoorId : true,
      .uniqueness_index = ctx.uniqueness_index,
  };
  const auto &caps = ctx.window->getItemCapabilities();
  const auto &edit = ctx.window->getItemEdit();
  ValidationResult val = PropertyValidator::validateItemEdit(
      map, tile, *live, caps, edit, val_opts);

  if (val.hasErrors()) {
    ctx.window->setValidation(std::move(val));
    return;
  }

  ctx.window->clearValidation();
  PendingItemCommit commit{
      .session_id = ctx.active_session_id,
      .target = target,
      .caps = caps,
      .edit = edit,
  };

  if (val.hasConfirmations()) {
    UI::ConfirmationDialog &confirm_dlg =
        ctx.confirm_dialog ? *ctx.confirm_dialog : fallback_confirm_;
    if (warning_queue_.enqueueWarnings(val, confirm_dlg)) {
      pending_item_commit_ = std::move(commit);
      return;
    }
  }

  commitItemPlan(commit, ctx);
}

void BrowseTileController::commitItemPlan(const PendingItemCommit &commit,
                                          const ProcessContext &ctx) {
  if (!ctx.window || !ctx.document || !ctx.history || !ctx.document->getMap()) {
    return;
  }
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const auto plan = PropertyPlanner::planItemEdit(
      map, commit.target, commit.caps, commit.edit,
      ContainerSessionActions::resolveItemStore(ctx.client_data));
  const auto res =
      PropertyApplier::applyItemEdit(*ctx.document, *ctx.history, plan);
  if (res.applied) {
    ctx.window->absorbSelectionRevision(&ctx.history->getSelectionService());
    if (const Domain::Tile *tile = map.getTile(commit.target.pos)) {
      ctx.window->markInspectorCommitted(
          commit.target, buildInspectorContext(ctx, commit.target.pos, tile));
    }
  }
}

void BrowseTileController::submitCreatureCommit(const ProcessContext &ctx) {
  if (!ctx.window || !ctx.document || !ctx.history || !ctx.document->getMap()) {
    return;
  }
  const PropertyTarget target = ctx.window->getSelectedTarget();
  if (target.kind != PropertyTargetKind::Creature || !target.isValid()) {
    return;
  }
  const auto &edit = ctx.window->getCreatureEdit();
  ValidationResult val = PropertyValidator::validateCreatureEdit(edit);
  if (val.hasErrors()) {
    ctx.window->setValidation(std::move(val));
    return;
  }
  ctx.window->clearValidation();
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const auto plan = PropertyPlanner::planCreatureEdit(map, target, edit);
  if (PropertyApplier::applyCreatureEdit(*ctx.document, *ctx.history, plan)
          .applied) {
    ctx.window->absorbSelectionRevision(&ctx.history->getSelectionService());
    if (const Domain::Tile *tile = map.getTile(target.pos)) {
      ctx.window->markInspectorCommitted(
          target, buildInspectorContext(ctx, target.pos, tile));
    }
  }
}

void BrowseTileController::submitSpawnCommit(const ProcessContext &ctx) {
  if (!ctx.window || !ctx.document || !ctx.history || !ctx.document->getMap()) {
    return;
  }
  const PropertyTarget target = ctx.window->getSelectedTarget();
  if (target.kind != PropertyTargetKind::Spawn || !target.isValid()) {
    return;
  }
  const auto &edit = ctx.window->getSpawnEdit();
  ValidationResult val =
      PropertyValidator::validateSpawnEdit(edit, ctx.max_spawn_radius);
  if (val.hasErrors()) {
    ctx.window->setValidation(std::move(val));
    return;
  }
  ctx.window->clearValidation();
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const auto plan =
      PropertyPlanner::planSpawnEdit(map, target, edit, ctx.max_spawn_radius);
  if (PropertyApplier::applySpawnEdit(*ctx.document, *ctx.history, plan)
          .applied) {
    ctx.window->absorbSelectionRevision(&ctx.history->getSelectionService());
    if (const Domain::Tile *tile = map.getTile(target.pos)) {
      ctx.window->markInspectorCommitted(
          target, buildInspectorContext(ctx, target.pos, tile));
    }
  }
}

void BrowseTileController::deleteSpawnCreature(
    const PropertyTarget &creature_target, const ProcessContext &ctx) {
  if (!ctx.window || !ctx.document || !ctx.history || !ctx.document->getMap() ||
      creature_target.kind != PropertyTargetKind::Creature ||
      !creature_target.isValid()) {
    return;
  }
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const auto plan =
      TileActionService::planTileEntityDelete(map, creature_target);
  if (TileActionService::applyTileEntityDelete(*ctx.document, *ctx.history,
                                               plan)
          .applied) {
    ctx.window->absorbSelectionRevision(&ctx.history->getSelectionService());
    const Domain::Position pos = ctx.window->getCurrentPosition();
    if (const Domain::Tile *tile = map.getTile(pos)) {
      ctx.window->markInspectorCommitted(
          ctx.window->getSelectedTarget(),
          buildInspectorContext(ctx, pos, tile));
    }
  }
}

void BrowseTileController::processConfirmationDialog(
    UI::ConfirmationDialog &dlg, const ProcessContext &ctx) {
  const auto res = dlg.render();
  if (res == UI::ConfirmationDialog::Result::None) {
    return;
  }
  const auto outcome = warning_queue_.handleDialogResult(res, dlg);
  if (outcome.kind == ValidationWarningQueue::OutcomeKind::AllConfirmed) {
    if (const auto pending = std::exchange(pending_item_commit_, std::nullopt);
        pending.has_value() && pending->session_id == ctx.active_session_id) {
      commitItemPlan(*pending, ctx);
    }
  } else if (outcome.kind ==
             ValidationWarningQueue::OutcomeKind::JumpToConflict ||
             outcome.kind == ValidationWarningQueue::OutcomeKind::Cancelled) {
    const auto cancelled = std::exchange(pending_item_commit_, std::nullopt);
    if (cancelled.has_value() && ctx.window && ctx.document &&
        ctx.document->getMap()) {
      if (const Domain::Tile *tile =
              ctx.document->getMap()->getTile(cancelled->target.pos);
          tile && ctx.window->getSelectedTarget() == cancelled->target) {
        ctx.window->syncInspector(
            buildInspectorContext(ctx, cancelled->target.pos, tile), true);
      }
    }
    if (outcome.kind == ValidationWarningQueue::OutcomeKind::JumpToConflict &&
        outcome.conflict_pos.has_value() && ctx.on_jump_to_pos) {
      ctx.on_jump_to_pos(*outcome.conflict_pos);
    }
  }
}

} // namespace MapEditor::Presentation
