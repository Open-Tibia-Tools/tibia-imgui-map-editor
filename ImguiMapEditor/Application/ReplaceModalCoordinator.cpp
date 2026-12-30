#include "Application/ReplaceModalCoordinator.h"

#include "Core/Feedback/FeedbackHelpers.h"
#include "UI/Dialogs/Replace/OklabTuningDialog.h"
#include "UI/Dialogs/Replace/ReplaceDialog.h"
#include "UI/Dialogs/Replace/RuleNameDialog.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <format>
#include <optional>
#include <utility>

namespace MapEditor {

using Core::UserFeedback::ButtonEmphasis;
using Core::UserFeedback::ConfirmChoiceSpec;
using Core::UserFeedback::ModalPriority;
using Core::UserFeedback::Severity;
using Core::UserFeedback::UnsavedDraftChoiceSpec;

void ReplaceModalCoordinator::bind(const Refs &refs) { refs_ = refs; }

void ReplaceModalCoordinator::openSaveAs(Controllers::SessionID sid,
                                         std::string_view initial_name) {
  openSaveAsWithContinuation(sid, initial_name, PendingAfterUnsaved::None, {});
}

void ReplaceModalCoordinator::openSaveAsWithContinuation(
    Controllers::SessionID sid, std::string_view initial_name,
    PendingAfterUnsaved continuation, std::string load_rule_name) {
  auto prev_cb = std::exchange(pending_save_as_callback_, nullptr);
  pending_save_as_session_id_ = sid;
  pending_after_save_as_ = continuation;
  pending_save_as_load_name_ = std::move(load_rule_name);
  if (refs_.rule_name_dialog) {
    refs_.rule_name_dialog->openSaveAs(initial_name);
  }
  if (prev_cb) {
    prev_cb(false);
  }
}

void ReplaceModalCoordinator::openRename(std::string_view existing_name) {
  if (refs_.rule_name_dialog) {
    refs_.rule_name_dialog->openRename(existing_name);
  }
}

void ReplaceModalCoordinator::confirmExecuteReplace(Controllers::SessionID sid,
                                                    std::string title,
                                                    std::string message) {
  if (!refs_.feedback_sink) {
    return;
  }
  execute_confirm_owner_.cancelPending();
  pending_execute_confirm_session_id_ = sid;

  Core::UserFeedback::requestConfirmChoice(
      *refs_.feedback_sink,
      ConfirmChoiceSpec{
          .severity = Severity::Warning,
          .title = std::move(title),
          .message = std::move(message),
          .source = "Replace",
          .scope_session_id =
              sid != 0u ? std::optional<uint64_t>(sid) : std::nullopt,
          .owner_token = execute_confirm_owner_.token(),
          .confirm_label = "Execute Replace",
          .confirm_icon = ICON_FA_PLAY,
          .confirm_emphasis = ButtonEmphasis::PrimaryAccent,
          .on_confirm =
              [this]() {
                pending_execute_confirm_session_id_ = 0u;
                if (refs_.controller) {
                  (void)refs_.controller->confirmPendingExecute();
                }
              },
          .cancel_icon = ICON_FA_XMARK,
          .on_cancel =
              [this]() {
                pending_execute_confirm_session_id_ = 0u;
                if (refs_.controller) {
                  refs_.controller->dismissPendingExecute();
                }
              },
      });
}

void ReplaceModalCoordinator::confirmDeleteRuleSet(Controllers::SessionID sid,
                                                   std::string name) {
  if (name.empty() || !refs_.feedback_sink) {
    return;
  }
  pending_confirm_session_id_ = sid;
  Core::UserFeedback::requestConfirmChoice(
      *refs_.feedback_sink,
      ConfirmChoiceSpec{
          .severity = Severity::Warning,
          .title = "Delete Rule Set",
          .message =
              std::format("Permanently delete saved rule set '{}'?", name),
          .source = "Replace",
          .scope_session_id =
              sid != 0u ? std::optional<uint64_t>(sid) : std::nullopt,
          .owner_token = modal_owner_.token(),
          .confirm_label = "Delete",
          .confirm_icon = ICON_FA_TRASH,
          .confirm_emphasis = ButtonEmphasis::DestructiveAccent,
          .on_confirm =
              [this, del_name = std::move(name)]() {
                pending_confirm_session_id_ = 0u;
                if (refs_.controller && !del_name.empty()) {
                  (void)refs_.controller->deleteRuleSet(del_name);
                }
              },
          .cancel_icon = ICON_FA_XMARK,
          .on_cancel = [this]() { pending_confirm_session_id_ = 0u; },
      });
}

void ReplaceModalCoordinator::confirmClearAllRules(Controllers::SessionID sid,
                                                   size_t rule_count) {
  if (rule_count == 0u || !refs_.feedback_sink) {
    return;
  }
  pending_confirm_session_id_ = sid;
  Core::UserFeedback::requestConfirmChoice(
      *refs_.feedback_sink,
      ConfirmChoiceSpec{
          .severity = Severity::Warning,
          .title = "Clear All Rules",
          .message = std::format(
              "Remove all {} rule(s) from the current builder?", rule_count),
          .source = "Replace",
          .scope_session_id =
              sid != 0u ? std::optional<uint64_t>(sid) : std::nullopt,
          .owner_token = modal_owner_.token(),
          .confirm_label = "Clear All",
          .confirm_icon = ICON_FA_TRASH,
          .confirm_emphasis = ButtonEmphasis::DestructiveAccent,
          .on_confirm =
              [this, sid]() {
                pending_confirm_session_id_ = 0u;
                if (refs_.controller && sid != 0u) {
                  (void)refs_.controller->clearAllRules(sid);
                }
              },
          .cancel_icon = ICON_FA_XMARK,
          .on_cancel = [this]() { pending_confirm_session_id_ = 0u; },
      });
}

void ReplaceModalCoordinator::requestUnsavedRulesChoice(
    Controllers::SessionID sid, PendingAfterUnsaved continuation,
    std::string load_rule_name, std::string detail_line) {
  if (!refs_.feedback_sink) {
    executeContinuation(sid, continuation, load_rule_name);
    return;
  }
  pending_unsaved_session_id_ = sid;
  Core::UserFeedback::requestUnsavedDraftChoice(
      *refs_.feedback_sink,
      UnsavedDraftChoiceSpec{
          .title = "Unsaved Rules",
          .message =
              detail_line.empty()
                  ? std::string(
                        "You have unsaved changes to your replacement rules.")
                  : std::format(
                        "You have unsaved changes to your replacement "
                        "rules.\n\n{}",
                        detail_line),
          .source = "Replace",
          .scope_session_id =
              sid != 0u ? std::optional<uint64_t>(sid) : std::nullopt,
          .owner_token = modal_owner_.token(),
          .save_label = "Save",
          .save_icon = ICON_FA_FLOPPY_DISK,
          .on_save =
              [this, sid, continuation, load_rule_name]() mutable {
                pending_unsaved_session_id_ = 0u;
                if (!refs_.controller || sid == 0u) {
                  return;
                }
                const auto *st = refs_.controller->findSessionState(sid);
                if (st && !st->active_rule_set_name.empty()) {
                  if (refs_.controller->saveActiveRuleSet(sid)) {
                    executeContinuation(sid, continuation, load_rule_name);
                  }
                } else {
                  openSaveAsWithContinuation(sid, {}, continuation,
                                             std::move(load_rule_name));
                }
              },
          .discard_label = "Discard",
          .discard_icon = ICON_FA_TRASH,
          .on_discard =
              [this, sid, continuation, load_rule_name]() {
                pending_unsaved_session_id_ = 0u;
                if (continuation == PendingAfterUnsaved::CloseWindow) {
                  discardDirtyRulesForSession(sid);
                } else {
                  executeContinuation(sid, continuation, load_rule_name);
                }
              },
          .cancel_icon = ICON_FA_XMARK,
          .on_cancel = [this]() { pending_unsaved_session_id_ = 0u; },
      });
}

void ReplaceModalCoordinator::confirmUnsavedClose(Controllers::SessionID sid) {
  requestUnsavedRulesChoice(sid, PendingAfterUnsaved::CloseWindow, {},
                            "Save them before closing?");
}

void ReplaceModalCoordinator::confirmUnsavedBeforeLoad(
    Controllers::SessionID sid, std::string rule_name) {
  if (rule_name.empty()) {
    return;
  }
  const std::string detail =
      std::format("Save them before loading '{}'?", rule_name);
  requestUnsavedRulesChoice(sid, PendingAfterUnsaved::LoadRuleSet,
                            std::move(rule_name), detail);
}

void ReplaceModalCoordinator::confirmUnsavedBeforeReplaceSelected(
    Controllers::SessionID sid) {
  requestUnsavedRulesChoice(
      sid, PendingAfterUnsaved::OpenForSelectedItems, {},
      "Save them before replacing your rules with selected items?");
}

void ReplaceModalCoordinator::requestClearAllRules(Controllers::SessionID sid) {
  if (!refs_.controller) {
    return;
  }
  if (const auto *st = refs_.controller->findSessionState(sid)) {
    confirmClearAllRules(sid, st->rule_model.getRuleCount());
  }
}

void ReplaceModalCoordinator::requestSaveActiveRuleSet(
    Controllers::SessionID sid) {
  if (!refs_.controller) {
    return;
  }
  const auto *st = refs_.controller->findSessionState(sid);
  if (!st || st->active_rule_set_name.empty()) {
    openSaveAs(sid, {});
  } else {
    (void)refs_.controller->saveActiveRuleSet(sid);
  }
}

void ReplaceModalCoordinator::requestSaveRuleSetAs(Controllers::SessionID sid) {
  if (!refs_.controller) {
    return;
  }
  const auto *st = refs_.controller->findSessionState(sid);
  openSaveAs(sid, st ? std::string_view(st->active_rule_set_name)
                     : std::string_view{});
}

void ReplaceModalCoordinator::requestLoadRuleSet(Controllers::SessionID sid,
                                                 std::string rule_name) {
  if (!refs_.controller || rule_name.empty()) {
    return;
  }
  const auto *st = refs_.controller->findSessionState(sid);
  if (st && st->rules_dirty) {
    confirmUnsavedBeforeLoad(sid, std::move(rule_name));
  } else {
    (void)refs_.controller->loadRuleSet(sid, rule_name);
  }
}

bool ReplaceModalCoordinator::requestOpenForSelectedItems(
    Controllers::SessionID sid) {
  if (!refs_.controller) {
    return false;
  }
  const auto *st = refs_.controller->findSessionState(sid);
  if (st && st->rules_dirty) {
    confirmUnsavedBeforeReplaceSelected(sid);
    return false;
  }
  refs_.controller->openForSelectedItems(sid);
  return true;
}

void ReplaceModalCoordinator::requestClose(Controllers::SessionID sid) {
  if (!refs_.controller) {
    closeReplaceWindow(sid);
    return;
  }
  const auto *st = refs_.controller->findSessionState(sid);
  if (st && st->rules_dirty) {
    confirmUnsavedClose(sid);
  } else {
    closeReplaceWindow(sid);
  }
}

void ReplaceModalCoordinator::openSaveAsForCallback(
    Controllers::SessionID sid, std::function<void(bool saved)> on_done) {
  auto prev_cb = std::exchange(pending_save_as_callback_, nullptr);
  if (!refs_.rule_name_dialog) {
    if (prev_cb) prev_cb(false);
    if (on_done) on_done(false);
    return;
  }
  pending_save_as_session_id_ = sid;
  pending_after_save_as_ = PendingAfterUnsaved::None;
  pending_save_as_load_name_.clear();
  pending_save_as_callback_ = std::move(on_done);
  refs_.rule_name_dialog->openSaveAs({});
  if (prev_cb) {
    prev_cb(false);
  }
}

void ReplaceModalCoordinator::saveDirtySessions(
    std::vector<Controllers::SessionID> sids,
    std::function<void(bool saved)> on_done) {
  saveDirtySessionsFrom(std::move(sids), 0u, std::move(on_done));
}

void ReplaceModalCoordinator::saveDirtySessionsFrom(
    std::vector<Controllers::SessionID> sids, size_t index,
    std::function<void(bool saved)> on_done) {
  auto *ctrl = refs_.controller;
  if (!ctrl) {
    if (on_done) on_done(true);
    return;
  }
  for (size_t i = index; i < sids.size(); ++i) {
    const Controllers::SessionID sid = sids[i];
    const auto *st = ctrl->findSessionState(sid);
    if (!st || !st->rules_dirty) {
      continue;
    }
    if (!st->active_rule_set_name.empty()) {
      if (!ctrl->saveActiveRuleSet(sid)) {
        if (on_done) on_done(false);
        return;
      }
      closeReplaceWindow(sid);
      continue;
    }
    if (!refs_.rule_name_dialog) {
      if (on_done) on_done(false);
      return;
    }
    openSaveAsForCallback(
        sid, [this, sids = std::move(sids), i,
              on_done = std::move(on_done)](bool saved) mutable {
          if (!saved) {
            if (on_done) on_done(false);
            return;
          }
          closeReplaceWindow(sids[i]);
          saveDirtySessionsFrom(std::move(sids), i + 1u, std::move(on_done));
        });
    return;
  }
  if (on_done) on_done(true);
}

void ReplaceModalCoordinator::discardDirtyRulesForSession(
    Controllers::SessionID sid) {
  auto *ctrl = refs_.controller;
  if (!ctrl || sid == 0u) {
    closeReplaceWindow(sid);
    return;
  }
  const auto *st = ctrl->findSessionState(sid);
  if (!st) {
    closeReplaceWindow(sid);
    return;
  }
  const std::string saved_name = st->active_rule_set_name;
  if (!saved_name.empty() && ctrl->findRuleSet(saved_name) != nullptr) {
    (void)ctrl->loadRuleSet(sid, saved_name);
    closeReplaceWindow(sid);
  } else {
    ctrl->resetRulesToEmpty(sid);
    closeReplaceWindow(sid);
  }
}

void ReplaceModalCoordinator::render(Controllers::SessionID active_sid) {
  auto *ctrl = refs_.controller;
  if (!ctrl || !refs_.rule_name_dialog) {
    return;
  }

  const auto res = refs_.rule_name_dialog->render(
      [ctrl](std::string_view cand, std::optional<std::string_view> ignore) {
        return ctrl->validateRuleSetName(cand, ignore);
      });
  if (res.status == UI::Dialogs::RuleNameDialog::Status::Confirmed) {
    if (res.mode == UI::Dialogs::RuleNameDialog::Mode::SaveAs) {
      const auto target_sid = pending_save_as_session_id_ != 0u
                                  ? pending_save_as_session_id_
                                  : active_sid;
      const auto continuation = pending_after_save_as_;
      std::string load_name = std::move(pending_save_as_load_name_);
      auto save_as_cb = std::exchange(pending_save_as_callback_, nullptr);
      pending_save_as_session_id_ = 0u;
      pending_after_save_as_ = PendingAfterUnsaved::None;
      pending_save_as_load_name_.clear();

      bool saved_ok = false;
      if (target_sid != 0u) {
        const auto wr = ctrl->saveRuleSetAs(target_sid, res.new_name);
        saved_ok = wr.ok;
        if (wr.ok && continuation != PendingAfterUnsaved::None) {
          executeContinuation(target_sid, continuation, load_name);
        }
      }
      if (save_as_cb) {
        save_as_cb(saved_ok);
      }
    } else if (res.mode == UI::Dialogs::RuleNameDialog::Mode::Rename) {
      (void)ctrl->renameRuleSet(res.old_name, res.new_name);
    }
  } else if (res.status == UI::Dialogs::RuleNameDialog::Status::Cancelled) {
    auto save_as_cb = std::exchange(pending_save_as_callback_, nullptr);
    pending_save_as_session_id_ = 0u;
    pending_after_save_as_ = PendingAfterUnsaved::None;
    pending_save_as_load_name_.clear();
    if (save_as_cb) {
      save_as_cb(false);
    }
  }
}

bool ReplaceModalCoordinator::hasPendingForSession(
    Controllers::SessionID sid) const noexcept {
  return pending_execute_confirm_session_id_ == sid ||
         pending_confirm_session_id_ == sid ||
         pending_unsaved_session_id_ == sid ||
         pending_save_as_session_id_ == sid;
}

void ReplaceModalCoordinator::dismissStaleExecuteConfirm(
    Controllers::SessionID sid) noexcept {
  if (sid == 0u || pending_execute_confirm_session_id_ != sid) {
    return;
  }
  pending_execute_confirm_session_id_ = 0u;
  execute_confirm_owner_.cancelPending();
}

void ReplaceModalCoordinator::reset() {
  execute_confirm_owner_.cancelPending();
  modal_owner_.cancelPending();
  pending_execute_confirm_session_id_ = 0u;
  pending_confirm_session_id_ = 0u;
  pending_unsaved_session_id_ = 0u;
  pending_save_as_session_id_ = 0u;
  pending_after_save_as_ = PendingAfterUnsaved::None;
  pending_save_as_load_name_.clear();
  auto save_as_cb = std::exchange(pending_save_as_callback_, nullptr);

  if (refs_.rule_name_dialog) {
    refs_.rule_name_dialog->reset();
  }
  if (save_as_cb) {
    save_as_cb(false);
  }
}

void ReplaceModalCoordinator::executeContinuation(
    Controllers::SessionID sid, PendingAfterUnsaved continuation,
    std::string_view load_rule_name) {
  switch (continuation) {
  case PendingAfterUnsaved::None:
    break;
  case PendingAfterUnsaved::CloseWindow:
    closeReplaceWindow(sid);
    break;
  case PendingAfterUnsaved::LoadRuleSet:
    if (refs_.controller && sid != 0u && !load_rule_name.empty()) {
      (void)refs_.controller->loadRuleSet(sid, load_rule_name);
    }
    break;
  case PendingAfterUnsaved::OpenForSelectedItems:
    if (refs_.controller && sid != 0u) {
      refs_.controller->openForSelectedItems(sid);
      if (refs_.replace_dialog) {
        refs_.replace_dialog->open();
        refs_.replace_dialog->raise();
      }
    }
    break;
  }
}

void ReplaceModalCoordinator::closeReplaceWindow(Controllers::SessionID sid) {
  if (refs_.controller && sid != 0u) {
    refs_.controller->close(sid);
  }
  if (refs_.replace_dialog) {
    refs_.replace_dialog->close();
  }
  if (refs_.oklab_tuning_dialog) {
    refs_.oklab_tuning_dialog->close();
  }
}

} // namespace MapEditor
