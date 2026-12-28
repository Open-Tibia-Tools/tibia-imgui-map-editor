#pragma once

#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <cstddef>
#include <format>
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
 * @brief Renders a paste button if the clipboard contains text.
 *
 * If clicked, it pastes the clipboard content into the provided buffer.
 * This is useful for search/filter input fields.
 *
 * @param buffer The destination buffer for the pasted text.
 * @param buffer_size The size of the destination buffer.
 * @param button_id A unique ID for the button (e.g., "##PasteSearch").
 * @param tooltip The tooltip text to show on hover.
 * @param button_size The size of the button.
 * @return True if the paste button was clicked, false otherwise.
 */
inline bool RenderPasteButton(char *buffer, size_t buffer_size,
                              const char *button_id, const char *tooltip,
                              const ImVec2 &button_size = ImVec2(0, 0)) {
  const char *clipboard = ImGui::GetClipboardText();
  if (clipboard && clipboard[0] != '\0') {
    ImGui::SameLine();
    // Use {}{} to concatenate icon and ID without extra space, allowing caller
    // to handle spacing if needed
    if (ImGui::Button(std::format("{}{}", ICON_FA_PASTE, button_id).c_str(),
                      button_size)) {
      // Safely copy clipboard content into the buffer
      if (buffer_size > 0) {
        *std::format_to_n(buffer, buffer_size - 1, "{}", clipboard).out = '\0';
      }
      return true;
    }
    SetTooltipOnHover(tooltip);
  }
  return false;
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
