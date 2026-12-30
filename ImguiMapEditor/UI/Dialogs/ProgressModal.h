#pragma once

#include "Core/Feedback/ProgressTypes.h"
#include <string>

namespace MapEditor::UI {

/**
 * Unified blocking progress modal rendered for active OperationCoordinator
 * jobs (both determinate and animated indeterminate modes).
 * Value member inside DialogContainer.
 */
class ProgressModal {
public:
  struct RenderResult {
    bool cancel_requested = false;
    bool is_open = false;
  };

  ProgressModal() = default;
  ~ProgressModal() = default;

  ProgressModal(const ProgressModal &) = delete;
  ProgressModal &operator=(const ProgressModal &) = delete;

  RenderResult render(const Core::UserFeedback::ProgressSnapshot &snapshot,
                      bool should_be_open);

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

private:
  bool is_open_ = false;
  std::string active_popup_id_;
  std::string pending_close_popup_id_;
};

} // namespace MapEditor::UI
