#include "UI/Dialogs/Properties/MapPropertiesDialog.h"

#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cfloat>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void MapPropertiesDialog::open(
    const Services::Properties::MapPropertyEdit &edit,
    const Services::Properties::MapMetadataSummary &metadata,
    bool is_supported) {
  edit_ = edit;
  metadata_ = metadata;
  is_supported_ = is_supported;
  is_open_ = true;
  just_opened_ = true;
}

MapPropertiesDialog::Result MapPropertiesDialog::render() {
  if (!is_open_) {
    return Result::None;
  }

  constexpr float kSupportedH = Config::UI::NEW_MAP_DIALOG_H + 50.0f;
  constexpr float kUnsupportedW = 420.0f;
  constexpr float kUnsupportedH = 148.0f;

  if (just_opened_) {
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    const ImVec2 init_size =
        is_supported_
            ? ImVec2(Config::UI::NEW_MAP_DIALOG_W, kSupportedH)
            : ImVec2(kUnsupportedW, kUnsupportedH);
    ImGui::SetNextWindowSize(init_size, ImGuiCond_Always);
    ImGui::SetNextWindowFocus();
    just_opened_ = false;
  }

  if (is_supported_) {
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(Config::UI::NEW_MAP_DIALOG_W, kSupportedH),
        ImVec2(FLT_MAX, FLT_MAX));
  } else {
    ImGui::SetNextWindowSizeConstraints(ImVec2(kUnsupportedW, kUnsupportedH),
                                        ImVec2(640.0f, 320.0f));
  }

  Result result = Result::None;
  bool open_flag = is_open_;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking;

  if (ImGui::Begin("Map Properties###MapPropertiesDialog", &open_flag, flags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    const ImGuiStyle &style = ImGui::GetStyle();
    const float btn_pad_x = style.FramePadding.x * 2.0f + 16.0f;

    if (!is_supported_) {
      ImGui::Spacing();
      ImGui::TextColored(SC::WarningText(), "%s", ICON_FA_TRIANGLE_EXCLAMATION);
      ImGui::SameLine();
      ImGui::TextWrapped(
          "Map properties are not supported for SEC maps.");
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      const char *close_label = "Close";
      const float button_width = std::max(
          Config::UI::MODAL_BUTTON_W,
          ImGui::CalcTextSize(close_label).x + btn_pad_x);
      const float start_x =
          std::max(0.0f, ImGui::GetContentRegionAvail().x - button_width);
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);
      if (ImGui::Button(close_label, ImVec2(button_width, 0.0f))) {
        result = Result::Cancelled;
      }
      Utils::SetTooltipOnHover("Close window (Esc)");

      if (result == Result::None &&
          ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsAnyItemActive() &&
          !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
          ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        result = Result::Cancelled;
      }
    } else {
      const float footer_h =
          ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
      const float content_h =
          std::max(140.0f, ImGui::GetContentRegionAvail().y - footer_h);

      MapPropertiesPanel::RenderResult panel_res{};
      if (ImGui::BeginChild("##MapPropsContent", ImVec2(0.0f, content_h),
                            ImGuiChildFlags_None)) {
        panel_res = panel_.render(edit_, metadata_);
      }
      ImGui::EndChild();

      // Pattern A right-aligned equal-width footer: [OK] [Cancel]
      ImGui::Separator();
      ImGui::Spacing();

      const char *ok_label = ICON_FA_CHECK " OK";
      const char *cancel_label = "Cancel";
      const float button_width = std::max(
          Config::UI::MODAL_BUTTON_W,
          std::max(ImGui::CalcTextSize(ok_label).x,
                   ImGui::CalcTextSize(cancel_label).x) +
              btn_pad_x);
      const float spacing = style.ItemSpacing.x;
      const float total_width = button_width * 2.0f + spacing;
      const float start_x =
          std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width);
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

      ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
      ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
      if (ImGui::Button(ok_label, ImVec2(button_width, 0.0f))) {
        result = Result::Confirmed;
      }
      ImGui::PopStyleColor(4);
      Utils::SetTooltipOnHover("Apply map properties (Enter)");

      ImGui::SameLine(0.0f, spacing);

      ImVec4 cancel_bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
      cancel_bg.w *= 0.45f;
      ImGui::PushStyleColor(ImGuiCol_Button, cancel_bg);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
      if (ImGui::Button(cancel_label, ImVec2(button_width, 0.0f))) {
        result = Result::Cancelled;
      }
      ImGui::PopStyleVar(1);
      ImGui::PopStyleColor(1);
      Utils::SetTooltipOnHover("Discard changes (Esc)");

      // Keyboard shortcuts (focused, no popup open)
      if (result == Result::None &&
          ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        const bool enter_pressed = ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                                   ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
        if (!ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
          result = Result::Cancelled;
        } else if (enter_pressed &&
                   (!panel_res.multiline_text_active ||
                    ImGui::GetIO().KeyCtrl)) {
          result = Result::Confirmed;
        }
      }
    }
  }
  ImGui::End();

  if (!open_flag && result == Result::None) {
    result = Result::Cancelled;
  }

  if (result != Result::None) {
    is_open_ = false;
    just_opened_ = false;
  }

  return result;
}

} // namespace UI
} // namespace MapEditor
