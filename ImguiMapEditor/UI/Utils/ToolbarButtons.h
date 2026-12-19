#pragma once

#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include <concepts>
#include <imgui.h>

namespace MapEditor::UI::Utils {

namespace detail {

struct SquareButtonDrawResult {
  bool clicked = false;
  ImVec2 rect_min{0.0f, 0.0f};
  ImVec2 rect_max{0.0f, 0.0f};
};

inline SquareButtonDrawResult renderSquareIconButtonImpl(
    const char *id, const char *icon, const char *tooltip, bool active,
    bool disabled, const ImVec4 &active_color, float size) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float sz = (size > 0.0f) ? size : ImGui::GetFrameHeight();

  if (disabled) {
    ImGui::BeginDisabled(true);
  }
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                      ImVec2(0.0f, style.FramePadding.y));
  if (active) {
    ImGui::PushStyleColor(ImGuiCol_Button, active_color);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          SemanticColors::Lighten(active_color, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          SemanticColors::Darken(active_color, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_Text,
                          SemanticColors::AccentButtonText(active_color));
  }

  ImGui::PushID(id ? id : "");
  const bool clicked = ImGui::Button(icon ? icon : "", ImVec2(sz, sz));
  const ImVec2 rect_min = ImGui::GetItemRectMin();
  const ImVec2 rect_max = ImGui::GetItemRectMax();
  ImGui::PopID();

  if (active) {
    ImGui::PopStyleColor(4);
  }
  ImGui::PopStyleVar(1);
  if (disabled) {
    ImGui::EndDisabled();
  }

  if (tooltip && tooltip[0] != '\0') {
    SetTooltipOnHover(tooltip, ImGuiHoveredFlags_AllowWhenDisabled);
  }
  return SquareButtonDrawResult{clicked, rect_min, rect_max};
}

} // namespace detail

// Renders a uniform square icon-only compact toolbar button.
// Uses ImGui::GetFrameHeight() when size <= 0.0f, SemanticColors::AccentButtonText
// for high-contrast active icons across all 16 themes, and AllowWhenDisabled
// hover tooltips.
inline bool RenderSquareIconButton(
    const char *id, const char *icon, const char *tooltip, bool active = false,
    bool disabled = false,
    const ImVec4 &active_color = SemanticColors::INFO, float size = 0.0f) {
  return detail::renderSquareIconButtonImpl(id, icon, tooltip, active, disabled,
                                            active_color, size)
      .clicked;
}

// Renders a square icon-only toolbar button that opens popup_id on click.
// Returns true on the frame the button was clicked.
inline bool RenderSquareMenuButton(
    const char *id, const char *icon, const char *tooltip, const char *popup_id,
    bool active = false, bool disabled = false,
    const ImVec4 &active_color = SemanticColors::INFO, float size = 0.0f) {
  const bool popup_open =
      (popup_id != nullptr && popup_id[0] != '\0' && ImGui::IsPopupOpen(popup_id));
  const auto res = detail::renderSquareIconButtonImpl(
      id, icon, tooltip, active || popup_open, disabled, active_color, size);
  if (res.clicked && popup_id != nullptr && popup_id[0] != '\0') {
    ImGui::OpenPopup(popup_id);
  }
  return res.clicked;
}

// Renders a square icon-only toolbar button with an anchored popup menu below it.
// Invokes render_menu() inside BeginPopup/EndPopup and returns true while open.
template <std::invocable MenuFn>
inline bool RenderSquareMenuButton(
    const char *id, const char *icon, const char *tooltip, const char *popup_id,
    MenuFn &&render_menu, bool active = false, bool disabled = false,
    const ImVec4 &active_color = SemanticColors::INFO, float size = 0.0f) {
  const bool valid_popup = (popup_id != nullptr && popup_id[0] != '\0');
  const bool popup_open = valid_popup && ImGui::IsPopupOpen(popup_id);
  const auto res = detail::renderSquareIconButtonImpl(
      id, icon, tooltip, active || popup_open, disabled, active_color, size);
  if (res.clicked && valid_popup) {
    ImGui::OpenPopup(popup_id);
  }
  if (!valid_popup) {
    return false;
  }
  if (res.clicked || popup_open) {
    ImGui::SetNextWindowPos(ImVec2(res.rect_min.x, res.rect_max.y + 2.0f),
                            ImGuiCond_Appearing);
  }
  if (ImGui::BeginPopup(popup_id)) {
    render_menu();
    ImGui::EndPopup();
    return true;
  }
  return false;
}

} // namespace MapEditor::UI::Utils
