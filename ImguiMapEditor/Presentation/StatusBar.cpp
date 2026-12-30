#include "Presentation/StatusBar.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/FeedbackBanner.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <imgui.h>
#include <imgui_internal.h>

namespace MapEditor::Presentation {

namespace {

namespace SC = SemanticColors;
using Core::UserFeedback::Severity;

[[nodiscard]] float measurePillWidth(std::string_view text,
                                     const ImGuiStyle &style) noexcept {
  if (text.empty()) {
    return 0.0f;
  }
  const ImVec2 sz =
      ImGui::CalcTextSize(text.data(), text.data() + text.size(), true);
  return std::ceil(sz.x + style.FramePadding.x * 2.0f + 8.0f);
}

[[nodiscard]] bool renderStatusPillButton(const char *id_and_label,
                                          const ImVec4 &bg,
                                          const ImVec4 &text_col,
                                          const ImVec2 &size) {
  const bool light = SC::IsLightTheme();
  const ImVec4 hover_bg = light ? SC::Darken(bg, 0.08f) : SC::Lighten(bg, 0.08f);
  const ImVec4 active_bg =
      light ? SC::Darken(bg, 0.14f) : SC::Darken(bg, 0.06f);
  ImGui::PushStyleColor(ImGuiCol_Button, bg);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover_bg);
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, active_bg);
  ImGui::PushStyleColor(ImGuiCol_Text, text_col);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                      ImVec2(ImGui::GetStyle().FramePadding.x, 1.0f));
  const bool clicked = ImGui::Button(id_and_label, size);
  ImGui::PopStyleVar(1);
  ImGui::PopStyleColor(4);
  return clicked;
}

} // namespace

void StatusBar::reset() noexcept {
  cached_status_version_ = 0u;
  cached_status_.reset();
  streaming_since_.reset();
  show_sprite_pill_ = false;
}

void StatusBar::updateSpriteStreamingDebounce(
    size_t pending_sprite_loads,
    std::chrono::steady_clock::time_point now) noexcept {
  if (pending_sprite_loads == 0u) {
    streaming_since_.reset();
    show_sprite_pill_ = false;
    return;
  }
  if (!streaming_since_.has_value()) {
    streaming_since_ = now;
  }
  if (pending_sprite_loads > kSpritePillImmediateThreshold ||
      (now - *streaming_since_) >= kSpritePillDebounceDelay) {
    show_sprite_pill_ = true;
  }
}

