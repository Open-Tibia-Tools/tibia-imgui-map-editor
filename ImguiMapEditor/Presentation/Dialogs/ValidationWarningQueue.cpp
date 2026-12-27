#include "Presentation/Dialogs/ValidationWarningQueue.h"

#include <string>

namespace MapEditor::Presentation {

using Services::Properties::PropertyValidationIssue;

void ValidationWarningQueue::clear() noexcept {
  warnings_.clear();
  index_ = 0u;
}

bool ValidationWarningQueue::enqueueWarnings(
    const Services::Properties::ValidationResult &validation,
    UI::ConfirmationDialog &dlg) {
  clear();
  for (const auto &issue : validation.issues) {
    if (issue.isWarning()) {
      warnings_.push_back(issue);
    }
  }
  if (warnings_.empty()) {
    return false;
  }
  showCurrent(dlg);
  return true;
}

void ValidationWarningQueue::showCurrent(UI::ConfirmationDialog &dlg) const {
  if (index_ >= warnings_.size()) {
    return;
  }
  const auto &issue = warnings_[index_];
  const bool supports_jump =
      issue.conflict_pos.has_value() &&
      (issue.warning_kind ==
           PropertyValidationIssue::WarningKind::DuplicateUniqueId ||
       issue.warning_kind ==
           PropertyValidationIssue::WarningKind::DuplicateDoorId);
  const std::string extra =
      supports_jump ? std::string("Go To Conflict") : std::string{};
  dlg.show(issue.title, issue.message, issue.confirm_label, false,
           issue.cancel_label, extra);
}

ValidationWarningQueue::Outcome ValidationWarningQueue::handleDialogResult(
    UI::ConfirmationDialog::Result res, UI::ConfirmationDialog &dlg) {
  if (res == UI::ConfirmationDialog::Result::None || !hasPending()) {
    return {};
  }

  const std::optional<Domain::Position> conflict =
      warnings_[index_].conflict_pos;
  if (res == UI::ConfirmationDialog::Result::Confirmed) {
    if (++index_ < warnings_.size()) {
      showCurrent(dlg);
      return {.kind = OutcomeKind::Advanced};
    }
    clear();
    return {.kind = OutcomeKind::AllConfirmed};
  }

  clear();
  if (res == UI::ConfirmationDialog::Result::ExtraAction &&
      conflict.has_value()) {
    return {.kind = OutcomeKind::JumpToConflict, .conflict_pos = conflict};
  }
  return {.kind = OutcomeKind::Cancelled};
}

} // namespace MapEditor::Presentation
