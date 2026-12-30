#pragma once

#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/ScopedOwnerToken.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

namespace MapEditor::Presentation {

/**
 * Shared dirty-draft modal & tab-switch guard state machine used by
 * session-bound non-modal property controllers (EntityPropertiesController,
 * MapPropertiesController).
 */
class DirtyDialogGuardHelper {
public:
  using SessionID = uint64_t;
  using FocusSessionCallback = std::function<void(SessionID)>;

  struct ChoiceSpec {
    std::string title = "Unsaved Changes";
    std::string message;
    std::string source;
    SessionID session_id = 0;
    SessionID mismatched_session_id = 0;
    bool is_tab_switch = false;
    std::string save_label = "Apply";
    std::string save_icon = ICON_FA_FLOPPY_DISK;
    std::function<void()> on_save;
    std::string discard_label = "Discard";
    std::string discard_icon = ICON_FA_TRASH;
    std::function<void()> on_discard;
    std::string cancel_label = "Cancel";
    std::string cancel_icon = ICON_FA_XMARK;
  };

  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *feedback) noexcept {
    injected_feedback_ = feedback;
  }

  void setLastFeedback(Core::UserFeedback::IFeedbackSink *feedback) noexcept {
    last_feedback_ = feedback;
  }

  [[nodiscard]] Core::UserFeedback::IFeedbackSink *effectiveFeedback(
      Core::UserFeedback::IFeedbackSink *frame_feedback = nullptr)
      const noexcept {
    if (frame_feedback) {
      return frame_feedback;
    }
    return injected_feedback_ ? injected_feedback_ : last_feedback_;
  }

  void setFocusSessionCallback(FocusSessionCallback callback) {
    on_focus_session_ = std::move(callback);
  }

  void focusSession(SessionID session_id) const {
    if (on_focus_session_ && session_id != 0u) {
      on_focus_session_(session_id);
    }
  }

  void reset(bool clear_last_feedback = true) noexcept {
    feedback_owner_.cancelPending();
    dirty_choice_pending_ = false;
    suppressed_mismatch_session_id_ = 0u;
    if (clear_last_feedback) {
      last_feedback_ = nullptr;
    }
  }

  void clearSuppressedMismatch() noexcept {
    suppressed_mismatch_session_id_ = 0u;
  }

  [[nodiscard]] bool isChoicePending() const noexcept {
    return dirty_choice_pending_;
  }

  [[nodiscard]] bool canPromptTabSwitch(
      SessionID active_session_id,
      bool other_modal_pending = false) const noexcept {
    return !dirty_choice_pending_ && !other_modal_pending &&
           suppressed_mismatch_session_id_ != active_session_id;
  }

  [[nodiscard]] Core::ScopedOwnerToken ownerToken() const noexcept {
    return feedback_owner_.token();
  }

  void requestChoice(Core::UserFeedback::IFeedbackSink &sink, ChoiceSpec spec) {
    if (dirty_choice_pending_) {
      return;
    }
    dirty_choice_pending_ = true;
    const Core::ScopedOwnerToken tok = feedback_owner_.token();

    Core::UserFeedback::requestUnsavedDraftChoice(
        sink,
        Core::UserFeedback::UnsavedDraftChoiceSpec{
            .title = std::move(spec.title),
            .message = std::move(spec.message),
            .source = std::move(spec.source),
            .scope_session_id = spec.session_id,
            .owner_token = tok,
            .save_label = std::move(spec.save_label),
            .save_icon = std::move(spec.save_icon),
            .on_save =
                [this, on_save = std::move(spec.on_save)]() mutable {
                  dirty_choice_pending_ = false;
                  if (on_save) {
                    on_save();
                  }
                },
            .discard_label = std::move(spec.discard_label),
            .discard_icon = std::move(spec.discard_icon),
            .on_discard =
                [this, on_discard = std::move(spec.on_discard)]() mutable {
                  dirty_choice_pending_ = false;
                  if (on_discard) {
                    on_discard();
                  }
                },
            .cancel_label = std::move(spec.cancel_label),
            .cancel_icon = std::move(spec.cancel_icon),
            .on_cancel =
                [this, is_tab_switch = spec.is_tab_switch,
                 session_id = spec.session_id,
                 mismatched_session_id = spec.mismatched_session_id]() {
                  dirty_choice_pending_ = false;
                  if (is_tab_switch) {
                    if (on_focus_session_ && session_id != 0u) {
                      on_focus_session_(session_id);
                    } else {
                      suppressed_mismatch_session_id_ = mismatched_session_id;
                    }
                  }
                },
        });
  }

private:
  bool dirty_choice_pending_ = false;
  SessionID suppressed_mismatch_session_id_ = 0;
  Core::UserFeedback::IFeedbackSink *injected_feedback_ = nullptr;
  Core::UserFeedback::IFeedbackSink *last_feedback_ = nullptr;
  FocusSessionCallback on_focus_session_;
  Core::ScopedOwner feedback_owner_{};
};

} // namespace MapEditor::Presentation
