#include "Application/ReplaceModalCoordinator.h"

#include "Domain/ItemDefinitionStore.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Replace/OklabTuningDialog.h"
#include "UI/Dialogs/Replace/ReplaceDialog.h"
#include "UI/Dialogs/Replace/RuleChanceDialog.h"
#include "UI/Dialogs/Replace/RuleNameDialog.h"
#include "UI/Dialogs/UnsavedChangesModal.h"

#include <IconsFontAwesome6.h>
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
    Controllers::SessionID sid, size_t row,
    const Domain::Replace::RuleGroup &rule) {
  if (!refs_.rule_chance_dialog || sid == 0u) {
    return;
  }
  pending_chance_session_id_ = sid;
  refs_.rule_chance_dialog->open(row, rule);
}

void ReplaceModalCoordinator::openSaveAs(Controllers::SessionID sid,
                                         std::string_view initial_name) {
  openSaveAsWithContinuation(sid, initial_name, PendingAfterUnsaved::None, {});
}

void ReplaceModalCoordinator::openSaveAsWithContinuation(
    Controllers::SessionID sid, std::string_view initial_name,
    PendingAfterUnsaved continuation, std::string load_rule_name) {
  pending_save_as_session_id_ = sid;
  pending_after_save_as_ = continuation;
  pending_save_as_load_name_ = std::move(load_rule_name);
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
                              "Execute Replace", false, ICON_FA_PLAY);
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
    executeContinuation(sid, PendingAfterUnsaved::CloseWindow, {});
    return;
  }
  pending_unsaved_session_id_ = sid;
  pending_after_unsaved_ = PendingAfterUnsaved::CloseWindow;
  pending_load_rule_name_.clear();
  refs_.replace_unsaved_rules->showCustom(
      "Unsaved Rules", "You have unsaved changes to your replacement rules.",
      "Save them before closing?");
}

void ReplaceModalCoordinator::confirmUnsavedBeforeLoad(
    Controllers::SessionID sid, std::string rule_name) {
  if (rule_name.empty()) {
    return;
  }
  if (!refs_.replace_unsaved_rules) {
    executeContinuation(sid, PendingAfterUnsaved::LoadRuleSet, rule_name);
    return;
  }
  pending_unsaved_session_id_ = sid;
  pending_after_unsaved_ = PendingAfterUnsaved::LoadRuleSet;
  pending_load_rule_name_ = std::move(rule_name);
  refs_.replace_unsaved_rules->showCustom(
      "Unsaved Rules", "You have unsaved changes to your replacement rules.",
      std::format("Save them before loading '{}'?", pending_load_rule_name_));
}

void ReplaceModalCoordinator::confirmUnsavedBeforeReplaceSelected(
    Controllers::SessionID sid) {
  if (!refs_.replace_unsaved_rules) {
    executeContinuation(sid, PendingAfterUnsaved::OpenForSelectedItems, {});
    return;
  }
  pending_unsaved_session_id_ = sid;
  pending_after_unsaved_ = PendingAfterUnsaved::OpenForSelectedItems;
  pending_load_rule_name_.clear();
  refs_.replace_unsaved_rules->showCustom(
      "Unsaved Rules", "You have unsaved changes to your replacement rules.",
      "Save them before replacing your rules with selected items?");
}

void ReplaceModalCoordinator::requestOpenChanceEditor(
    Controllers::SessionID sid, size_t row) {
  if (!refs_.controller) {
    return;
  }
  if (const auto *st = refs_.controller->findSessionState(sid)) {
    if (const auto *rule = st->rule_model.getRule(row)) {
      openChanceEditor(sid, row, *rule);
    }
  }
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
    if (res.status == UI::Dialogs::RuleChanceDialog::Status::Applied) {
      const auto target_sid = pending_chance_session_id_;
      pending_chance_session_id_ = 0u;
      if (target_sid != 0u) {
        (void)ctrl->setTargetProbabilities(target_sid, res.row,
                                           res.probabilities);
      }
    } else if (res.status == UI::Dialogs::RuleChanceDialog::Status::Cancelled) {
      pending_chance_session_id_ = 0u;
    }
  }

  if (refs_.rule_name_dialog) {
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
        pending_save_as_session_id_ = 0u;
        pending_after_save_as_ = PendingAfterUnsaved::None;
        pending_save_as_load_name_.clear();

        if (target_sid != 0u) {
          const auto wr = ctrl->saveRuleSetAs(target_sid, res.new_name);
          if (wr.ok && continuation != PendingAfterUnsaved::None) {
            executeContinuation(target_sid, continuation, load_name);
          }
        }
      } else if (res.mode == UI::Dialogs::RuleNameDialog::Mode::Rename) {
        (void)ctrl->renameRuleSet(res.old_name, res.new_name);
      }
    } else if (res.status == UI::Dialogs::RuleNameDialog::Status::Cancelled) {
      pending_save_as_session_id_ = 0u;
      pending_after_save_as_ = PendingAfterUnsaved::None;
      pending_save_as_load_name_.clear();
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
        (void)ctrl->clearAllRules(target_sid);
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
      const auto continuation = pending_after_unsaved_;
      std::string load_name = std::move(pending_load_rule_name_);
      pending_unsaved_session_id_ = 0u;
      pending_after_unsaved_ = PendingAfterUnsaved::None;
      pending_load_rule_name_.clear();

      if (target_sid != 0u) {
        const auto *st = ctrl->findSessionState(target_sid);
        if (st && !st->active_rule_set_name.empty()) {
          if (ctrl->saveActiveRuleSet(target_sid)) {
            executeContinuation(target_sid, continuation, load_name);
          }
        } else {
          openSaveAsWithContinuation(target_sid, {}, continuation,
                                     std::move(load_name));
        }
      }
    } else if (res == UI::UnsavedChangesModal::Result::Discard) {
      const auto target_sid = pending_unsaved_session_id_;
      const auto continuation = pending_after_unsaved_;
      std::string load_name = std::move(pending_load_rule_name_);
      pending_unsaved_session_id_ = 0u;
      pending_after_unsaved_ = PendingAfterUnsaved::None;
      pending_load_rule_name_.clear();

      executeContinuation(target_sid, continuation, load_name);
    } else if (res == UI::UnsavedChangesModal::Result::Cancel) {
      pending_unsaved_session_id_ = 0u;
      pending_after_unsaved_ = PendingAfterUnsaved::None;
      pending_load_rule_name_.clear();
    }
  }
}

bool ReplaceModalCoordinator::hasPendingForSession(
    Controllers::SessionID sid) const noexcept {
  return pending_confirm_session_id_ == sid ||
         pending_unsaved_session_id_ == sid ||
         pending_chance_session_id_ == sid ||
         pending_save_as_session_id_ == sid;
}

void ReplaceModalCoordinator::reset() noexcept {
  pending_chance_session_id_ = 0u;
  pending_confirm_kind_ = PendingConfirmKind::None;
  pending_confirm_session_id_ = 0u;
  pending_delete_rule_set_name_.clear();
  pending_unsaved_session_id_ = 0u;
  pending_after_unsaved_ = PendingAfterUnsaved::None;
  pending_load_rule_name_.clear();
  pending_save_as_session_id_ = 0u;
  pending_after_save_as_ = PendingAfterUnsaved::None;
  pending_save_as_load_name_.clear();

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
