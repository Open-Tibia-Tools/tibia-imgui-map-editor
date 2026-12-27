#include "Presentation/Dialogs/EntityPropertiesController.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Presentation/NotificationHelper.h"
#include "Services/AppSettings.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include <format>
#include <utility>
#include <variant>

namespace MapEditor::Presentation {

using namespace Services::Properties;

bool EntityPropertiesController::openForTarget(const PropertyTarget &target,
                                               const OpenContext &ctx) {
  if (!ctx.window || !ctx.map || !target.isValid()) return false;
  cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
  if (!model_.loadTarget(target, *ctx.map, ctx.client_data, ctx.brushes)) {
    return false;
  }

  session_id_ = ctx.session_id;
  last_mutation_epoch_ = ctx.map_mutation_epoch;
  open_ = true;
  pending_window_focus_ = pending_external_conflict_ = false;
  teleport_pick_.reset();
  ctx.window->open();
  return true;
}

void EntityPropertiesController::cancel(
    UI::EntityPropertiesWindow *window, UI::ConfirmationDialog *confirm_dialog,
    UI::Dialogs::FindItemDialog *find_item_dialog) noexcept {
  if (window) window->close();
  if (confirm_dialog) confirm_dialog->reset();
  container_pick_.cancel(find_item_dialog);
  model_.reset();
  warning_queue_.clear();
  teleport_pick_.reset();
  pending_switch_target_.reset();
  pending_switch_after_commit_.reset();
  open_ = pending_window_focus_ = pending_external_conflict_ = false;
  session_id_ = last_mutation_epoch_ = 0u;
}

void EntityPropertiesController::cancelIfSession(
    SessionID session_id, UI::EntityPropertiesWindow *window,
    UI::ConfirmationDialog *confirm_dialog,
    UI::Dialogs::FindItemDialog *find_item_dialog) noexcept {
  if ((open_ && session_id_ == session_id) ||
      container_pick_.hasDirectPickForSession(session_id)) {
    cancel(window, confirm_dialog, find_item_dialog);
  }
}

EntityPropertyEditModel::Context
EntityPropertiesController::buildModelContext(
    const ProcessContext &ctx) const noexcept {
  return EntityPropertyEditModel::Context{
      .map = ctx.document ? ctx.document->getMap() : nullptr,
      .client_data = ctx.client_data,
      .brushes = ctx.brushes,
      .validation_options =
          {.warn_duplicate_door_id =
               ctx.app_settings ? ctx.app_settings->warnDuplicateDoorId : true,
           .uniqueness_index = ctx.uniqueness_index},
      .max_spawn_radius = ctx.max_spawn_radius,
      .show_notifications = ctx.show_notifications,
  };
}

bool EntityPropertiesController::syncWithMapEpoch(const ProcessContext &ctx) {
  const Domain::ChunkedMap *map = ctx.document ? ctx.document->getMap() : nullptr;
  if (!map) return false;
  const uint64_t cur_epoch = ctx.document->getMapMutationEpoch();
  if (cur_epoch == last_mutation_epoch_) return true;
  last_mutation_epoch_ = cur_epoch;

  if (!PropertyPlanner::isTargetAlive(*map, model_.getTarget())) {
    if (ctx.show_notifications) {
      showWarning("Target entity no longer exists on the map.", 2500);
    }
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    return false;
  }

  const auto &session = model_.getContainerSession();
  if (session.isOpen() && session.hasUnacknowledgedExternalDivergence(*map)) {
    if (!model_.hasUnsavedChanges(buildModelContext(ctx))) {
      model_.reloadContainerFromMap(*map, ctx.client_data, ctx.brushes);
    } else if (ctx.confirm_dialog) {
      warning_queue_.clear();
      pending_switch_target_.reset();
      pending_switch_after_commit_.reset();
      pending_external_conflict_ = true;
      ctx.confirm_dialog->show(
          "External Container Changes",
          "This container was modified on the map while open. "
          "Reload external changes, keep your edits and overwrite on "
          "save, or close without saving?",
          "Reload External", false, "Cancel", "Keep & Overwrite");
    } else {
      cancel(ctx.window, nullptr, ctx.find_item_dialog);
      return false;
    }
    return true;
  }

  model_.syncLiveNonContainer(*map, ctx.client_data, ctx.brushes);
  return true;
}

void EntityPropertiesController::processFrame(const ProcessContext &ctx) {
  container_pick_.syncOpenState(open_, ctx.active_session_id,
                                ctx.find_item_dialog);
  if (!open_) {
    if (ctx.confirm_dialog) (void)ctx.confirm_dialog->render();
    return;
  }
  if (!ctx.window || !ctx.document || !ctx.document->getMap() ||
      ctx.active_session_id != session_id_) {
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    if (ctx.confirm_dialog) (void)ctx.confirm_dialog->render();
    return;
  }
  if (std::exchange(pending_window_focus_, false)) ctx.window->requestFocus();
  if (!syncWithMapEpoch(ctx)) {
    if (ctx.confirm_dialog) (void)ctx.confirm_dialog->render();
    return;
  }

  const bool has_tp_provider =
      static_cast<bool>(ctx.teleport_preview_provider.acquire_game_preview) ||
      static_cast<bool>(ctx.teleport_preview_provider.acquire_minimap_preview);
  UI::EntityPropertiesWindow::RenderContext win_ctx{
      .client_data = ctx.client_data, .sprite_manager = ctx.sprite_manager,
      .brushes = ctx.brushes, .brush_controller = ctx.brush_controller,
      .technical_items = ctx.technical_items, .app_settings = ctx.app_settings,
      .teleport_preview_provider =
          has_tp_provider ? &ctx.teleport_preview_provider : nullptr,
      .max_spawn_radius = ctx.max_spawn_radius,
      .teleport_picking_active = isPickingTeleportDestination(),
      .suppress_escape_close = teleport_pick_.consumeSuppressEscape(),
      .use_large_container_icons =
          ctx.app_settings ? ctx.app_settings->useLargeContainerIcons : true,
      .modal_popup_open = (ctx.confirm_dialog && ctx.confirm_dialog->isOpen()) ||
                          hasPendingWarning() ||
                          pending_switch_target_.has_value() ||
                          pending_external_conflict_,
  };
  model_.populateRenderContext(*ctx.document->getMap(), win_ctx);

  if (const auto action = ctx.window->render(win_ctx); action.hasAction()) {
    handleWindowAction(action, ctx);
  }
  if (ctx.confirm_dialog) {
    processConfirmationDialog(*ctx.confirm_dialog, ctx);
  }
}

void EntityPropertiesController::handleWindowAction(
    const UI::EntityPropertiesWindow::WindowAction &action,
    const ProcessContext &ctx) {
  if (!open_) return;
  if (action.edited) {
    model_.markUserEdited();
    model_.clearValidation();
  }
  if (action.cancel_requested) {
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    return;
  }
  if (action.cancel_teleport_pick) teleport_pick_.stop();
  if (action.pick_teleport_on_map) {
    teleport_pick_.toggle(model_.getTarget().kind == PropertyTargetKind::Item &&
                          model_.getActiveItemCapabilities().is_teleport);
  }
  if (action.go_to_teleport && model_.getItemEdit().teleport_dest.has_value() &&
      ctx.on_jump_to_pos) {
    ctx.on_jump_to_pos(*model_.getItemEdit().teleport_dest);
  }
  if (action.jump_to_pos.has_value() && ctx.on_jump_to_pos) {
    ctx.on_jump_to_pos(*action.jump_to_pos);
  }
  if (!std::holds_alternative<std::monostate>(action.context_action) &&
      ctx.on_context_action) {
    (void)ctx.on_context_action(action.context_action);
  }
  if (action.open_entity_properties.has_value()) {
    requestSwitchTarget(*action.open_entity_properties, ctx);
    return;
  }
  if (action.container_action.hasAction() &&
      model_.getContainerSession().isOpen() && ctx.document &&
      ctx.document->getMap()) {
    const Domain::ChunkedMap *map = ctx.document->getMap();
    const auto mctx = buildModelContext(ctx);
    const ContainerSessionActions::ContainerActionContext act_ctx{
        map, ctx.client_data, ctx.brushes, mctx.validation_options,
        ctx.show_notifications};
    const auto outcome = ContainerSessionActions::applyGridAction(
        model_.mutableContainerSession(), action.container_action,
        model_.getActiveItemCapabilities(), model_.getItemEdit(), act_ctx,
        model_.mutableValidation());
    if (outcome.mutated_working_tree) model_.markUserEdited();
    if (outcome.selection_changed) {
      teleport_pick_.stop();
      model_.syncActiveContainerItemState(*map, ctx.client_data, ctx.brushes);
      if (ctx.window) ctx.window->requestInitialFieldFocus();
    }
    if (outcome.open_item_picker.has_value()) {
      container_pick_.requestContainerPick(
          *outcome.open_item_picker, ctx.find_item_dialog, ctx.app_settings);
    }
  }
  if (action.commit_requested) submitCommit(ctx);
}

bool EntityPropertiesController::handleFindItemResult(
    const UI::Dialogs::FindItemDialogResult &result,
    const Services::ClientDataService *cd, const Domain::ChunkedMap *map,
    const Brushes::BrushRegistry *brushes, bool show_notifications) {
  const auto outcome = container_pick_.handleResult(
      result, open_, {&model_.mutableContainerSession(), cd, show_notifications},
      {});
  if (outcome.added_to_session) {
    model_.refreshAfterContainerPick(map, cd, brushes);
  }
  return outcome.consumed;
}

bool EntityPropertiesController::handleFindItemResult(
    const UI::Dialogs::FindItemDialogResult &result,
    const ProcessContext &ctx) {
  const auto outcome = container_pick_.handleResult(
      result, open_,
      {&model_.mutableContainerSession(), ctx.client_data,
       ctx.show_notifications},
      {ctx.document, ctx.history, ctx.active_session_id,
       ctx.show_notifications});
  if (outcome.added_to_session) {
    model_.refreshAfterContainerPick(
        ctx.document ? ctx.document->getMap() : nullptr, ctx.client_data,
        ctx.brushes);
  }
  return outcome.consumed;
}

void EntityPropertiesController::requestDirectContainerItemPick(
    const DirectContainerPickRequest &req,
    UI::Dialogs::FindItemDialog *find_item_dialog,
    const Services::AppSettings *app_settings) {
  container_pick_.requestDirectContainerPick(req, find_item_dialog,
                                             app_settings);
}

bool EntityPropertiesController::handleTeleportPickClick(
    const Domain::Position &pos) {
  if (!open_) return false;
  auto &session = model_.mutableContainerSession();
  const bool applied = teleport_pick_.applyPickedDestination(
      pos,
      model_.getTarget().kind == PropertyTargetKind::Item &&
          model_.getActiveItemCapabilities().is_teleport,
      model_.mutableItemEdit(), session.isOpen() ? &session : nullptr,
      model_.mutableValidation());
  if (applied) {
    model_.markUserEdited();
    pending_window_focus_ = true;
  }
  return applied;
}

void EntityPropertiesController::submitCommit(const ProcessContext &ctx) {
  if (!open_ || !ctx.document || !ctx.document->getMap()) return;
  if (ctx.uniqueness_index) {
    ctx.uniqueness_index->ensureBuilt(*ctx.document->getMap());
  }
  teleport_pick_.stop();
  warning_queue_.clear();

  const auto val_outcome = model_.validateForCommit(buildModelContext(ctx));
  if (val_outcome.target_missing) {
    if (ctx.show_notifications) {
      showWarning("Target entity no longer exists on the map.", 2500);
    }
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    return;
  }
  if (val_outcome.has_errors) {
    pending_switch_after_commit_.reset();
    return;
  }

  if (model_.getValidation().hasConfirmations()) {
    if (!ctx.confirm_dialog) {
      pending_switch_after_commit_.reset();
      return;
    }
    const bool has_warnings =
        warning_queue_.enqueueWarnings(model_.getValidation(),
                                       *ctx.confirm_dialog);
    model_.clearValidation();
    if (has_warnings) return;
  } else {
    model_.clearValidation();
  }
  commitToMap(ctx);
}

void EntityPropertiesController::requestSwitchTarget(
    const PropertyTarget &next, const ProcessContext &ctx) {
  if (!open_ || !next.isValid() || !ctx.document || !ctx.document->getMap()) {
    return;
  }
  if (!model_.hasUnsavedChanges(buildModelContext(ctx))) {
    openSwitchTarget(next, ctx);
    return;
  }
  if (!ctx.confirm_dialog) {
    return;
  }
  pending_switch_target_ = next;
  ctx.confirm_dialog->show(
      "Unsaved Changes",
      std::format("{} has unsaved changes. Save before opening {}?",
                  model_.displayEntityLabel(),
                  EntityPropertyEditModel::labelForKind(next.kind)),
      "Save & Open", false, "Cancel", "Discard & Open");
}

void EntityPropertiesController::openSwitchTarget(const PropertyTarget &next,
                                                  const ProcessContext &ctx) {
  if (!ctx.document || !ctx.document->getMap() || !ctx.window) {
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    return;
  }
  const OpenContext open_ctx{
      .window = ctx.window, .confirm_dialog = ctx.confirm_dialog,
      .find_item_dialog = ctx.find_item_dialog, .map = ctx.document->getMap(),
      .client_data = ctx.client_data, .brushes = ctx.brushes,
      .uniqueness_index = ctx.uniqueness_index, .session_id = session_id_,
      .map_mutation_epoch = ctx.document->getMapMutationEpoch(),
      .show_notifications = ctx.show_notifications,
  };
  if (!openForTarget(next, open_ctx)) {
    if (ctx.show_notifications) {
      showWarning("Target entity no longer exists on the map.", 2500);
    }
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
  }
}

void EntityPropertiesController::processConfirmationDialog(
    UI::ConfirmationDialog &dlg, const ProcessContext &ctx) {
  const auto res = dlg.render();
  if (res == UI::ConfirmationDialog::Result::None) return;

  if (pending_external_conflict_) {
    pending_external_conflict_ = false;
    if (res == UI::ConfirmationDialog::Result::Confirmed) {
      if (ctx.document && ctx.document->getMap()) {
        model_.reloadContainerFromMap(*ctx.document->getMap(), ctx.client_data,
                                      ctx.brushes);
      }
    } else if (res == UI::ConfirmationDialog::Result::ExtraAction) {
      if (ctx.document && ctx.document->getMap()) {
        model_.mutableContainerSession().acknowledgeExternalState(
            *ctx.document->getMap());
      }
    } else {
      cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    }
    return;
  }

  if (pending_switch_target_.has_value()) {
    const PropertyTarget switch_target =
        *std::exchange(pending_switch_target_, std::nullopt);
    if (res == UI::ConfirmationDialog::Result::Confirmed) {
      pending_switch_after_commit_ = switch_target;
      submitCommit(ctx);
    } else if (res == UI::ConfirmationDialog::Result::ExtraAction) {
      openSwitchTarget(switch_target, ctx);
    }
    return;
  }

  const auto outcome = warning_queue_.handleDialogResult(res, dlg);
  if (outcome.kind == ValidationWarningQueue::OutcomeKind::AllConfirmed) {
    commitToMap(ctx);
  } else if (outcome.kind ==
             ValidationWarningQueue::OutcomeKind::JumpToConflict) {
    pending_switch_after_commit_.reset();
    if (outcome.conflict_pos.has_value() && ctx.on_jump_to_pos) {
      ctx.on_jump_to_pos(*outcome.conflict_pos);
    }
  } else if (outcome.kind == ValidationWarningQueue::OutcomeKind::Cancelled) {
    pending_switch_after_commit_.reset();
  }
}

void EntityPropertiesController::commitToMap(const ProcessContext &ctx) {
  const auto next_switch =
      std::exchange(pending_switch_after_commit_, std::nullopt);
  if (!open_ || !ctx.document || !ctx.history || !ctx.document->getMap()) {
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    return;
  }
  const auto out = model_.commitToMap(*ctx.document, *ctx.history,
                                      ctx.client_data, ctx.max_spawn_radius);
  if (ctx.show_notifications) {
    if (out.apply_result.target_missing) {
      showWarning("Target entity no longer exists on the map.", 2500);
    } else if (out.apply_result.applied) {
      showSuccess(out.success_message, 2000);
    }
  }
  if (next_switch.has_value()) {
    openSwitchTarget(*next_switch, ctx);
  } else {
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
  }
}

} // namespace MapEditor::Presentation
