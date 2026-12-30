#include "UI/Widgets/FeedbackBanner.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace MapEditor::UI::Widgets {

namespace SC = SemanticColors;
using Core::UserFeedback::Severity;

const char *severityIcon(Severity severity) noexcept {
  switch (severity) {
  case Severity::Info:
    return ICON_FA_CIRCLE_INFO;
  case Severity::Success:
    return ICON_FA_CIRCLE_CHECK;
  case Severity::Warning:
    return ICON_FA_TRIANGLE_EXCLAMATION;
  case Severity::Error:
    return ICON_FA_CIRCLE_EXCLAMATION;
  }
  return ICON_FA_CIRCLE_INFO;
}

ImVec4 severityAccentColor(Severity severity) noexcept {
  switch (severity) {
  case Severity::Info:
    return SC::INFO;
  case Severity::Success:
    return SC::SAVED;
  case Severity::Warning:
    return SC::WARNING;
  case Severity::Error:
    return SC::DANGER;
  }
  return SC::INFO;
}

ImVec4 severityTextColor(Severity severity) {
  switch (severity) {
  case Severity::Info:
    return SC::InfoText();
  case Severity::Success:
    return SC::SuccessText();
  case Severity::Warning:
    return SC::WarningText();
  case Severity::Error:
    return SC::DangerText();
  }
  return SC::InfoText();
}

