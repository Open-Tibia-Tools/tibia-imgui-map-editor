#include "UI/Dialogs/Replace/RuleTelemetryBadges.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
using Domain::Replace::hasFlag;
using Domain::Replace::ReplaceScope;
using Domain::Replace::RuleDiagnosticFlags;
using Domain::Replace::RuleRowTelemetry;

constexpr float kBadgePadX = 5.0f;
constexpr float kBadgePadY = 2.0f;
constexpr float kBadgeGap = 4.0f;
constexpr float kBadgeRounding = 3.0f;
constexpr size_t kMaxBadgesPerRow = 5u;

struct BadgeSpec {
  std::array<char, 32> label{};
  size_t label_len = 0u;
  std::array<char, 192> tooltip{};
  ImVec4 accent{};
  ImVec4 text_color{};
  bool muted = false;
  bool clickable_dry_run = false;
};

[[nodiscard]] size_t formatInto(std::array<char, 32> &dst,
                                std::string_view text) noexcept {
  const size_t n = std::min(text.size(), dst.size() - 1u);
  for (size_t i = 0; i < n; ++i) {
    dst[i] = text[i];
  }
  dst[n] = '\0';
  return n;
}

[[nodiscard]] size_t collectBadges(const RuleRowTelemetry &telemetry,
                                   ReplaceScope scope,
                                   Domain::Replace::RuleAction action,
                                   std::array<BadgeSpec, kMaxBadgesPerRow> &out) {
  size_t count = 0u;

  const bool is_dup =
      hasFlag(telemetry.flags, RuleDiagnosticFlags::DuplicateSource) ||
      hasFlag(telemetry.flags, RuleDiagnosticFlags::ShadowedSource);
  if (is_dup && count < out.size()) {
    BadgeSpec &b = out[count++];
    const bool shadowed =
        hasFlag(telemetry.flags, RuleDiagnosticFlags::ShadowedSource);
    if (telemetry.duplicate_with_row.has_value()) {
      const size_t row_num = *telemetry.duplicate_with_row + 1u;
      const auto res = std::format_to_n(b.label.data(), b.label.size() - 1u,
                                        "DUP #{}", row_num);
      *res.out = '\0';
      b.label_len = static_cast<size_t>(res.out - b.label.data());
      if (shadowed) {
        *std::format_to_n(
             b.tooltip.data(), b.tooltip.size() - 1u,
             "Shadowed source: Rule #{} defines the same source later (last "
             "rule wins).",
             row_num)
             .out = '\0';
      } else {
        *std::format_to_n(
             b.tooltip.data(), b.tooltip.size() - 1u,
             "Duplicate source shared with Rule #{} (last matching rule wins).",
             row_num)
             .out = '\0';
      }
    } else {
      b.label_len = formatInto(b.label, "DUP");
      *std::format_to_n(
           b.tooltip.data(), b.tooltip.size() - 1u,
           "Duplicate source item detected (last matching rule wins).")
           .out = '\0';
    }
    b.accent = SC::WARNING;
    b.text_color = SC::WarningText();
  }

  const bool is_gnd =
      telemetry.ground_mismatch ||
      hasFlag(telemetry.flags, RuleDiagnosticFlags::GroundMismatch);
  if (is_gnd && count < out.size()) {
    BadgeSpec &b = out[count++];
    b.label_len = formatInto(b.label, "!GND");
    if (action == Domain::Replace::RuleAction::Add) {
      *std::format_to_n(
           b.tooltip.data(), b.tooltip.size() - 1u,
           "Add rules ignore Ground targets so existing ground tiles are not "
           "overwritten.")
           .out = '\0';
    } else {
      *std::format_to_n(
           b.tooltip.data(), b.tooltip.size() - 1u,
           "Ground / non-ground mismatch: replacing ground with non-ground "
           "(or vice versa) migrates the item between tile ground and item "
           "stack.")
           .out = '\0';
    }
    b.accent = SC::DANGER;
    b.text_color = SC::DangerText();
  }

  if (hasFlag(telemetry.flags, RuleDiagnosticFlags::ZeroProbability) &&
      count < out.size()) {
    BadgeSpec &b = out[count++];
    b.label_len = formatInto(b.label, "0%");
    *std::format_to_n(
         b.tooltip.data(), b.tooltip.size() - 1u,
         "All replacement targets have 0% chance - this rule will never "
         "replace any items.")
         .out = '\0';
    b.accent = SC::WARNING;
    b.text_color = SC::WarningText();
  }

  if (hasFlag(telemetry.flags, RuleDiagnosticFlags::IncompleteRule) &&
      count < out.size()) {
    BadgeSpec &b = out[count++];
    b.label_len = formatInto(b.label, "NO TARGET");
    *std::format_to_n(
         b.tooltip.data(), b.tooltip.size() - 1u,
         "Incomplete rule: add at least one source and replacement target "
         "(or switch to Remove mode).")
         .out = '\0';
    b.accent = SC::MUTED;
    b.text_color = SC::BadgeMutedText();
    b.muted = true;
  }

  if (telemetry.hits_known && count < out.size()) {
    BadgeSpec &b = out[count++];
    const auto res =
        std::format_to_n(b.label.data(), b.label.size() - 1u, "{} {}",
                         telemetry.potential_hits,
                         telemetry.potential_hits == 1u ? "hit" : "hits");
    *res.out = '\0';
    b.label_len = static_cast<size_t>(res.out - b.label.data());
    *std::format_to_n(
         b.tooltip.data(), b.tooltip.size() - 1u,
         "Up to {} potential match(es) in current scope before probability "
         "rolls.",
         telemetry.potential_hits)
         .out = '\0';
    if (telemetry.potential_hits > 0u) {
      b.accent = SC::INFO;
      b.text_color = SC::InfoText();
    } else {
      b.accent = SC::MUTED;
      b.text_color = SC::BadgeMutedText();
      b.muted = true;
    }
  } else if (scope == ReplaceScope::AllMap && count < out.size()) {
    BadgeSpec &b = out[count++];
    b.label_len = formatInto(b.label, "? hits");
    *std::format_to_n(
         b.tooltip.data(), b.tooltip.size() - 1u,
         "All Map dry-run counts are on-demand. Click to scan matches in All "
         "Map scope.")
         .out = '\0';
    b.accent = SC::MUTED;
    b.text_color = SC::BadgeMutedText();
    b.muted = true;
    b.clickable_dry_run = true;
  }

  return count;
}

