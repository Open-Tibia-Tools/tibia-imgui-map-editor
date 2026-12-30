#pragma once

#include "Core/Feedback/IFeedbackSink.h"
#include "Core/ScopedOwnerToken.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Presentation {

/**
 * Reusable Pattern A validation warning confirmation queue shared by
 * EntityPropertiesController and BrowseTileController.
 *
 * Presents warning-severity PropertyValidationIssue entries one by one via
 * Core::UserFeedback::IFeedbackSink::requestChoice() (offering "Go To Conflict"
 * for UID/Door ID collisions) and delivers typed Outcomes to the caller.
 */
class ValidationWarningQueue {
public:
  enum class OutcomeKind : uint8_t {
    None = 0,       // Warning prompt still open or no active warnings
    Advanced,       // User confirmed current warning; next warning queued
    AllConfirmed,   // User confirmed final warning; caller should commit
    Cancelled,      // User cancelled or pressed Esc; queue cleared
    JumpToConflict, // User clicked "Go To Conflict"; queue cleared
  };

  struct Outcome {
    OutcomeKind kind = OutcomeKind::None;
    std::optional<Domain::Position> conflict_pos;
  };

  using OutcomeCallback = std::function<void(const Outcome &)>;

  struct EnqueueContext {
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
    std::string source = "Properties";
    std::optional<uint64_t> scope_session_id;
    OutcomeCallback on_outcome;
  };

  void clear() noexcept;

  // Enqueues every warning-severity issue from `validation` and opens the first
  // warning via `ctx.feedback`. Returns true when >= 1 warning was enqueued.
  [[nodiscard]] bool
  enqueueWarnings(const Services::Properties::ValidationResult &validation,
                  EnqueueContext ctx);

  [[nodiscard]] bool hasPending() const noexcept {
    return index_ < warnings_.size();
  }

private:
  void showCurrent();

  Core::ScopedOwner owner_{};
  std::vector<Services::Properties::PropertyValidationIssue> warnings_;
  size_t index_ = 0;
  Core::UserFeedback::IFeedbackSink *feedback_ = nullptr;
  std::string source_;
  std::optional<uint64_t> scope_session_id_;
  OutcomeCallback on_outcome_;
};

} // namespace MapEditor::Presentation
