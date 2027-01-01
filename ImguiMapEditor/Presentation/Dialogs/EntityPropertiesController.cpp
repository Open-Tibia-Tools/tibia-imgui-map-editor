#include "Presentation/Dialogs/EntityPropertiesController.h"

#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Services/AppSettings.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <format>
#include <utility>
#include <variant>

namespace MapEditor::Presentation {

using namespace Services::Properties;

namespace {

constexpr std::string_view kTargetMissingMsg =
    "Target entity no longer exists on the map.";

} // namespace

bool EntityPropertiesController::hasUnsavedChanges() const {
  return open_ && model_.hasUnsavedChanges(buildBoundModelContext());
}

bool EntityPropertiesController::openForTarget(const PropertyTarget &target,
                                               const OpenContext &ctx) {
  const Domain::ChunkedMap *map =
      (ctx.document && ctx.document->getMap()) ? ctx.document->getMap()
                                               : ctx.map;
  if (!ctx.window || !map || !target.isValid()) return false;
  cancel(ctx.window, ctx.find_item_dialog);
  if (!model_.loadTarget(target, *map, ctx.client_data, ctx.brushes)) {
    return false;
  }

  session_id_ = ctx.session_id;
  last_mutation_epoch_ = ctx.map_mutation_epoch;
  open_ = true;
  pending_window_focus_ = pending_external_conflict_ = switch_choice_pending_ =
      false;
  bound_ = BoundSessionRefs{
      .window = ctx.window,
      .find_item_dialog = ctx.find_item_dialog,
      .document = ctx.document,
      .history = ctx.history,
      .const_client_data = ctx.client_data,
      .brushes = ctx.brushes,
      .uniqueness_index = ctx.uniqueness_index,
      .show_notifications = ctx.show_notifications,
  };
  if (ctx.feedback) {
    feedback_sink_ = ctx.feedback;
  }
  teleport_pick_.reset();
  ctx.window->open();
  return true;
}

void EntityPropertiesController::cancel(
    UI::EntityPropertiesWindow *window,
    UI::Dialogs::FindItemDialog *find_item_dialog) {
  feedback_owner_.cancelPending();
  UI::EntityPropertiesWindow *target_win = window ? window : bound_.window;
  UI::Dialogs::FindItemDialog *target_find =
      find_item_dialog ? find_item_dialog : bound_.find_item_dialog;
  if (target_win) target_win->close();
  container_pick_.cancel(target_find);
  model_.reset();
  warning_queue_.clear();
  teleport_pick_.reset();
  pending_switch_after_commit_.reset();
  open_ = pending_window_focus_ = pending_external_conflict_ =
      switch_choice_pending_ = false;
  session_id_ = last_mutation_epoch_ = 0u;
  bound_ = {};
}

void EntityPropertiesController::cancelIfSession(
    SessionID session_id, UI::EntityPropertiesWindow *window,
    UI::Dialogs::FindItemDialog *find_item_dialog) {
  if ((open_ && session_id_ == session_id) ||
      container_pick_.hasDirectPickForSession(session_id)) {
    cancel(window, find_item_dialog);
  }
}

void EntityPropertiesController::bindSessionFromProcess(
    const ProcessContext &ctx) {
  const bool prev_warn_door = bound_.warn_duplicate_door_id;
  JumpToPositionCallback jump_cb =
      ctx.on_jump_to_pos ? ctx.on_jump_to_pos : bound_.on_jump_to_pos;
  bound_ = {
      .window = ctx.window ? ctx.window : bound_.window,
      .find_item_dialog =
          ctx.find_item_dialog ? ctx.find_item_dialog : bound_.find_item_dialog,
      .document = ctx.document ? ctx.document : bound_.document,
      .history = ctx.history ? ctx.history : bound_.history,
      .client_data = ctx.client_data ? ctx.client_data : bound_.client_data,
      .const_client_data =
          ctx.client_data ? ctx.client_data : bound_.const_client_data,
      .brushes = ctx.brushes ? ctx.brushes : bound_.brushes,
      .uniqueness_index =
          ctx.uniqueness_index ? ctx.uniqueness_index : bound_.uniqueness_index,
      .on_jump_to_pos = std::move(jump_cb),
      .max_spawn_radius = ctx.max_spawn_radius,
      .warn_duplicate_door_id =
          ctx.app_settings ? ctx.app_settings->warnDuplicateDoorId
                           : prev_warn_door,
      .show_notifications = ctx.show_notifications,
  };
  if (ctx.feedback) feedback_sink_ = ctx.feedback;
}

EntityPropertyEditModel::Context
EntityPropertiesController::buildModelContext(
    const ProcessContext &ctx) const noexcept {
  return {
      .map = ctx.document ? ctx.document->getMap() : nullptr,
      .client_data = ctx.client_data, .brushes = ctx.brushes,
      .validation_options =
          {.warn_duplicate_door_id =
               ctx.app_settings ? ctx.app_settings->warnDuplicateDoorId : true,
           .uniqueness_index = ctx.uniqueness_index},
      .max_spawn_radius = ctx.max_spawn_radius,
      .show_notifications = ctx.show_notifications,
  };
}

EntityPropertyEditModel::Context
EntityPropertiesController::buildBoundModelContext() const noexcept {
  const Domain::ChunkedMap *map =
      bound_.document ? bound_.document->getMap() : nullptr;
  return {
      .map = map,
      .client_data =
          bound_.client_data ? bound_.client_data : bound_.const_client_data,
      .brushes = bound_.brushes,
      .validation_options =
          {.warn_duplicate_door_id = bound_.warn_duplicate_door_id,
           .uniqueness_index = bound_.uniqueness_index},
      .max_spawn_radius = bound_.max_spawn_radius,
      .show_notifications = bound_.show_notifications,
  };
}

EntityPropertiesController::ProcessContext
EntityPropertiesController::buildBoundProcessContext() const {
  return {
      .window = bound_.window,
      .find_item_dialog = bound_.find_item_dialog, .document = bound_.document,
      .history = bound_.history, .client_data = bound_.client_data,
      .brushes = bound_.brushes, .uniqueness_index = bound_.uniqueness_index,
      .active_session_id = session_id_,
      .max_spawn_radius = bound_.max_spawn_radius,
      .on_jump_to_pos = bound_.on_jump_to_pos,
      .show_notifications = bound_.show_notifications,
      .feedback = effectiveFeedback(),
  };
}

bool EntityPropertiesController::syncWithMapEpoch(const ProcessContext &ctx) {
  const Domain::ChunkedMap *map = ctx.document ? ctx.document->getMap() : nullptr;
  if (!map) return false;
  const uint64_t cur_epoch = ctx.document->getMapMutationEpoch();
  if (cur_epoch == last_mutation_epoch_) return true;
  last_mutation_epoch_ = cur_epoch;

  if (!PropertyPlanner::isTargetAlive(*map, model_.getTarget())) {
    Core::UserFeedback::postStatusOrLog(
        effectiveFeedback(ctx.feedback),
        Core::UserFeedback::Severity::Warning, "Properties",
        std::string(kTargetMissingMsg), ctx.show_notifications);
    cancel(ctx.window, ctx.find_item_dialog);
    return false;
  }

  const auto &session = model_.getContainerSession();
  if (session.isOpen() && session.hasUnacknowledgedExternalDivergence(*map)) {
    if (!model_.hasUnsavedChanges(buildModelContext(ctx))) {
      model_.reloadContainerFromMap(*map, ctx.client_data, ctx.brushes);
    } else if (pending_external_conflict_) {
      return true;
    } else if (auto *sink = effectiveFeedback(ctx.feedback)) {
      feedback_owner_.cancelPending();
      warning_queue_.clear();
      pending_switch_after_commit_.reset();
      switch_choice_pending_ = false;
      pending_external_conflict_ = true;

      const auto tok = feedback_owner_.token();
      auto close_without_saving = [this, tok]() {
        if (!tok.isAlive()) return;
        pending_external_conflict_ = false;
        cancel(bound_.window, bound_.find_item_dialog);
      };

      Core::UserFeedback::ChoiceRequest req;
      req.severity = Core::UserFeedback::Severity::Warning;
      req.priority = Core::UserFeedback::ModalPriority::Front;
      req.title = "External Container Changes";
      req.message =
          "This container was modified on the map while open. "
          "Reload external changes, keep your edits and overwrite on "
          "save, or close without saving?";
      req.source = "Properties";
      req.scope_session_id =
          session_id_ != 0u ? std::optional<uint64_t>(session_id_) : std::nullopt;
      req.owner_token = tok;
      req.options.push_back(Core::UserFeedback::ChoiceOption{
          .label = "Reload External",
          .emphasis = Core::UserFeedback::ButtonEmphasis::PrimaryAccent,
          .on_selected =
              [this, tok]() {
                if (!tok.isAlive() || !open_) return;
                pending_external_conflict_ = false;
                const auto bctx = buildBoundProcessContext();
                if (bctx.document && bctx.document->getMap()) {
                  model_.reloadContainerFromMap(*bctx.document->getMap(),
                                                bctx.client_data, bctx.brushes);
                }
              },
      });
      req.options.push_back(Core::UserFeedback::ChoiceOption{
          .label = "Keep & Overwrite",
          .emphasis = Core::UserFeedback::ButtonEmphasis::SecondaryNeutral,
          .on_selected =
              [this, tok]() {
                if (!tok.isAlive() || !open_) return;
                pending_external_conflict_ = false;
                const auto bctx = buildBoundProcessContext();
                if (bctx.document && bctx.document->getMap()) {
                  model_.mutableContainerSession().acknowledgeExternalState(
                      *bctx.document->getMap());
                }
              },
      });
      req.options.push_back(Core::UserFeedback::ChoiceOption{
          .label = "Close Without Saving",
          .icon = ICON_FA_XMARK,
          .emphasis = Core::UserFeedback::ButtonEmphasis::SubtleDismiss,
          .on_selected = close_without_saving,
      });
      req.on_escape = close_without_saving;
      sink->requestChoice(std::move(req));
    } else {
      cancel(ctx.window, ctx.find_item_dialog);
      return false;
    }
    return true;
  }

  model_.syncLiveNonContainer(*map, ctx.client_data, ctx.brushes);
  return true;
}

void EntityPropertiesController::processFrame(const ProcessContext &ctx) {
  if (!ctx.read_only) {
    container_pick_.syncOpenState(open_, ctx.active_session_id,
                                  ctx.find_item_dialog);
  }
  if (!open_) {
    return;
  }
  if (!ctx.window || !ctx.document || !ctx.document->getMap() ||
      ctx.active_session_id != session_id_) {
    if (!ctx.read_only) {
      cancel(ctx.window, ctx.find_item_dialog);
    }
    return;
  }
  if (!ctx.read_only) {
    bindSessionFromProcess(ctx);
    if (std::exchange(pending_window_focus_, false)) ctx.window->requestFocus();
    if (!syncWithMapEpoch(ctx)) {
      return;
    }
  }

  const bool has_tp_provider =
      static_cast<bool>(ctx.teleport_preview_provider.acquire_game_preview) ||
      static_cast<bool>(ctx.teleport_preview_provider.acquire_minimap_preview);
  const bool unsaved = model_.hasUnsavedChanges(buildModelContext(ctx));
  UI::EntityPropertiesWindow::RenderContext win_ctx{
      .client_data = ctx.client_data, .sprite_manager = ctx.sprite_manager,
      .brushes = ctx.brushes, .brush_controller = ctx.brush_controller,
      .technical_items = ctx.technical_items, .app_settings = ctx.app_settings,
      .teleport_preview_provider =
          has_tp_provider ? &ctx.teleport_preview_provider : nullptr,
      .max_spawn_radius = ctx.max_spawn_radius,
      .teleport_picking_active = isPickingTeleportDestination(),
      .suppress_escape_close =
          ctx.read_only || teleport_pick_.consumeSuppressEscape(),
      .use_large_container_icons =
          ctx.app_settings ? ctx.app_settings->useLargeContainerIcons : true,
      .modal_popup_open = ctx.read_only || hasPendingWarning() ||
                          pending_external_conflict_ || switch_choice_pending_,
      .has_unsaved_changes = unsaved,
  };
  model_.populateRenderContext(*ctx.document->getMap(), win_ctx);

  const auto action = ctx.window->render(win_ctx);
  if (!ctx.read_only && action.hasAction()) {
    handleWindowAction(action, ctx);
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
    cancel(ctx.window, ctx.find_item_dialog);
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
        ctx.show_notifications, ctx.feedback};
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
    const ProcessContext &ctx) {
  const auto outcome = container_pick_.handleResult(
      result, open_,
      {&model_.mutableContainerSession(), ctx.client_data,
       ctx.show_notifications, ctx.feedback},
      {ctx.document, ctx.history, ctx.active_session_id,
       ctx.show_notifications, ctx.feedback});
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
  if (!open_ || !ctx.document || !ctx.document->getMap()) {
    return;
  }
  if (ctx.active_session_id == session_id_) {
    bindSessionFromProcess(ctx);
  }
  if (ctx.uniqueness_index) {
    ctx.uniqueness_index->ensureBuilt(*ctx.document->getMap());
  }
  teleport_pick_.stop();
  warning_queue_.clear();

  const auto val_outcome = model_.validateForCommit(buildModelContext(ctx));
  if (val_outcome.target_missing) {
    Core::UserFeedback::postStatusOrLog(
        effectiveFeedback(ctx.feedback),
        Core::UserFeedback::Severity::Warning, "Properties",
        std::string(kTargetMissingMsg), ctx.show_notifications);
    cancel(ctx.window, ctx.find_item_dialog);
    return;
  }
  if (val_outcome.has_errors) {
    pending_switch_after_commit_.reset();
    return;
  }

  if (model_.getValidation().hasConfirmations()) {
    Core::UserFeedback::IFeedbackSink *sink = effectiveFeedback(ctx.feedback);
    if (!sink) {
      pending_switch_after_commit_.reset();
      return;
    }
    const Core::ScopedOwnerToken tok = feedback_owner_.token();
    const bool has_warnings = warning_queue_.enqueueWarnings(
        model_.getValidation(),
        ValidationWarningQueue::EnqueueContext{
            .feedback = sink,
            .source = "Properties",
            .scope_session_id = session_id_ != 0u
                                    ? std::optional<uint64_t>(session_id_)
                                    : std::nullopt,
            .on_outcome =
                [this, tok](const ValidationWarningQueue::Outcome &outcome) {
                  if (!tok.isAlive()) return;
                  handleValidationWarningOutcome(outcome);
                },
        });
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
  if (switch_choice_pending_) {
    return;
  }
  auto *sink = effectiveFeedback(ctx.feedback);
  if (!sink) {
    return;
  }
  bindSessionFromProcess(ctx);
  switch_choice_pending_ = true;

  const auto tok = feedback_owner_.token();
  auto on_cancel = [this, tok]() {
    if (!tok.isAlive()) return;
    switch_choice_pending_ = false;
  };

  Core::UserFeedback::ChoiceRequest req;
  req.severity = Core::UserFeedback::Severity::Warning;
  req.priority = Core::UserFeedback::ModalPriority::Front;
  req.title = "Unsaved Changes";
  req.message = std::format(
      "{} has unsaved changes.\n\nApply changes before opening {}?",
      model_.displayEntityLabel(),
      EntityPropertyEditModel::labelForKind(next.kind));
  req.source = "Properties";
  req.scope_session_id =
      session_id_ != 0u ? std::optional<uint64_t>(session_id_) : std::nullopt;
  req.owner_token = tok;
  req.options.push_back(Core::UserFeedback::ChoiceOption{
      .label = "Apply",
      .icon = ICON_FA_FLOPPY_DISK,
      .emphasis = Core::UserFeedback::ButtonEmphasis::PrimaryAccent,
      .on_selected =
          [this, tok, next]() {
            if (!tok.isAlive() || !open_) return;
            switch_choice_pending_ = false;
            pending_switch_after_commit_ = next;
            submitCommit(buildBoundProcessContext());
          },
  });
  req.options.push_back(Core::UserFeedback::ChoiceOption{
      .label = "Discard",
      .icon = ICON_FA_TRASH,
      .emphasis = Core::UserFeedback::ButtonEmphasis::SecondaryNeutral,
      .on_selected =
          [this, tok, next]() {
            if (!tok.isAlive() || !open_) return;
            switch_choice_pending_ = false;
            openSwitchTarget(next, buildBoundProcessContext());
          },
  });
  req.options.push_back(Core::UserFeedback::ChoiceOption{
      .label = "Cancel",
      .icon = ICON_FA_XMARK,
      .emphasis = Core::UserFeedback::ButtonEmphasis::SubtleDismiss,
      .on_selected = on_cancel,
  });
  req.on_escape = on_cancel;
  sink->requestChoice(std::move(req));
}

void EntityPropertiesController::openSwitchTarget(const PropertyTarget &next,
                                                  const ProcessContext &ctx) {
  if (!ctx.document || !ctx.document->getMap() || !ctx.window) {
    cancel(ctx.window, ctx.find_item_dialog);
    return;
  }
  const OpenContext open_ctx{
      .window = ctx.window,
      .find_item_dialog = ctx.find_item_dialog, .map = ctx.document->getMap(),
      .client_data = ctx.client_data, .brushes = ctx.brushes,
      .uniqueness_index = ctx.uniqueness_index, .session_id = session_id_,
      .map_mutation_epoch = ctx.document->getMapMutationEpoch(),
      .show_notifications = ctx.show_notifications,
      .document = ctx.document, .history = ctx.history,
      .feedback = effectiveFeedback(ctx.feedback),
  };
  if (!openForTarget(next, open_ctx)) {
    Core::UserFeedback::postStatusOrLog(
        effectiveFeedback(ctx.feedback),
        Core::UserFeedback::Severity::Warning, "Properties",
        std::string(kTargetMissingMsg), ctx.show_notifications);
    cancel(ctx.window, ctx.find_item_dialog);
  }
}

void EntityPropertiesController::handleValidationWarningOutcome(
    const ValidationWarningQueue::Outcome &outcome) {
  if (!open_) {
    return;
  }
  if (outcome.kind == ValidationWarningQueue::OutcomeKind::AllConfirmed) {
    commitToMap(buildBoundProcessContext());
  } else if (outcome.kind ==
             ValidationWarningQueue::OutcomeKind::JumpToConflict) {
    pending_switch_after_commit_.reset();
    if (outcome.conflict_pos.has_value() && bound_.on_jump_to_pos) {
      bound_.on_jump_to_pos(*outcome.conflict_pos);
    }
  } else if (outcome.kind == ValidationWarningQueue::OutcomeKind::Cancelled) {
    pending_switch_after_commit_.reset();
  }
}

void EntityPropertiesController::commitToMap(const ProcessContext &ctx) {
  const auto next_switch =
      std::exchange(pending_switch_after_commit_, std::nullopt);
  if (!open_ || !ctx.document || !ctx.history || !ctx.document->getMap()) {
    cancel(ctx.window, ctx.find_item_dialog);
    return;
  }
  const auto out = model_.commitToMap(*ctx.document, *ctx.history,
                                      ctx.client_data, ctx.max_spawn_radius);
  if (out.apply_result.target_missing) {
    Core::UserFeedback::postStatusOrLog(
        effectiveFeedback(ctx.feedback),
        Core::UserFeedback::Severity::Warning, "Properties",
        std::string(kTargetMissingMsg), ctx.show_notifications);
  } else if (out.apply_result.applied) {
    Core::UserFeedback::postStatusOrLog(
        effectiveFeedback(ctx.feedback),
        Core::UserFeedback::Severity::Success, "Properties",
        out.success_message, ctx.show_notifications);
  }
  if (next_switch.has_value()) {
    openSwitchTarget(*next_switch, ctx);
  } else {
    cancel(ctx.window, ctx.find_item_dialog);
  }
}

} // namespace MapEditor::Presentation