StatusBarResult StatusBar::render(const StatusBarContext &ctx) {
  StatusBarResult result{};

  if (ctx.feedback != nullptr) {
    (void)ctx.feedback->syncStatusSnapshot(cached_status_version_,
                                           cached_status_);
  } else {
    cached_status_version_ = 0u;
    cached_status_.reset();
  }

  updateSpriteStreamingDebounce(ctx.pending_sprite_loads, ctx.now);

  UI::Typography::ScopedFont body_font(UI::Typography::Role::Body);
  const ImGuiStyle &style = ImGui::GetStyle();
  constexpr float kPadY = 3.0f;
  const float frame_h = ImGui::GetFrameHeight();
  const float bar_h = std::ceil(frame_h + kPadY * 2.0f);
  result.rendered_height = bar_h;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, kPadY));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

  constexpr ImGuiWindowFlags kBarFlags =
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavFocus |
      ImGuiWindowFlags_NoBringToFrontOnFocus;

  if (ImGui::BeginViewportSideBar(kWindowName, ImGui::GetMainViewport(),
                                  ImGuiDir_Down, bar_h, kBarFlags)) {
    const float inner_h = std::max(1.0f, bar_h - kPadY * 2.0f);
    const float pill_h = std::min(inner_h, std::max(14.0f, frame_h - 2.0f));
    const float pill_gap = style.ItemSpacing.x;

    const ImVec2 content_min = ImGui::GetCursorScreenPos();
    const float avail_w = std::max(0.0f, ImGui::GetContentRegionAvail().x);
    const float start_cursor_x = ImGui::GetCursorPosX();
    const float start_cursor_y = ImGui::GetCursorPosY();
    const float pill_y =
        start_cursor_y + std::max(0.0f, (inner_h - pill_h) * 0.5f);
    const float vertical_text_offset =
        std::max(0.0f, (inner_h - ImGui::GetTextLineHeight()) * 0.5f);
    const float pill_text_offset =
        std::max(0.0f, (pill_h - ImGui::GetTextLineHeight()) * 0.5f);

    // Prepare far-right Warnings/Errors/Log badge (highest priority - always visible).
    const size_t unread_total =
        ctx.feedback ? ctx.feedback->unreadWarningCount() : 0u;
    const size_t unread_errors =
        ctx.feedback ? ctx.feedback->unreadErrorCount() : 0u;
    const size_t unread_only_warnings =
        unread_total > unread_errors ? (unread_total - unread_errors) : 0u;
    const size_t log_entries =
        ctx.feedback ? ctx.feedback->logEntryCount() : 0u;

    std::array<char, 96> badge_buf{};
    std::string_view badge_text;
    if (unread_errors > 0u && unread_only_warnings > 0u) {
      badge_text = Utils::formatToStack(
          badge_buf, "{} {} err, {} warn###StatusBarWarningsBadge",
          ICON_FA_CIRCLE_EXCLAMATION, unread_errors, unread_only_warnings);
    } else if (unread_errors > 0u) {
      badge_text = Utils::formatToStack(
          badge_buf, "{} {} error{}###StatusBarWarningsBadge",
          ICON_FA_CIRCLE_EXCLAMATION, unread_errors,
          unread_errors == 1u ? "" : "s");
    } else if (unread_only_warnings > 0u) {
      badge_text = Utils::formatToStack(
          badge_buf, "{} {} warning{}###StatusBarWarningsBadge",
          ICON_FA_TRIANGLE_EXCLAMATION, unread_only_warnings,
          unread_only_warnings == 1u ? "" : "s");
    } else if (log_entries > 0u) {
      badge_text = Utils::formatToStack(
          badge_buf, "{} Log ({})###StatusBarWarningsBadge", ICON_FA_LIST_UL,
          log_entries);
    } else {
      badge_text = Utils::formatToStack(
          badge_buf, "{} Log###StatusBarWarningsBadge", ICON_FA_LIST_UL);
    }
    const float badge_w = measurePillWidth(badge_text, style);

    // Right-to-left priority allocation:
    //   1. Warnings/Log badge (always kept, right-anchored)
    //   2. Sprite errors pill (clickable; abbreviated before dropping)
    //   3. Sprite streaming pill (informational; abbreviated then dropped)
    //   4. Visual indexing pill (informational; abbreviated then dropped first)
    constexpr float kMinLeftZoneW = 48.0f;
    constexpr float kZoneGap = 12.0f;
    const float pill_budget =
        std::max(badge_w, avail_w - kMinLeftZoneW - kZoneGap);
    float right_zone_w = badge_w;

    std::array<char, 96> fail_buf{};
    std::string_view fail_text;
    float fail_w = 0.0f;
    if (ctx.failed_sprite_loads > 0u) {
      const std::string_view full_fail = Utils::formatToStack(
          fail_buf, "{} {} sprite error{}###StatusBarSpriteErrors",
          ICON_FA_CIRCLE_EXCLAMATION, ctx.failed_sprite_loads,
          ctx.failed_sprite_loads == 1u ? "" : "s");
      const float full_w = measurePillWidth(full_fail, style);
      if (right_zone_w + pill_gap + full_w <= pill_budget) {
        fail_text = full_fail;
        fail_w = full_w;
        right_zone_w += pill_gap + fail_w;
      } else {
        const std::string_view compact_fail = Utils::formatToStack(
            fail_buf, "{} {}###StatusBarSpriteErrors",
            ICON_FA_CIRCLE_EXCLAMATION, ctx.failed_sprite_loads);
        const float compact_w = measurePillWidth(compact_fail, style);
        if (right_zone_w + pill_gap + compact_w <= pill_budget) {
          fail_text = compact_fail;
          fail_w = compact_w;
          right_zone_w += pill_gap + fail_w;
        }
      }
    }

    std::array<char, 96> stream_buf{};
    std::string_view stream_text;
    float stream_w = 0.0f;
    if (show_sprite_pill_ && ctx.pending_sprite_loads > 0u) {
      const std::string_view full_stream = Utils::formatToStack(
          stream_buf, "{} Streaming sprites ({} pending)...", ICON_FA_SPINNER,
          ctx.pending_sprite_loads);
      const float full_w = measurePillWidth(full_stream, style);
      if (right_zone_w + pill_gap + full_w <= pill_budget) {
        stream_text = full_stream;
        stream_w = full_w;
        right_zone_w += pill_gap + stream_w;
      } else {
        const std::string_view compact_stream = Utils::formatToStack(
            stream_buf, "{} {}", ICON_FA_SPINNER, ctx.pending_sprite_loads);
        const float compact_w = measurePillWidth(compact_stream, style);
        if (right_zone_w + pill_gap + compact_w <= pill_budget) {
          stream_text = compact_stream;
          stream_w = compact_w;
          right_zone_w += pill_gap + stream_w;
        }
      }
    }

    std::array<char, 96> index_buf{};
    std::string_view index_text;
    float index_w = 0.0f;
    if (ctx.visual_indexing_active) {
      const float clamped =
          std::isfinite(ctx.visual_indexing_progress)
              ? std::clamp(ctx.visual_indexing_progress, 0.0f, 1.0f)
              : 0.0f;
      const int pct = static_cast<int>(std::lround(clamped * 100.0f));
      const std::string_view full_index = Utils::formatToStack(
          index_buf, "{} Indexing suggestions ({}%)...",
          ICON_FA_MAGNIFYING_GLASS, pct);
      const float full_w = measurePillWidth(full_index, style);
      if (right_zone_w + pill_gap + full_w <= pill_budget) {
        index_text = full_index;
        index_w = full_w;
        right_zone_w += pill_gap + index_w;
      } else {
        const std::string_view compact_index = Utils::formatToStack(
            index_buf, "{} {}%", ICON_FA_MAGNIFYING_GLASS, pct);
        const float compact_w = measurePillWidth(compact_index, style);
        if (right_zone_w + pill_gap + compact_w <= pill_budget) {
          index_text = compact_index;
          index_w = compact_w;
          right_zone_w += pill_gap + index_w;
        }
      }
    }

    result.sprite_streaming_pill_shown = (stream_w > 0.0f);
    result.failed_sprites_pill_shown = (fail_w > 0.0f);
    result.visual_indexing_pill_shown = (index_w > 0.0f);

    const float right_zone_start_x =
        start_cursor_x + std::max(0.0f, avail_w - right_zone_w);
    const float left_clip_w =
        std::max(0.0f, avail_w - right_zone_w - kZoneGap);

    // Zone 1 (Left): Semantic icon + transient notice OR baseline text.
    const char *zone1_icon = ICON_FA_CIRCLE_CHECK;
    ImVec4 zone1_icon_col = SC::MutedText();
    std::string_view zone1_text =
        ctx.baseline_text.empty() ? std::string_view("Ready")
                                  : ctx.baseline_text;
    if (cached_status_.has_value()) {
      const Severity sev = cached_status_->severity;
      zone1_icon = UI::Widgets::severityIcon(sev);
      zone1_icon_col = UI::Widgets::severityTextColor(sev);
      zone1_text = cached_status_->summary;
    }

    if (left_clip_w > 4.0f) {
      const float zone1_full_w =
          ImGui::CalcTextSize(zone1_icon).x + 6.0f +
          ImGui::CalcTextSize(zone1_text.data(),
                              zone1_text.data() + zone1_text.size())
              .x;

      ImGui::PushClipRect(
          content_min,
          ImVec2(content_min.x + left_clip_w, content_min.y + bar_h), true);
      ImGui::SetCursorPosY(start_cursor_y + vertical_text_offset);
      ImGui::TextColored(zone1_icon_col, "%s", zone1_icon);
      ImGui::SameLine(0.0f, 6.0f);
      ImGui::TextUnformatted(zone1_text.data(),
                             zone1_text.data() + zone1_text.size());
      ImGui::PopClipRect();

      if (zone1_full_w > left_clip_w &&
          ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
          ImGui::IsMouseHoveringRect(
              content_min,
              ImVec2(content_min.x + left_clip_w, content_min.y + inner_h))) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 36.0f);
        ImGui::TextUnformatted(zone1_text.data(),
                               zone1_text.data() + zone1_text.size());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
      }
    }

    // Zone 2 & 3 (Center-Right pills + Far-Right clickable warnings badge).
    float cursor_x = right_zone_start_x;
    ImDrawList *dl = ImGui::GetWindowDrawList();

    if (stream_w > 0.0f) {
      ImGui::SetCursorPos(ImVec2(cursor_x, pill_y));
      const ImVec2 pill_min = ImGui::GetCursorScreenPos();
      const ImVec2 pill_max(pill_min.x + stream_w, pill_min.y + pill_h);
      dl->AddRectFilled(pill_min, pill_max,
                        ImGui::ColorConvertFloat4ToU32(SC::BadgeBg(SC::INFO)),
                        style.FrameRounding);
      dl->AddText(
          ImVec2(pill_min.x + style.FramePadding.x + 4.0f,
                 pill_min.y + pill_text_offset),
          ImGui::ColorConvertFloat4ToU32(SC::InfoText()), stream_text.data(),
          stream_text.data() + stream_text.size());
      ImGui::Dummy(ImVec2(stream_w, pill_h));
      UI::Utils::SetTooltipOnHover(
          "Background sprite streaming is loading tiles for the active view");
      cursor_x += stream_w + pill_gap;
    }

    if (index_w > 0.0f) {
      ImGui::SetCursorPos(ImVec2(cursor_x, pill_y));
      const ImVec2 pill_min = ImGui::GetCursorScreenPos();
      const ImVec2 pill_max(pill_min.x + index_w, pill_min.y + pill_h);
      dl->AddRectFilled(pill_min, pill_max,
                        ImGui::ColorConvertFloat4ToU32(SC::BadgeBg(SC::MUTED)),
                        style.FrameRounding);
      dl->AddText(
          ImVec2(pill_min.x + style.FramePadding.x + 4.0f,
                 pill_min.y + pill_text_offset),
          ImGui::ColorConvertFloat4ToU32(SC::BadgeMutedText()),
          index_text.data(), index_text.data() + index_text.size());
      ImGui::Dummy(ImVec2(index_w, pill_h));
      UI::Utils::SetTooltipOnHover(
          "Building visual similarity index for item replacement suggestions");
      cursor_x += index_w + pill_gap;
    }

    if (fail_w > 0.0f) {
      ImGui::SetCursorPos(ImVec2(cursor_x, pill_y));
      if (renderStatusPillButton(fail_buf.data(), SC::BadgeBg(SC::DANGER),
                                 SC::DangerText(), ImVec2(fail_w, pill_h))) {
        result.failed_sprites_clicked = true;
        result.open_log_drawer_requested = true;
      }
      UI::Utils::SetTooltipOnHover(
          "Some client sprites failed to load. Click to open the session log.");
      cursor_x += fail_w + pill_gap;
    }

    ImGui::SetCursorPos(ImVec2(cursor_x, pill_y));
    const ImVec4 badge_bg =
        (unread_errors > 0u)
            ? SC::BadgeBg(SC::DANGER)
            : ((unread_total > 0u)
                   ? SC::BadgeBg(SC::WARNING)
                   : ImVec4(style.Colors[ImGuiCol_Button].x,
                            style.Colors[ImGuiCol_Button].y,
                            style.Colors[ImGuiCol_Button].z,
                            style.Colors[ImGuiCol_Button].w * 0.45f));
    const ImVec4 badge_text_col =
        (unread_errors > 0u)
            ? SC::DangerText()
            : ((unread_total > 0u) ? SC::WarningText() : SC::BadgeMutedText());
    if (renderStatusPillButton(badge_buf.data(), badge_bg, badge_text_col,
                               ImVec2(badge_w, pill_h))) {
      result.open_log_drawer_requested = true;
    }
    UI::Utils::SetTooltipOnHover(
        unread_errors > 0u
            ? "Click to inspect unread session errors and warnings"
            : (unread_total > 0u
                   ? "Click to inspect unread session warnings and notices"
                   : "Click to open the session feedback log"));
  }
  ImGui::End();
  ImGui::PopStyleVar(3);

  return result;
}

} // namespace MapEditor::Presentation
