#pragma once

#include "Services/Feedback/FeedbackService.h"
#include "UI/Utils/UIUtils.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace MapEditor::UI {

/**
 * Clickable session feedback log window opened from the StatusBar warnings
 * badge. Rendered as a centered non-docking ImGui::Begin window so system
 * BeginPopupModal layers stack cleanly above it without eviction deadlocks.
 * Displays grouped session notices and warnings with Pattern A
 * [Copy All] [Clear] [Close] controls.
 */
class FeedbackLogDrawer {
public:
  static constexpr const char *kPopupId =
      "Session Feedback Log###FeedbackLogDrawer";

  FeedbackLogDrawer() = default;
  ~FeedbackLogDrawer() = default;

  FeedbackLogDrawer(const FeedbackLogDrawer &) = delete;
  FeedbackLogDrawer &operator=(const FeedbackLogDrawer &) = delete;

  void open() noexcept;
  void close() noexcept;
  [[nodiscard]] bool isOpen() const noexcept {
    return is_open_ || should_open_;
  }

  void render(Services::UserFeedback::FeedbackService &service);

private:
  void syncCachedLog(const Services::UserFeedback::FeedbackService &service);

  bool should_open_ = false;
  bool is_open_ = false;
  bool warnings_and_errors_only_ = false;
  Utils::DialogEscapeGuard escape_guard_{};

  const Services::UserFeedback::FeedbackService *cached_service_ = nullptr;
  uint64_t cached_log_version_ = 0u;
  std::vector<Services::UserFeedback::FeedbackLogEntry> cached_entries_;
  std::vector<std::string> cached_timestamps_;
  size_t cached_warning_count_ = 0u;
  size_t cached_error_count_ = 0u;
};

} // namespace MapEditor::UI
