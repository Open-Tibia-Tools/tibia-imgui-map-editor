#include "UI/Utils/UIUtils.h"

#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include <algorithm>
#include <imgui.h>

namespace MapEditor::UI::Utils {

OkCancelFooterResult renderOkCancelFooter(const OkCancelFooterOptions &opts) {
  namespace SC = SemanticColors;
  OkCancelFooterResult result{};

  const ImGuiStyle &style = ImGui::GetStyle();
  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  const char *ok_label = opts.ok_label ? opts.ok_label : ICON_FA_CHECK " OK";
  const char *cancel_label = opts.cancel_label ? opts.cancel_label : "Cancel";
  const float button_width = std::max(
      Config::UI::MODAL_BUTTON_W,
      std::max(ImGui::CalcTextSize(ok_label).x,
               ImGui::CalcTextSize(cancel_label).x) +
          pad_x);
  const float spacing = style.ItemSpacing.x;
  const float total_width = button_width * 2.0f + spacing;
  const float start_x =
      std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width);

  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

  if (opts.ok_disabled) {
    ImGui::BeginDisabled(true);
  }
  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  if (ImGui::Button(ok_label, ImVec2(button_width, 0.0f))) {
    result.ok_clicked = true;
  }
  ImGui::PopStyleColor(4);
  if (opts.ok_disabled) {
    ImGui::EndDisabled();
  }
  if (opts.ok_tooltip && opts.ok_tooltip[0] != '\0') {
    SetTooltipOnHover(opts.ok_tooltip, ImGuiHoveredFlags_AllowWhenDisabled);
  }

  ImGui::SameLine(0.0f, spacing);

  ImVec4 cancel_bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
  cancel_bg.w *= 0.45f;
  ImGui::PushStyleColor(ImGuiCol_Button, cancel_bg);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  if (ImGui::Button(cancel_label, ImVec2(button_width, 0.0f))) {
    result.cancel_clicked = true;
  }
  ImGui::PopStyleVar(1);
  ImGui::PopStyleColor(1);
  if (opts.cancel_tooltip && opts.cancel_tooltip[0] != '\0') {
    SetTooltipOnHover(opts.cancel_tooltip);
  }

  return result;
}

} // namespace MapEditor::UI::Utils
