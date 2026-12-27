#pragma once

#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Presentation {

/**
 * Reusable Pattern A validation warning confirmation queue shared by
 * EntityPropertiesController and BrowseTileController.
 *
 * Presents warning-severity PropertyValidationIssue entries one by one in a
 * ConfirmationDialog (offering "Go To Conflict" for UID/Door ID collisions)
 * and maps each dialog result to a typed Outcome.
 */
class ValidationWarningQueue {
public:
  enum class OutcomeKind : uint8_t {
    None = 0,       // Dialog still open or no active warnings
    Advanced,       // User confirmed current warning; next warning opened
    AllConfirmed,   // User confirmed final warning; caller should commit
    Cancelled,      // User cancelled or pressed Esc; queue cleared
    JumpToConflict, // User clicked "Go To Conflict"; queue cleared
  };

  struct Outcome {
    OutcomeKind kind = OutcomeKind::None;
    std::optional<Domain::Position> conflict_pos;
  };

  void clear() noexcept;

  // Enqueues every warning-severity issue from `validation` and opens the first
  // warning in `dlg`. Returns true when >= 1 warning was enqueued.
  [[nodiscard]] bool
  enqueueWarnings(const Services::Properties::ValidationResult &validation,
                  UI::ConfirmationDialog &dlg);

  [[nodiscard]] bool hasPending() const noexcept {
    return index_ < warnings_.size();
  }

  [[nodiscard]] Outcome handleDialogResult(UI::ConfirmationDialog::Result res,
                                           UI::ConfirmationDialog &dlg);

private:
  void showCurrent(UI::ConfirmationDialog &dlg) const;

  std::vector<Services::Properties::PropertyValidationIssue> warnings_;
  size_t index_ = 0;
};

} // namespace MapEditor::Presentation
