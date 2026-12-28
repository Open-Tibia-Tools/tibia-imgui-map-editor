#include "NewMapDialog.h"
#include "Core/Config.h"
#include "Domain/OtbmVersion.h"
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
  const float default_h = std::max(Config::UI::NEW_MAP_DIALOG_H, 480.0f);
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

      constexpr const char *kCreateLabel = ICON_FA_CHECK " Create Map";
      constexpr const char *kCancelLabel = ICON_FA_XMARK " Cancel";
      constexpr float kSpacing = 10.0f;
      const float button_width = Utils::computeClusterButtonWidth(
          {kCreateLabel, kCancelLabel}, Config::UI::MODAL_BUTTON_W);
      const ImVec2 button_size(button_width, ImGui::GetFrameHeight());
      Utils::alignRightCluster(2u, button_width, kSpacing);

      const bool can_create =
          !state_.map_name.empty() &&
          (state_.selected_client_index != 0 ||
           state_.selected_template_index >= 0);

      // Primary CTA first on left: Create Map
      if (Utils::renderAccentButton(kCreateLabel, SC::INFO, button_size,
                                    !can_create)) {
        state_.otbm_version =
            Domain::toRawOtbmVersion(state_.format_profile.otbm_version);
        visible_ = false;
        if (on_confirm_) {
          on_confirm_(state_);
        }
        state_ = {};
        ImGui::CloseCurrentPopup();
      }

      if (!can_create) {
        Utils::SetTooltipOnHover(state_.map_name.empty()
                                     ? "Enter a map name"
                                     : "Select a client version first",
                                 ImGuiHoveredFlags_AllowWhenDisabled);
      }

      ImGui::SameLine(0.0f, kSpacing);

      // Subtle dismissal last on right: Cancel
      if (Utils::renderSubtleDismissButton(kCancelLabel, button_size)) {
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
