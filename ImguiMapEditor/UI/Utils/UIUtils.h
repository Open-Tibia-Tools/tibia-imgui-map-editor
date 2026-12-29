#pragma once

#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <cstddef>
#include <imgui.h>
#include <initializer_list>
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
 * Drains a deferred modal popup close off Dear ImGui's OpenPopupStack when
 * a dialog was reset outside its BeginPopupModal scope (e.g. on tab switch).
 */
inline void drainPendingPopupModalClose(
    std::string &pendingTitle,
    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoResize) {
  if (pendingTitle.empty()) {
    return;
  }
  if (ImGui::BeginPopupModal(pendingTitle.c_str(), nullptr, flags)) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  pendingTitle.clear();
}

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
 * Renders a Pattern A right-aligned equal-width [OK] [Cancel] dialog footer
 * with accent primary CTA and subtle bordered Cancel button.
 */
[[nodiscard]] OkCancelFooterResult
renderOkCancelFooter(const OkCancelFooterOptions &opts = {});

} // namespace MapEditor::UI::Utils
