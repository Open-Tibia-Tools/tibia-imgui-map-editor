#pragma once

#include "Core/Feedback/IFeedbackSink.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>


namespace MapEditor::UI::Utils {

/**
 * Helper to set a tooltip if the previous item is hovered.
 * Reduces code duplication for simple tooltips.
 */
inline void
SetTooltipOnHover(std::string_view text,
                  ImGuiHoveredFlags flags = ImGuiHoveredFlags_None) {
  const ImGuiHoveredFlags mouse_flags =
      (flags & ImGuiHoveredFlags_ForTooltip)
          ? flags
          : (flags | ImGuiHoveredFlags_NoNavOverride);
  if (ImGui::IsItemHovered(mouse_flags)) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::EndTooltip();
  }
}

/**
 * Shows an explanatory hover tooltip on the previous item both when enabled
 * and when disabled (always passing AllowWhenDisabled | NoNavOverride).
 * Displays `disabled_reason` when `!enabled` and `enabled_tip` when `enabled`.
 */
inline void SetActionTooltip(bool enabled, std::string_view enabled_tip,
                             std::string_view disabled_reason = {}) {
  const std::string_view text = enabled ? enabled_tip : disabled_reason;
  if (text.empty()) {
    return;
  }
  constexpr ImGuiHoveredFlags kFlags =
      ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_NoNavOverride;
  if (ImGui::IsItemHovered(kFlags)) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::EndTooltip();
  }
}

/**
 * Returns the effective Dear ImGui window/popup ID portion of a label
 * (the substring starting at "###" when present, otherwise the full string).
 */
[[nodiscard]] inline std::string_view
effectiveImGuiWindowId(std::string_view label) noexcept {
  const size_t pos = label.find("###");
  return (pos == std::string_view::npos) ? label : label.substr(pos);
}

[[nodiscard]] inline bool
sameImGuiWindowId(std::string_view a, std::string_view b) noexcept {
  if (a.empty() || b.empty()) {
    return false;
  }
  return effectiveImGuiWindowId(a) == effectiveImGuiWindowId(b);
}

/**
 * Drains a deferred modal popup close off Dear ImGui's OpenPopupStack when
 * a dialog was reset outside its BeginPopupModal scope (e.g. on tab switch).
 * Defers draining while the viewport is minimized (0x0) so the popup is never
 * orphaned on restore.
 */
inline void drainPendingPopupModalClose(
    std::string &pendingTitle,
    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoResize) {
  if (pendingTitle.empty()) {
    return;
  }
  const ImVec2 display_size = ImGui::GetIO().DisplaySize;
  if (display_size.x <= 0.0f || display_size.y <= 0.0f) {
    return;
  }
  if (ImGui::BeginPopupModal(pendingTitle.c_str(), nullptr, flags)) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  pendingTitle.clear();
}

/**
 * Standard window flags for centered, non-docking work/form dialogs so they
 * sit cleanly beneath top-most system BeginPopupModal layers
 * (FeedbackModalHost, ProgressModal) without popup-stack eviction deadlocks.
 */
inline constexpr ImGuiWindowFlags kWorkDialogWindowFlags =
    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking |
    ImGuiWindowFlags_NoSavedSettings;

/**
 * Centers a non-docking dialog window inside the main viewport work area,
 * clamping any non-zero initial dimensions to fit and optionally focusing it
 * on the opening frame.
 */
inline void prepareCenteredDialogWindow(ImVec2 initial_size,
                                        bool focus_on_open = false,
                                        ImGuiCond pos_cond = ImGuiCond_Appearing,
                                        ImGuiCond size_cond = ImGuiCond_Appearing) {
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  const ImVec2 work = vp->WorkSize;
  ImVec2 clamped = initial_size;
  if (clamped.x > 0.0f && work.x > 0.0f) {
    clamped.x = std::min(clamped.x, work.x * 0.94f);
  }
  if (clamped.y > 0.0f && work.y > 0.0f) {
    clamped.y = std::min(clamped.y, work.y * 0.92f);
  }
  ImGui::SetNextWindowPos(vp->GetCenter(), pos_cond, ImVec2(0.5f, 0.5f));
  if (clamped.x > 0.0f || clamped.y > 0.0f) {
    ImGui::SetNextWindowSize(clamped, size_cond);
  }
  if (focus_on_open) {
    ImGui::SetNextWindowFocus();
  }
}

/**
 * Guards Esc-to-close inside non-docking work dialogs so pressing Esc to
 * dismiss an overlapping popup/combo/modal or active input never falls through
 * and closes the underlying dialog on the same frame.
 */
