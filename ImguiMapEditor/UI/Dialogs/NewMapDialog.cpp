#include "NewMapDialog.h"
#include "Core/Config.h"
#include "Domain/OtbmVersion.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cfloat>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void NewMapDialog::initialize(Services::ClientVersionRegistry *registry) {
  panel_.initialize(registry);
}

void NewMapDialog::show() {
  visible_ = true;
  state_ = {};
  state_.description = "Made with Tibia Imgui Map Editor!";
  state_.detected_fluid_mapping = detected_fluid_mapping_;
  panel_.reset();
}

void NewMapDialog::render() {
  if (!visible_) {
    return;
  }

  ImGui::OpenPopup("New Map##EditorModal");

  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  const float default_w = std::max(Config::UI::NEW_MAP_DIALOG_W, 760.0f);
  const float default_h = std::max(Config::UI::NEW_MAP_DIALOG_H, 430.0f);
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(default_w, default_h), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(
      ImVec2(Config::UI::NEW_MAP_DIALOG_W, Config::UI::NEW_MAP_DIALOG_H),
      ImVec2(FLT_MAX, FLT_MAX));

  ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 8.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);

  if (ImGui::BeginPopupModal("New Map##EditorModal", nullptr,
                             ImGuiWindowFlags_None)) {
    {
      Typography::ScopedFont body_font(Typography::Role::Body);

      // Content area: fill all space minus footer
      const float footer_h = ImGui::GetFrameHeightWithSpacing() +
                             ImGui::GetStyle().ItemSpacing.y * 2.0f;
      float content_h = ImGui::GetContentRegionAvail().y - footer_h;
      if (content_h < 100.0f) {
        content_h = 100.0f;
      }

      // === TABS + CONTENT ===
      if (ImGui::BeginChild("##content", ImVec2(0.0f, content_h),
                            ImGuiChildFlags_None)) {
        if (ImGui::BeginTabBar("##NewMapTabs")) {
          if (ImGui::BeginTabItem("OTBM")) {
            ImGui::Spacing();
            panel_.render(state_);
            ImGui::EndTabItem();
          }

          if (ImGui::BeginTabItem("SEC")) {
            ImGui::Spacing();
            ImGui::TextColored(SC::TextDim(), ICON_FA_CLOCK " Coming soon");
            ImGui::Spacing();
            ImGui::TextColored(SC::TextDim(),
                               "SEC format support is not yet implemented.");
            ImGui::EndTabItem();
          }

          ImGui::EndTabBar();
        }
      }
      ImGui::EndChild();

      // === FOOTER: Pattern A [Create Map] [Cancel] ===
      ImGui::Separator();

      const ImGuiStyle &style = ImGui::GetStyle();
      const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
      const char *create_label = ICON_FA_CHECK " Create Map";
      const char *cancel_label = ICON_FA_XMARK " Cancel";
      const float button_width = std::max(
          Config::UI::MODAL_BUTTON_W,
          std::max(ImGui::CalcTextSize(create_label).x,
                   ImGui::CalcTextSize(cancel_label).x) +
              pad_x);
      const float button_height = ImGui::GetFrameHeight();
      const ImVec2 button_size(button_width, button_height);
      const float spacing = 10.0f;
      const float total_width = button_width * 2.0f + spacing;
      const float start_x =
          std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width);
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

      const bool can_create =
          !state_.map_name.empty() &&
          (state_.selected_client_index != 0 ||
           state_.selected_template_index >= 0);

      // Primary CTA first on left: Create Map
      ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
      ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
      ImGui::BeginDisabled(!can_create);
      if (ImGui::Button(create_label, button_size) && can_create) {
        state_.otbm_version =
            Domain::toRawOtbmVersion(state_.format_profile.otbm_version);
        visible_ = false;
        if (on_confirm_) {
          on_confirm_(state_);
        }
        state_ = {};
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndDisabled();
      ImGui::PopStyleColor(4);

      if (!can_create &&
          ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (state_.map_name.empty()) {
          ImGui::SetTooltip("Enter a map name");
        } else {
          ImGui::SetTooltip("Select a client version first");
        }
      }

      ImGui::SameLine(0.0f, spacing);

      // Neutral dismissal last on right: Cancel
      if (ImGui::Button(cancel_label, button_size)) {
        visible_ = false;
        state_ = {};
        ImGui::CloseCurrentPopup();
      }

      if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        visible_ = false;
        state_ = {};
        ImGui::CloseCurrentPopup();
      }
    }
    ImGui::EndPopup();
  }

  ImGui::PopStyleVar(3);
}

} // namespace UI
} // namespace MapEditor
