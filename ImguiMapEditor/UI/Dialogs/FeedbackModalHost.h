#pragma once

#include "Services/Feedback/FeedbackService.h"

#include <cstdint>
#include <string>

namespace MapEditor::UI {

/**
 * Single declarative modal host rendering AlertRequest, ChoiceRequest, and
 * WarningsReportRequest (RME Redux LoadWarningsDialog parity) queued on
 * FeedbackService. Designed as a value member in DialogContainer.
 */
class FeedbackModalHost {
public:
  FeedbackModalHost() = default;
  ~FeedbackModalHost() = default;

  FeedbackModalHost(const FeedbackModalHost &) = delete;
  FeedbackModalHost &operator=(const FeedbackModalHost &) = delete;

  void render(Services::UserFeedback::FeedbackService &service);

  [[nodiscard]] bool isModalOpen() const noexcept {
    return opened_modal_id_ != 0u;
  }

private:
  enum class PendingResolution : uint8_t {
    None,
    AlertOk,
    ChoiceOption,
    Escape,
    WarningsClose,
  };

  struct ResolutionAction {
    PendingResolution kind = PendingResolution::None;
    size_t option_index = 0;
    bool suppress_warnings = false;
  };

  ResolutionAction
  renderAlertModal(const Services::UserFeedback::ModalSnapshot &snapshot);
  ResolutionAction
  renderChoiceModal(const Services::UserFeedback::ModalSnapshot &snapshot);
  ResolutionAction
  renderWarningsModal(const Services::UserFeedback::ModalSnapshot &snapshot);

  uint64_t opened_modal_id_ = 0u;
  bool needs_center_ = false;
  bool reset_scroll_ = false;
  std::string active_popup_id_;
  std::string pending_close_popup_id_;
  bool alert_copied_ = false;
  bool suppress_warnings_checked_ = false;
};

} // namespace MapEditor::UI