void drawBadge(const BadgeSpec &badge, int id, float row_h,
               ReplaceActionList *actions_out) {
  const ImVec2 text_sz = ImGui::CalcTextSize(
      badge.label.data(), badge.label.data() + badge.label_len);
  const float w = std::ceil(text_sz.x + kBadgePadX * 2.0f);
  const float pill_h = std::ceil(text_sz.y + kBadgePadY * 2.0f);
  const float hit_h = std::max(row_h, pill_h);
  const float y_off = std::floor(std::max(0.0f, (hit_h - pill_h) * 0.5f));

  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::PushID(id);
  const bool clicked = ImGui::InvisibleButton("##telemetry_badge", ImVec2(w, hit_h));
  const bool hovered = ImGui::IsItemHovered();
  ImGui::PopID();

  const bool clickable = badge.clickable_dry_run && actions_out != nullptr;
  if (clickable && hovered) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  }
  if (clickable && clicked) {
    actions_out->push_back(TriggerManualDryRunCountAction{});
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 p_min(std::floor(pos.x), std::floor(pos.y + y_off));
  const ImVec2 p_max(p_min.x + w, p_min.y + pill_h);

  const ImVec4 bg_col =
      (clickable && hovered)
          ? SC::FieldTint(SC::INFO, 0.16f)
          : (badge.muted ? SC::FieldTint(badge.accent, 0.08f)
                         : SC::BadgeBg(badge.accent));
  const ImVec4 border_col =
      (clickable && hovered)
          ? SC::InfoText()
          : (badge.muted ? ImGui::GetStyleColorVec4(ImGuiCol_Border)
                         : ImVec4(badge.text_color.x, badge.text_color.y,
                                  badge.text_color.z, hovered ? 0.85f : 0.45f));
  const ImVec4 fg_col =
      (clickable && hovered) ? SC::InfoText() : badge.text_color;

  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(bg_col),
                    kBadgeRounding);
  dl->AddRect(p_min, p_max, ImGui::ColorConvertFloat4ToU32(border_col),
              kBadgeRounding, 0, 1.0f);
  dl->AddText(
      ImVec2(std::floor(p_min.x + kBadgePadX), std::floor(p_min.y + kBadgePadY)),
      ImGui::ColorConvertFloat4ToU32(fg_col), badge.label.data(),
      badge.label.data() + badge.label_len);

  if (hovered && badge.tooltip[0] != '\0') {
    Utils::SetTooltipOnHover(badge.tooltip.data());
  }
}

} // namespace

void RuleTelemetryBadges::render(const RuleRowTelemetry &telemetry,
                                 ReplaceScope scope,
                                 Domain::Replace::RuleAction action,
                                 bool same_line_before, float same_line_spacing,
                                 ReplaceActionList *actions_out) {
  std::array<BadgeSpec, kMaxBadgesPerRow> badges{};
  const size_t count = collectBadges(telemetry, scope, action, badges);
  if (count == 0u) {
    return;
  }

  if (same_line_before) {
    ImGui::SameLine(0.0f, same_line_spacing);
  }
  const float row_h = ImGui::GetFrameHeight();
  Typography::ScopedFont small_font(Typography::Role::Small);
  for (size_t i = 0; i < count; ++i) {
    if (i > 0u) {
      ImGui::SameLine(0.0f, kBadgeGap);
    }
    drawBadge(badges[i], static_cast<int>(i), row_h, actions_out);
  }
}

} // namespace MapEditor::UI::Dialogs