FeedbackBannerResult renderFeedbackBanner(const FeedbackBannerOptions &opts) {
  FeedbackBannerResult result{};
  if (opts.message.empty() && opts.title.empty()) {
    return result;
  }

  Typography::ScopedFont body_font(Typography::Role::Body);
  const ImGuiStyle &style = ImGui::GetStyle();
  const ImVec4 accent = severityAccentColor(opts.severity);
  const ImVec4 icon_col = severityTextColor(opts.severity);
  const ImVec4 bg_col = SC::BadgeBg(accent);
  const ImVec4 border_col(accent.x, accent.y, accent.z, 0.42f);
  const char *icon = severityIcon(opts.severity);

  constexpr float kStripW = 4.0f;
  constexpr float kPadX = 10.0f;
  constexpr float kPadY = 7.0f;
  constexpr float kIconGap = 8.0f;
  constexpr float kTitleMsgGap = 2.0f;

  const float avail_w = std::max(1.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 icon_size = ImGui::CalcTextSize(icon);
  const bool has_action = !opts.action_label.empty();
  const float frame_h = ImGui::GetFrameHeight();

  std::array<char, 128> action_buf{};
  float action_w = 0.0f;
  if (has_action) {
    const std::string escaped_action = Utils::escapeImGuiLabel(opts.action_label);
    MapEditor::Utils::copyTruncate(action_buf, escaped_action);
    action_w = std::min(
        avail_w,
        std::max(72.0f, ImGui::CalcTextSize(action_buf.data(), nullptr, true).x +
                            style.FramePadding.x * 2.0f + 12.0f));
  }

  const float reserved_right =
      has_action ? (action_w + style.ItemSpacing.x) : 0.0f;
  const float text_start_dx = kStripW + kPadX + icon_size.x + kIconGap;
  const float side_by_side_w =
      avail_w - text_start_dx - kPadX - reserved_right;
  const bool stack_action_below = has_action && (side_by_side_w < 60.0f);
  const float wrap_w = stack_action_below
                           ? std::max(40.0f, avail_w - text_start_dx - kPadX)
                           : std::max(40.0f, side_by_side_w);

  float title_h = 0.0f;
  float text_block_h = 0.0f;
  if (!opts.title.empty()) {
    Typography::ScopedFont bold_font(Typography::Role::Body,
                                     Typography::Weight::Bold);
    const ImVec2 title_sz = ImGui::CalcTextSize(
        opts.title.data(), opts.title.data() + opts.title.size(), false, wrap_w);
    title_h = title_sz.y;
    text_block_h += title_h;
    if (!opts.message.empty()) {
      text_block_h += kTitleMsgGap;
    }
  }
  if (!opts.message.empty()) {
    const ImVec2 msg_sz = ImGui::CalcTextSize(
        opts.message.data(), opts.message.data() + opts.message.size(), false,
        wrap_w);
    text_block_h += msg_sz.y;
  }

  const float top_row_h = std::max(text_block_h, icon_size.y);
  const float content_h =
      stack_action_below
          ? (top_row_h + style.ItemSpacing.y + frame_h)
          : std::max(top_row_h, has_action ? frame_h : 0.0f);
  const float banner_h = std::ceil(content_h + kPadY * 2.0f);

  ImGui::PushID(opts.id ? opts.id : "##FeedbackBanner");
  ImGui::BeginGroup();

  const ImVec2 start_cursor = ImGui::GetCursorPos();
  const ImVec2 rect_min = ImGui::GetCursorScreenPos();
  const ImVec2 rect_max(rect_min.x + avail_w, rect_min.y + banner_h);
  const float rounding = std::min(style.FrameRounding, 4.0f);

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(rect_min, rect_max, ImGui::ColorConvertFloat4ToU32(bg_col),
                    rounding);
  dl->AddRectFilled(rect_min, ImVec2(rect_min.x + kStripW, rect_max.y),
                    ImGui::ColorConvertFloat4ToU32(accent), rounding,
                    ImDrawFlags_RoundCornersLeft);
  dl->AddRect(rect_min, rect_max, ImGui::ColorConvertFloat4ToU32(border_col),
              rounding, 0, 1.0f);

  // Reserve full banner bounds so layout advances cleanly below even with
  // manual cursor placement inside the banner.
  ImGui::Dummy(ImVec2(avail_w, banner_h));

  // Semantic icon
  ImGui::SetCursorPos(
      ImVec2(start_cursor.x + kStripW + kPadX, start_cursor.y + kPadY));
  ImGui::TextColored(icon_col, "%s", icon);

  // Wrapped title + message (explicit Y avoids adding ImGui ItemSpacing.y)
  float text_y = start_cursor.y + kPadY;
  const float text_x = start_cursor.x + text_start_dx;
  const float wrap_local_x = text_x + wrap_w;
  if (!opts.title.empty()) {
    Typography::ScopedFont bold_font(Typography::Role::Body,
                                     Typography::Weight::Bold);
    ImGui::SetCursorPos(ImVec2(text_x, text_y));
    ImGui::PushTextWrapPos(wrap_local_x);
    ImGui::PushStyleColor(ImGuiCol_Text, SC::TextPrimary());
    ImGui::TextUnformatted(opts.title.data(),
                           opts.title.data() + opts.title.size());
    ImGui::PopStyleColor(1);
    ImGui::PopTextWrapPos();
    text_y = start_cursor.y + kPadY + title_h + kTitleMsgGap;
  }
  if (!opts.message.empty()) {
    ImGui::SetCursorPos(ImVec2(text_x, text_y));
    ImGui::PushTextWrapPos(wrap_local_x);
    ImGui::PushStyleColor(ImGuiCol_Text, SC::TextPrimary());
    ImGui::TextUnformatted(opts.message.data(),
                           opts.message.data() + opts.message.size());
    ImGui::PopStyleColor(1);
    ImGui::PopTextWrapPos();
  }

  // Optional inline action button (right-aligned when wide, stacked if narrow)
  if (has_action) {
    const float btn_x = stack_action_below
                            ? text_x
                            : (start_cursor.x + avail_w - kPadX - action_w);
    const float btn_y =
        stack_action_below
            ? (start_cursor.y + kPadY + top_row_h + style.ItemSpacing.y)
            : (start_cursor.y + (banner_h - frame_h) * 0.5f);
    ImGui::SetCursorPos(ImVec2(btn_x, btn_y));
    result.action_clicked =
        Utils::renderNeutralButton(action_buf.data(), ImVec2(action_w, frame_h));
    if (!opts.action_tooltip.empty()) {
      Utils::SetTooltipOnHover(opts.action_tooltip);
    }
  }

  ImGui::EndGroup();
  ImGui::PopID();

  result.rendered_height = banner_h;
  return result;
}

} // namespace MapEditor::UI::Widgets