struct DialogEscapeGuard {
  bool popup_or_active_prev_frame = false;

  [[nodiscard]] bool consumeEscapeIfSafe(bool extra_block = false) noexcept {
    const bool popup_or_active_now =
        extra_block || ImGui::IsAnyItemActive() ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const bool should_close =
        !ImGui::IsWindowAppearing() && !popup_or_active_now &&
        !popup_or_active_prev_frame &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    popup_or_active_prev_frame = popup_or_active_now;
    return should_close;
  }

  void reset() noexcept { popup_or_active_prev_frame = false; }
};

struct OkCancelFooterOptions {
  const char *ok_label = ICON_FA_CHECK " OK";
  const char *cancel_label = "Cancel";
  const char *ok_tooltip = "Save changes (Enter)";
  const char *cancel_tooltip = "Discard changes (Esc)";
  bool ok_disabled = false;
};

struct OkCancelFooterResult {
  bool ok_clicked = false;
  bool cancel_clicked = false;
};

/**
 * Shared Pattern A grouped dialog/modal CTA cluster helpers:
 * compute uniform sibling width, right-align the cluster, and style
 * primary/accent, neutral secondary, and subtle bordered dismiss actions.
 */
[[nodiscard]] float
computeClusterButtonWidth(std::initializer_list<const char *> labels,
                          float min_width = 96.0f, float extra_pad = 16.0f);

void alignRightCluster(size_t button_count, float button_width,
                       float spacing = -1.0f);

[[nodiscard]] bool renderAccentButton(const char *label, const ImVec4 &accent,
                                      ImVec2 size, bool disabled = false);

[[nodiscard]] bool renderNeutralButton(const char *label, ImVec2 size,
                                       bool disabled = false);

[[nodiscard]] bool renderSubtleDismissButton(const char *label, ImVec2 size,
                                             bool disabled = false);

/**
 * Escapes `##` sequences inside dynamic ImGui labels (filenames, profile names)
 * by separating adjacent `#` characters so Dear ImGui neither hides the rest of
 * the label nor collides with an explicit `###` ID suffix, while staying 100%
 * ASCII-safe across all fonts.
 */
[[nodiscard]] std::string escapeImGuiLabel(std::string_view text);

enum class ModalButtonEmphasis : uint8_t {
  PrimaryAccent,
  DestructiveAccent,
  WarningAccent,
  SecondaryNeutral,
  SubtleDismiss,
};

struct ModalButtonSpec {
  const char *label = "";
  ModalButtonEmphasis emphasis = ModalButtonEmphasis::SecondaryNeutral;
  bool disabled = false;
  std::string_view enabled_tooltip{};
  std::string_view disabled_tooltip{};
};

/**
 * Computes the minimum modal window width (including WindowPadding and borders)
 * required to render a Pattern A right-aligned equal-width button cluster
 * without clipping at the active font size.
 */
[[nodiscard]] float
computePatternAFooterMinWidth(std::span<const ModalButtonSpec> buttons,
                              float min_button_width = 96.0f,
                              float spacing = -1.0f);

/**
 * Renders a Pattern A right-aligned equal-width/height modal button cluster
 * with semantic button emphasis and hover tooltips (including when disabled).
 * Optionally writes the minimum required modal width into `out_min_width`.
 * Returns the 0-based index of the clicked button, or -1 if none was clicked.
 */
[[nodiscard]] int
renderPatternAFooter(std::span<const ModalButtonSpec> buttons,
                     float *out_min_width = nullptr,
                     float min_button_width = 96.0f, float spacing = -1.0f);

[[nodiscard]] const char *
severityIcon(Core::UserFeedback::Severity severity) noexcept;

[[nodiscard]] ImVec4
severityTextColor(Core::UserFeedback::Severity severity);

/**
 * Compact inline severity notice (icon + optional title + wrapped text +
 * optional small inline action button). Returns true if the action button was
 * clicked.
 */
[[nodiscard]] bool
renderInlineNotice(Core::UserFeedback::Severity severity,
                   std::string_view message, std::string_view title = {},
                   std::string_view action_label = {},
                   std::string_view action_tooltip = {});

/**
 * Renders a Pattern A right-aligned equal-width [OK] [Cancel] dialog footer
 * with accent primary CTA and subtle bordered Cancel button.
 */
[[nodiscard]] OkCancelFooterResult
renderOkCancelFooter(const OkCancelFooterOptions &opts = {});

} // namespace MapEditor::UI::Utils
