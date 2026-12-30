#pragma once

#include "Core/Feedback/IFeedbackSink.h"
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI::Widgets {

struct FeedbackBannerOptions {
  Core::UserFeedback::Severity severity = Core::UserFeedback::Severity::Info;
  std::string_view message;
  std::string_view title;
  std::string_view action_label;
  std::string_view action_tooltip;
  const char *id = "##FeedbackBanner";
};

struct FeedbackBannerResult {
  bool action_clicked = false;
  float rendered_height = 0.0f;
};

[[nodiscard]] const char *
severityIcon(Core::UserFeedback::Severity severity) noexcept;

[[nodiscard]] ImVec4
severityAccentColor(Core::UserFeedback::Severity severity) noexcept;

[[nodiscard]] ImVec4
severityTextColor(Core::UserFeedback::Severity severity);

/**
 * Reusable inline severity banner with semantic left accent strip, icon,
 * wrapped ASCII-safe text, and optional inline action button.
 * Performs zero per-frame heap allocations.
 */
FeedbackBannerResult renderFeedbackBanner(const FeedbackBannerOptions &opts);

} // namespace MapEditor::UI::Widgets
