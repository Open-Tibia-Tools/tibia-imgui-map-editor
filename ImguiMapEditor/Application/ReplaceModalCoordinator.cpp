#include "Application/ReplaceModalCoordinator.h"

#include "Domain/ItemDefinitionStore.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Replace/OklabTuningDialog.h"
#include "UI/Dialogs/Replace/ReplaceDialog.h"
#include "UI/Dialogs/Replace/RuleChanceDialog.h"
#include "UI/Dialogs/Replace/RuleNameDialog.h"
#include "UI/Dialogs/UnsavedChangesModal.h"

#include <format>
#include <optional>
#include <utility>

namespace MapEditor {

void ReplaceModalCoordinator::bind(const Refs &refs) {
  refs_ = refs;
  if (refs_.replace_unsaved_rules) {
    refs_.replace_unsaved_rules->setPopupId("###ReplaceUnsavedRulesModal");
  }
}

void ReplaceModalCoordinator::openChanceEditor(
    size_t row, const Domain::Replace::RuleGroup &rule) {
  if (refs_.rule_chance_dialog) {
    refs_.rule_chance_dialog->open(row, rule);
  }
}

void ReplaceModalCoordinator::openSaveAs(std::string_view initial_name,
                                         bool close_dialog_on_save) {
  pending_close_after_save_as_ = close_dialog_on_save;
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
  if (!refs_.replace_confirm) {
    return;
  }
  pending_confirm_kind_ = PendingConfirmKind::ExecuteReplace;
  pending_confirm_session_id_ = sid;
  pending_delete_rule_set_name_.clear();
  refs_.replace_confirm->show(std::move(title), std::move(message),
                              "Execute Replace", false);
}

void ReplaceModalCoordinator::confirmDeleteRuleSet(Controllers::SessionID sid,
                                                   std::string name) {
  if (name.empty() || !refs_.replace_confirm) {
    return;
  }
  pending_confirm_kind_ = PendingConfirmKind::DeleteRuleSet;
  pending_confirm_session_id_ = sid;
  pending_delete_rule_set_name_ = std::move(name);
  refs_.replace_confirm->show(
      "Delete Rule Set",
      std::format("Permanently delete saved rule set '{}'?",
                  pending_delete_rule_set_name_),
      "Delete", true);
}

void ReplaceModalCoordinator::confirmClearAllRules(Controllers::SessionID sid,
                                                   size_t rule_count) {
  if (rule_count == 0u || !refs_.replace_confirm) {
    return;
  }
  pending_confirm_kind_ = PendingConfirmKind::ClearAllRules;
  pending_confirm_session_id_ = sid;
  pending_delete_rule_set_name_.clear();
  refs_.replace_confirm->show(
      "Clear All Rules",
      std::format("Remove all {} rule(s) from the current builder?",
                  rule_count),
      "Clear All", true);
}

void ReplaceModalCoordinator::confirmUnsavedClose(Controllers::SessionID sid) {
  if (!refs_.replace_unsaved_rules) {
    closeReplaceWindow(sid);
    return;
  }
  pending_unsaved_session_id_ = sid;
  refs_.replace_unsaved_rules->showCustom(
      "Unsaved rules", "You have unsaved changes to your replacement rules.",
      "Save them before closing?");
}

void ReplaceModalCoordinator::render(
    Controllers::SessionID active_sid,
    const Domain::ItemDefinitionStore *item_store,
    Services::SpriteManager *sprite_manager) {
  auto *ctrl = refs_.controller;
  if (!ctrl) {
    return;
  }

  if (refs_.rule_chance_dialog) {
    const auto res =
        refs_.rule_chance_dialog->render(item_store, sprite_manager);
    if (res.status == UI::Dialogs::RuleChanceDialog::Status::Applied &&
        active_sid != 0u) {
      if (ctrl->getRuleModelMut(active_sid)
              .setTargetProbabilities(res.row, res.probabilities)) {
        ctrl->notifyRulesMutated(active_sid);
      }
    }
  }

  if (refs_.rule_name_dialog) {
    const auto res = refs_.rule_name_dialog->render(
        [ctrl](std::string_view cand, std::optional<std::string_view> ignore) {
          return ctrl->validateRuleSetName(cand, ignore);
        });
    if (res.status == UI::Dialogs::RuleNameDialog::Status::Confirmed) {
      if (res.mode == UI::Dialogs::RuleNameDialog::Mode::SaveAs &&
          active_sid != 0u) {
        const auto wr = ctrl->saveRuleSetAs(active_sid, res.new_name);
        if (wr.ok && pending_close_after_save_as_) {
          pending_close_after_save_as_ = false;
          closeReplaceWindow(active_sid);
        }
      } else if (res.mode == UI::Dialogs::RuleNameDialog::Mode::Rename) {
        (void)ctrl->renameRuleSet(res.old_name, res.new_name);
      }
    } else if (res.status == UI::Dialogs::RuleNameDialog::Status::Cancelled) {
      pending_close_after_save_as_ = false;
    }
  }

  if (refs_.replace_confirm) {
    const auto res = refs_.replace_confirm->render();
    if (res == UI::ConfirmationDialog::Result::Confirmed) {
      const auto kind = pending_confirm_kind_;
      const auto target_sid = pending_confirm_session_id_;
      std::string del_name = std::move(pending_delete_rule_set_name_);
      pending_confirm_kind_ = PendingConfirmKind::None;
      pending_confirm_session_id_ = 0u;
      pending_delete_rule_set_name_.clear();

      if (kind == PendingConfirmKind::ExecuteReplace) {
        (void)ctrl->confirmPendingExecute();
      } else if (kind == PendingConfirmKind::DeleteRuleSet &&
                 !del_name.empty()) {
        (void)ctrl->deleteRuleSet(del_name);
      } else if (kind == PendingConfirmKind::ClearAllRules &&
                 target_sid != 0u) {
        ctrl->getRuleModelMut(target_sid).clear();
        ctrl->notifyRulesMutated(target_sid);
      }
    } else if (res == UI::ConfirmationDialog::Result::Cancelled) {
      if (pending_confirm_kind_ == PendingConfirmKind::ExecuteReplace) {
        ctrl->dismissPendingExecute();
      }
      pending_confirm_kind_ = PendingConfirmKind::None;
      pending_confirm_session_id_ = 0u;
      pending_delete_rule_set_name_.clear();
    }
  }

  if (refs_.replace_unsaved_rules) {
    const auto res = refs_.replace_unsaved_rules->render();
    if (res == UI::UnsavedChangesModal::Result::Save) {
      const auto target_sid = pending_unsaved_session_id_;
      pending_unsaved_session_id_ = 0u;
      if (target_sid != 0u) {
        const auto *st = ctrl->findSessionState(target_sid);
        if (st && !st->active_rule_set_name.empty()) {
          if (ctrl->saveActiveRuleSet(target_sid)) {
            closeReplaceWindow(target_sid);
          }
        } else {
          openSaveAs({}, true);
        }
      }
    } else if (res == UI::UnsavedChangesModal::Result::Discard) {
      const auto target_sid = pending_unsaved_session_id_;
      pending_unsaved_session_id_ = 0u;
      closeReplaceWindow(target_sid);
    } else if (res == UI::UnsavedChangesModal::Result::Cancel) {
      pending_unsaved_session_id_ = 0u;
    }
  }
}

bool ReplaceModalCoordinator::hasPendingForSession(
    Controllers::SessionID sid) const noexcept {
  return pending_confirm_session_id_ == sid ||
         pending_unsaved_session_id_ == sid;
}

void ReplaceModalCoordinator::reset() noexcept {
  pending_confirm_kind_ = PendingConfirmKind::None;
  pending_confirm_session_id_ = 0u;
  pending_delete_rule_set_name_.clear();
  pending_unsaved_session_id_ = 0u;
  pending_close_after_save_as_ = false;
  if (refs_.rule_chance_dialog) {
    refs_.rule_chance_dialog->reset();
  }
  if (refs_.rule_name_dialog) {
    refs_.rule_name_dialog->reset();
  }
  if (refs_.replace_confirm) {
    refs_.replace_confirm->reset();
  }
  if (refs_.replace_unsaved_rules) {
    refs_.replace_unsaved_rules->reset();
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
