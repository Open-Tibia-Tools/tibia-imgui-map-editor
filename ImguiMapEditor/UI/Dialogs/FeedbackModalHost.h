#pragma once

#include "Core/IFileDialogService.h"
#include "Services/Feedback/FeedbackService.h"

#include <cstdint>
#include <string>
#include <vector>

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

  void cancelPendingDialogs() noexcept {
    export_dialog_owner_.cancelPending();
  }

  void render(Services::UserFeedback::FeedbackService &service,
              Core::IFileDialogService *file_dialog_service = nullptr);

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

  void resetPerModalState(const Services::UserFeedback::ModalSnapshot &snapshot);
  ResolutionAction
  renderAlertModal(const Services::UserFeedback::ModalSnapshot &snapshot);
  ResolutionAction
  renderChoiceModal(const Services::UserFeedback::ModalSnapshot &snapshot);
  ResolutionAction
  renderWarningsModal(const Services::UserFeedback::ModalSnapshot &snapshot,
                      Services::UserFeedback::FeedbackService &service,
                      Core::IFileDialogService *file_dialog_service);

  void startWarningsExport(const Services::UserFeedback::ModalSnapshot &snapshot,
                           Services::UserFeedback::FeedbackService &service,
                           Core::IFileDialogService &file_dialog_service);

  Core::ScopedFileDialogOwner export_dialog_owner_;

  uint64_t opened_modal_id_ = 0u;
  bool needs_center_ = false;
  bool reset_scroll_ = false;
  std::string active_popup_id_;
  std::string pending_close_popup_id_;

  // Per-modal transient UI state
  bool alert_copied_ = false;
  std::vector<uint8_t> selected_warnings_;
  int last_clicked_warning_ = -1;
  bool suppress_future_warnings_ = false;
  std::string export_status_message_;
  bool export_status_is_error_ = false;
};

} // namespace MapEditor::UI
