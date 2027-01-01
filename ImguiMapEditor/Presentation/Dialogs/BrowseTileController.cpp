#include "Presentation/Dialogs/BrowseTileController.h"

#include "Core/Feedback/IFeedbackSink.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/ContainerSessionActions.h"
#include "Presentation/Dialogs/TileStackActionDispatcher.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/PropertyValidator.h"
#include "Services/Properties/TileActionService.h"
#include "Services/Selection/SelectionService.h"
#include <spdlog/spdlog.h>
#include <utility>
#include <variant>

namespace MapEditor::Presentation {

namespace {

using namespace Services::Properties;

} // namespace

Core::UserFeedback::IFeedbackSink *BrowseTileController::effectiveFeedback(
    Core::UserFeedback::IFeedbackSink *frame_feedback) const noexcept {
  return frame_feedback ? frame_feedback : injected_feedback_;
}

BrowseTileController::BoundWarningContext
BrowseTileController::buildBoundWarningContext(
    const ProcessContext &ctx, Core::UserFeedback::IFeedbackSink *sink) {
  return BoundWarningContext{
      .window = ctx.window,
      .document = ctx.document,
      .history = ctx.history,
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .technical_items = ctx.technical_items,
      .brushes = ctx.brushes,
      .brush_controller = ctx.brush_controller,
      .app_settings = ctx.app_settings,
      .max_spawn_radius = ctx.max_spawn_radius,
      .can_pick_teleport = static_cast<bool>(ctx.on_pick_teleport_on_map),
      .can_add_container_item = static_cast<bool>(ctx.on_open_container_add),
      .on_jump_to_pos = ctx.on_jump_to_pos,
      .show_notifications = ctx.show_notifications,
      .feedback = sink,
  };
}

void BrowseTileController::cancel() noexcept {
  owner_.cancelPending();
  warning_queue_.clear();
  pending_item_commit_.reset();
  bound_warning_ctx_ = {};
}

void BrowseTileController::cancelIfSession(SessionID session_id) noexcept {
  if (pending_item_commit_.has_value() &&
      pending_item_commit_->session_id == session_id) {
    cancel();
  }
}

UI::BrowseTile::TileEntityInspector::Context
BrowseTileController::buildInspectorContext(
    const ProcessContext &ctx, const Domain::Position &pos,
    const Domain::Tile *tile) noexcept {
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

UI::BrowseTile::TileEntityInspector::Context
BrowseTileController::buildInspectorContextFromBound(
    const BoundWarningContext &ctx, const Domain::Position &pos,
    const Domain::Tile *tile) noexcept {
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
      .can_pick_teleport = ctx.can_pick_teleport,
      .can_add_container_item = ctx.can_add_container_item,
  };
}

void BrowseTileController::processFrame(const ProcessContext &ctx) {
  const bool block_actions = ctx.read_only || ctx.registries_busy;
  if (!block_actions) {
    last_active_session_id_ = ctx.active_session_id;
    if (pending_item_commit_.has_value()) {
      if (!ctx.document || !ctx.document->getMap() ||
          ctx.active_session_id != pending_item_commit_->session_id) {
        cancel();
      }
    }
  }

  if (ctx.window) {
    const Domain::ChunkedMap *map =
        (!ctx.registries_busy && ctx.document) ? ctx.document->getMap()
                                               : nullptr;
    const Services::Selection::SelectionService *selection =
        (!ctx.registries_busy && ctx.history)
            ? &ctx.history->getSelectionService()
            : nullptr;

    const UI::BrowseTileWindow::RenderContext render_ctx{
        .session_id = ctx.active_session_id,
        .map = map,
        .selection = selection,
        .client_data = ctx.registries_busy ? nullptr : ctx.client_data,
        .sprite_manager = ctx.registries_busy ? nullptr : ctx.sprite_manager,
        .technical_items = ctx.registries_busy ? nullptr : ctx.technical_items,
        .brushes = ctx.registries_busy ? nullptr : ctx.brushes,
        .brush_controller =
            ctx.registries_busy ? nullptr : ctx.brush_controller,
        .app_settings = ctx.app_settings,
        .view_settings = ctx.view_settings,
        .selection_settings = ctx.selection_settings,
        .map_mutation_epoch =
            (!ctx.registries_busy && ctx.document)
                ? ctx.document->getMapMutationEpoch()
                : 0u,
        .max_spawn_radius = ctx.max_spawn_radius,
        .has_session = (!ctx.registries_busy && map != nullptr &&
                        ctx.document != nullptr && ctx.history != nullptr),
        .can_open_properties =
            !block_actions && static_cast<bool>(ctx.on_open_properties),
        .can_pick_teleport =
            !block_actions && static_cast<bool>(ctx.on_pick_teleport_on_map),
        .can_add_container_item =
            !block_actions && static_cast<bool>(ctx.on_open_container_add),
        .read_only = block_actions,
        .registries_busy = ctx.registries_busy,
        .on_action =
            block_actions
                ? std::function<void(const UI::BrowseTileWindow::FrameAction &)>{}
                : std::function<void(const UI::BrowseTileWindow::FrameAction &)>(
                      [this, &ctx](const UI::BrowseTileWindow::FrameAction &act) {
                        handleFrameAction(act, ctx);
                      }),
    };
    (void)ctx.window->render(render_ctx, ctx.p_visible);
  }
}

bool BrowseTileController::flushPendingEdit(const ProcessContext &ctx) {
  if (!ctx.window || !ctx.document || !ctx.history) {
    return false;
  }
  return ctx.window->flushPendingEdit(
      [this, &ctx](const UI::BrowseTileWindow::FrameAction &act) {
        handleFrameAction(act, ctx);
      });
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

bool BrowseTileController::deleteTarget(const PropertyTarget &target,
                                        const ProcessContext &ctx) {
  if (!ctx.window || !ctx.document || !ctx.history || !ctx.document->getMap() ||
      !target.isValid()) {
    return false;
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
    return false;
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
  return true;
}

void BrowseTileController::handleStackAction(
    const UI::Properties::TileStackAction &action, const ProcessContext &ctx) {
  if (!action.hasAction() || !ctx.window || !ctx.document ||
      !ctx.document->getMap()) {
    return;
  }

  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const Domain::Position pos = ctx.window->getCurrentPosition();
  const auto res = TileStackActionDispatcher::dispatch(
      action,
      TileStackActionDispatcher::Context{
          .document = ctx.document,
          .history = ctx.history,
          .client_data = ctx.client_data,
          .brushes = ctx.brushes,
          .mutable_brushes = ctx.mutable_brushes,
          .brush_controller = ctx.brush_controller,
          .tile_pos = pos,
          .selected_target = ctx.window->getSelectedTarget(),
          .on_open_properties = ctx.on_open_properties,
          .on_select_raw = ctx.on_select_raw,
          .on_context_action = ctx.on_context_action,
          .on_delete_target =
              [this, &ctx](const PropertyTarget &tgt) {
                return deleteTarget(tgt, ctx);
              },
          .show_notifications = ctx.show_notifications,
          .notify_noop_actions = false,
          .feedback = effectiveFeedback(ctx.feedback),
      });

  if (res.mutated && ctx.history) {
    ctx.window->absorbSelectionRevision(&ctx.history->getSelectionService());
  }
  if (res.updated_target.has_value()) {
    ctx.window->setSelectedTarget(*res.updated_target);
  }
  if (res.mutated || res.updated_target.has_value()) {
    if (const Domain::Tile *live = map.getTile(pos)) {
      ctx.window->syncInspector(buildInspectorContext(ctx, pos, live), true);
    }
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
      .baseline_live_edit = PropertyPlanner::readItemProperties(*live),
      .expected_map_epoch = ctx.document->getMapMutationEpoch(),
  };

  Core::UserFeedback::IFeedbackSink *sink = effectiveFeedback(ctx.feedback);
  if (val.hasConfirmations()) {
    if (!sink) {
      return;
    }
    cancel();
    pending_item_commit_ = std::move(commit);
    bound_warning_ctx_ = buildBoundWarningContext(ctx, sink);
    const Core::ScopedOwnerToken tok = owner_.token();
    if (!warning_queue_.enqueueWarnings(
            val, ValidationWarningQueue::EnqueueContext{
                     .feedback = sink,
                     .source = "BrowseTile",
                     .scope_session_id =
                         ctx.active_session_id != 0u
                             ? std::optional<uint64_t>(ctx.active_session_id)
                             : std::nullopt,
                     .on_outcome =
                         [this, tok](const ValidationWarningQueue::Outcome &o) {
                           if (!tok.isAlive()) {
                             return;
                           }
                           handleWarningOutcome(o);
                         },
                 })) {
      cancel();
    }
    return;
  }

  commitItemPlan(commit, buildBoundWarningContext(ctx, sink));
}

void BrowseTileController::commitItemPlan(const PendingItemCommit &commit,
                                          const BoundWarningContext &ctx) {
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
          commit.target,
          buildInspectorContextFromBound(ctx, commit.target.pos, tile));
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

void BrowseTileController::handleWarningOutcome(
    const ValidationWarningQueue::Outcome &outcome) {
  if (outcome.kind == ValidationWarningQueue::OutcomeKind::None ||
      outcome.kind == ValidationWarningQueue::OutcomeKind::Advanced) {
    return;
  }

  const BoundWarningContext ctx = std::exchange(bound_warning_ctx_, {});
  const auto pending = std::exchange(pending_item_commit_, std::nullopt);
  if (!pending.has_value()) {
    return;
  }

  if (outcome.kind == ValidationWarningQueue::OutcomeKind::AllConfirmed) {
    if (pending->session_id != last_active_session_id_ || !ctx.document ||
        !ctx.document->getMap()) {
      return;
    }
    const Domain::ChunkedMap &map = *ctx.document->getMap();
    const Domain::Tile *tile = map.getTile(pending->target.pos);
    const Domain::Item *live =
        tile ? PropertyPlanner::findItemByInstanceId(
                   *tile, pending->target.instance_id)
             : nullptr;
    const bool epoch_changed =
        ctx.document->getMapMutationEpoch() != pending->expected_map_epoch;
    const bool item_stale =
        !live || (epoch_changed &&
                  PropertyPlanner::readItemProperties(*live) !=
                      pending->baseline_live_edit);
    if (item_stale) {
      if (ctx.show_notifications) {
        const std::string msg =
            "Item changed externally; pending property edit cancelled.";
        if (ctx.feedback) {
          ctx.feedback->postStatus({
              .severity = Core::UserFeedback::Severity::Warning,
              .summary = msg,
              .source = "BrowseTile",
          });
        } else {
          spdlog::warn("{}", msg);
        }
      }
      if (ctx.window && tile &&
          ctx.window->getSelectedTarget() == pending->target) {
        ctx.window->syncInspector(
            buildInspectorContextFromBound(ctx, pending->target.pos, tile),
            true);
      }
      return;
    }
    commitItemPlan(*pending, ctx);
    return;
  }

  if (ctx.window && ctx.document && ctx.document->getMap()) {
    if (const Domain::Tile *tile =
            ctx.document->getMap()->getTile(pending->target.pos);
        tile && ctx.window->getSelectedTarget() == pending->target) {
      ctx.window->syncInspector(
          buildInspectorContextFromBound(ctx, pending->target.pos, tile), true);
    }
  }
  if (outcome.kind == ValidationWarningQueue::OutcomeKind::JumpToConflict &&
      outcome.conflict_pos.has_value() && ctx.on_jump_to_pos) {
    ctx.on_jump_to_pos(*outcome.conflict_pos);
  }
}

} // namespace MapEditor::Presentation
