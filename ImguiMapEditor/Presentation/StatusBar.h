#pragma once

#include "Services/Feedback/FeedbackService.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace MapEditor::Presentation {

struct StatusBarContext {
  const Services::UserFeedback::FeedbackService *feedback = nullptr;
  std::string_view baseline_text = "Ready";
};

/**
 * Dock-safe bottom editor status bar rendered via ImGui::BeginViewportSideBar.
 * Displays semantic icon + transient FeedbackService notice or baseline text.
 * Steady-state rendering performs zero per-frame heap allocations.
 */
class StatusBar {
public:
  static constexpr const char *kWindowName = "##EditorStatusBar";

  StatusBar() = default;
  ~StatusBar() = default;

  StatusBar(const StatusBar &) = delete;
  StatusBar &operator=(const StatusBar &) = delete;

  void render(const StatusBarContext &ctx);

private:
  uint64_t cached_status_version_ = 0u;
  std::optional<Services::UserFeedback::ActiveStatusBanner> cached_status_;
};

} // namespace MapEditor::Presentation
