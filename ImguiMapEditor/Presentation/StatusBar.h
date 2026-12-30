#pragma once

#include "Services/Feedback/FeedbackService.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace MapEditor::Presentation {

struct StatusBarContext {
  const Services::UserFeedback::FeedbackService *feedback = nullptr;
  std::string_view baseline_text = "Ready";
  size_t pending_sprite_loads = 0;
  size_t failed_sprite_loads = 0;
  bool visual_indexing_active = false;
  float visual_indexing_progress = 0.0f;
  std::chrono::steady_clock::time_point now =
      std::chrono::steady_clock::now();
};

struct StatusBarResult {
  bool open_log_drawer_requested = false;
  bool failed_sprites_clicked = false;
  bool sprite_streaming_pill_shown = false;
  bool failed_sprites_pill_shown = false;
  bool visual_indexing_pill_shown = false;
  float rendered_height = 0.0f;
};

/**
 * Dock-safe bottom editor status bar rendered via ImGui::BeginViewportSideBar.
 *
 * 3-zone layout:
 *   Left:         Semantic icon + transient FeedbackService notice or baseline
 *   Center-Right: Debounced sprite streaming pill, sprite-error pill, indexing pill
 *   Far-Right:    Clickable warnings / session log badge opening FeedbackLogDrawer
 *
 * Steady-state rendering performs zero per-frame heap allocations.
 */
class StatusBar {
public:
  static constexpr const char *kWindowName = "##EditorStatusBar";
  static constexpr size_t kSpritePillImmediateThreshold = 32u;
  static constexpr std::chrono::milliseconds kSpritePillDebounceDelay{250};

  StatusBar() = default;
  ~StatusBar() = default;

  StatusBar(const StatusBar &) = delete;
  StatusBar &operator=(const StatusBar &) = delete;

  void reset() noexcept;

  [[nodiscard]] StatusBarResult render(const StatusBarContext &ctx);

  [[nodiscard]] bool isSpriteStreamingPillVisible() const noexcept {
    return show_sprite_pill_;
  }

private:
  void updateSpriteStreamingDebounce(
      size_t pending_sprite_loads,
      std::chrono::steady_clock::time_point now) noexcept;

  uint64_t cached_status_version_ = 0u;
  std::optional<Services::UserFeedback::ActiveStatusBanner> cached_status_;

  std::optional<std::chrono::steady_clock::time_point> streaming_since_;
  bool show_sprite_pill_ = false;
};

} // namespace MapEditor::Presentation
