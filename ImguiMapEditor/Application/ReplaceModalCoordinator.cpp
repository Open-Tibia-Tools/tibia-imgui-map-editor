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
using Core::UserFeedback::Severity;

void ReplaceModalCoordinator::bind(const Refs &refs) { refs_ = refs; }

void ReplaceModalCoordinator::openSaveAs(Controllers::SessionID sid,
                                         std::string_view initial_name) {
  pending_save_as_session_id_ = sid;
  if (refs_.rule_name_dialog) {
    refs_.rule_name_dialog->openSaveAs(initial_name);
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

void ReplaceModalCoordinator::requestClearAllRules(Controllers::SessionID sid) {
  if (refs_.controller && sid != 0u) {
    (void)refs_.controller->clearAllRules(sid);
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
  (void)refs_.controller->loadRuleSet(sid, rule_name);
}

bool ReplaceModalCoordinator::requestOpenForSelectedItems(
    Controllers::SessionID sid) {
  if (!refs_.controller) {
    return false;
  }
  refs_.controller->openForSelectedItems(sid);
  return true;
}

void ReplaceModalCoordinator::requestClose(Controllers::SessionID sid) {
  closeReplaceWindow(sid);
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
      pending_save_as_session_id_ = 0u;
      if (target_sid != 0u) {
        (void)ctrl->saveRuleSetAs(target_sid, res.new_name);
      }
    } else if (res.mode == UI::Dialogs::RuleNameDialog::Mode::Rename) {
      (void)ctrl->renameRuleSet(res.old_name, res.new_name);
    }
  } else if (res.status == UI::Dialogs::RuleNameDialog::Status::Cancelled) {
    pending_save_as_session_id_ = 0u;
  }
}

bool ReplaceModalCoordinator::hasPendingForSession(
    Controllers::SessionID sid) const noexcept {
  return pending_execute_confirm_session_id_ == sid ||
         pending_confirm_session_id_ == sid ||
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
  pending_save_as_session_id_ = 0u;

  if (refs_.rule_name_dialog) {
    refs_.rule_name_dialog->reset();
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
