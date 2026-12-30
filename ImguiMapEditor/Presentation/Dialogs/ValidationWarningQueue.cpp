#include "Presentation/Dialogs/ValidationWarningQueue.h"

#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <string>
#include <utility>

namespace MapEditor::Presentation {

using Core::UserFeedback::ButtonEmphasis;
using Core::UserFeedback::ChoiceOption;
using Core::UserFeedback::ChoiceRequest;
using Core::UserFeedback::ModalPriority;
using Core::UserFeedback::Severity;
using Services::Properties::PropertyValidationIssue;

void ValidationWarningQueue::clear() noexcept {
  owner_.cancelPending();
  warnings_.clear();
  index_ = 0u;
  feedback_ = nullptr;
  source_.clear();
  scope_session_id_.reset();
  on_outcome_ = nullptr;
}

bool ValidationWarningQueue::enqueueWarnings(
    const Services::Properties::ValidationResult &validation,
    EnqueueContext ctx) {
  clear();
  if (!ctx.feedback) {
    return false;
  }
  for (const auto &issue : validation.issues) {
    if (issue.isWarning()) {
      warnings_.push_back(issue);
    }
  }
  if (warnings_.empty()) {
    return false;
  }
  feedback_ = ctx.feedback;
  source_ = ctx.source.empty() ? std::string("Properties") : std::move(ctx.source);
  scope_session_id_ = ctx.scope_session_id;
  on_outcome_ = std::move(ctx.on_outcome);
  showCurrent();
  return true;
}

void ValidationWarningQueue::showCurrent() {
  if (!feedback_ || index_ >= warnings_.size()) {
    return;
  }
  const auto &issue = warnings_[index_];
  const bool supports_jump =
      issue.conflict_pos.has_value() &&
      (issue.warning_kind ==
           PropertyValidationIssue::WarningKind::DuplicateUniqueId ||
       issue.warning_kind ==
           PropertyValidationIssue::WarningKind::DuplicateDoorId);

  const Core::ScopedOwnerToken tok = owner_.token();

  ChoiceRequest req{};
  req.severity = Severity::Warning;
  req.priority = ModalPriority::Front;
  req.title = issue.title;
  req.message = issue.message;
  req.source = source_;
  req.scope_session_id = scope_session_id_;
  req.owner_token = tok;

  req.options.push_back(ChoiceOption{
      .label = issue.confirm_label.empty() ? std::string("OK")
                                           : issue.confirm_label,
      .emphasis = ButtonEmphasis::PrimaryAccent,
      .on_selected =
          [this, tok]() {
            if (!tok.isAlive() || !hasPending()) {
              return;
            }
            if (++index_ < warnings_.size()) {
              auto cb = on_outcome_;
              showCurrent();
              if (cb) {
                cb(Outcome{.kind = OutcomeKind::Advanced});
              }
              return;
            }
            auto cb = std::exchange(on_outcome_, nullptr);
            clear();
            if (cb) {
              cb(Outcome{.kind = OutcomeKind::AllConfirmed});
            }
          },
  });

  if (supports_jump) {
    req.options.push_back(ChoiceOption{
        .label = "Go To Conflict",
        .emphasis = ButtonEmphasis::SecondaryNeutral,
        .on_selected =
            [this, tok, conflict = issue.conflict_pos]() {
              if (!tok.isAlive() || !hasPending()) {
                return;
              }
              auto cb = std::exchange(on_outcome_, nullptr);
              clear();
              if (cb) {
                cb(Outcome{.kind = OutcomeKind::JumpToConflict,
                           .conflict_pos = conflict});
              }
            },
    });
  }

  auto handle_cancel = [this, tok]() {
    if (!tok.isAlive() || !hasPending()) {
      return;
    }
    auto cb = std::exchange(on_outcome_, nullptr);
    clear();
    if (cb) {
      cb(Outcome{.kind = OutcomeKind::Cancelled});
    }
  };
  req.options.push_back(ChoiceOption{
      .label = issue.cancel_label.empty() ? std::string("Cancel")
                                          : issue.cancel_label,
      .icon = ICON_FA_XMARK,
      .emphasis = ButtonEmphasis::SubtleDismiss,
      .on_selected = handle_cancel,
  });
  req.on_escape = std::move(handle_cancel);

  feedback_->requestChoice(std::move(req));
}

} // namespace MapEditor::Presentation
