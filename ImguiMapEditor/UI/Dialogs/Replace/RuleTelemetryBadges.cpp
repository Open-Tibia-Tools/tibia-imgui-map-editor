#include "UI/Dialogs/Replace/RuleTelemetryBadges.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"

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

struct BadgeSpec {
  std::array<char, 32> label{};
  size_t label_len = 0u;
  std::array<char, 192> tooltip{};
  ImVec4 accent{};
  ImVec4 text_color{};
  bool muted = false;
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
                                   std::array<BadgeSpec, 3> &out) {
  size_t count = 0u;

  const bool is_dup =
      hasFlag(telemetry.flags, RuleDiagnosticFlags::DuplicateSource) ||
      hasFlag(telemetry.flags, RuleDiagnosticFlags::ShadowedSource);
  if (is_dup) {
    BadgeSpec &b = out[count++];
    const bool shadowed =
        hasFlag(telemetry.flags, RuleDiagnosticFlags::ShadowedSource);
    if (telemetry.duplicate_with_row >= 0) {
      const int row_num = telemetry.duplicate_with_row + 1;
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
  if (is_gnd) {
    BadgeSpec &b = out[count++];
    b.label_len = formatInto(b.label, "!GND");
    *std::format_to_n(
         b.tooltip.data(), b.tooltip.size() - 1u,
         "Ground / non-ground mismatch: replacing ground with non-ground (or "
         "vice versa) migrates the item between tile ground and item stack.")
         .out = '\0';
    b.accent = SC::DANGER;
    b.text_color = SC::DangerText();
  }

  if (telemetry.hits_known) {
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
      b.text_color = SC::TextDim();
      b.muted = true;
    }
  } else if (scope == ReplaceScope::AllMap) {
    BadgeSpec &b = out[count++];
    b.label_len = formatInto(b.label, "? hits");
    *std::format_to_n(
         b.tooltip.data(), b.tooltip.size() - 1u,
         "All Map dry-run counts are on-demand. Click the Count toolbar "
         "button to scan.")
         .out = '\0';
    b.accent = SC::MUTED;
    b.text_color = SC::TextDim();
    b.muted = true;
  }

  return count;
}

[[nodiscard]] float measureBadgeWidth(const BadgeSpec &badge) {
  const ImVec2 text_sz = ImGui::CalcTextSize(
      badge.label.data(), badge.label.data() + badge.label_len);
  return std::ceil(text_sz.x + kBadgePadX * 2.0f);
}

void drawBadge(const BadgeSpec &badge, int id) {
  const ImVec2 text_sz = ImGui::CalcTextSize(
      badge.label.data(), badge.label.data() + badge.label_len);
  const float w = std::ceil(text_sz.x + kBadgePadX * 2.0f);
  const float h = std::ceil(text_sz.y + kBadgePadY * 2.0f);

  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::PushID(id);
  ImGui::InvisibleButton("##telemetry_badge", ImVec2(w, h));
  const bool hovered = ImGui::IsItemHovered();
  ImGui::PopID();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 p_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 p_max(p_min.x + w, p_min.y + h);

  const ImVec4 bg_col = badge.muted ? SC::FieldTint(badge.accent, 0.08f)
                                    : SC::BadgeBg(badge.accent);
  const ImVec4 border_col =
      badge.muted ? ImGui::GetStyleColorVec4(ImGuiCol_Border)
                  : ImVec4(badge.text_color.x, badge.text_color.y,
                           badge.text_color.z, hovered ? 0.85f : 0.45f);

  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(bg_col),
                    kBadgeRounding);
  dl->AddRect(p_min, p_max, ImGui::ColorConvertFloat4ToU32(border_col),
              kBadgeRounding, 0, 1.0f);
  dl->AddText(
      ImVec2(std::floor(p_min.x + kBadgePadX), std::floor(p_min.y + kBadgePadY)),
      ImGui::ColorConvertFloat4ToU32(badge.text_color), badge.label.data(),
      badge.label.data() + badge.label_len);

  if (hovered && badge.tooltip[0] != '\0') {
    Utils::SetTooltipOnHover(badge.tooltip.data());
  }
}

} // namespace

float RuleTelemetryBadges::measureWidth(const RuleRowTelemetry &telemetry,
                                        ReplaceScope scope) {
  std::array<BadgeSpec, 3> badges{};
  const size_t count = collectBadges(telemetry, scope, badges);
  if (count == 0u) {
    return 0.0f;
  }

  Typography::ScopedFont small_font(Typography::Role::Small);
  float total = 0.0f;
  for (size_t i = 0; i < count; ++i) {
    total += measureBadgeWidth(badges[i]);
    if (i + 1u < count) {
      total += kBadgeGap;
    }
  }
  return total;
}

void RuleTelemetryBadges::render(const RuleRowTelemetry &telemetry,
                                 ReplaceScope scope) {
  std::array<BadgeSpec, 3> badges{};
  const size_t count = collectBadges(telemetry, scope, badges);
  if (count == 0u) {
    return;
  }

  Typography::ScopedFont small_font(Typography::Role::Small);
  for (size_t i = 0; i < count; ++i) {
    if (i > 0u) {
      ImGui::SameLine(0.0f, kBadgeGap);
    }
    drawBadge(badges[i], static_cast<int>(i));
  }
}

} // namespace MapEditor::UI::Dialogs
