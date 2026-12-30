#include "NewMapDialog.h"
#include "Core/Config.h"
#include "Domain/OtbmVersion.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <imgui.h>
#include <string_view>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void NewMapDialog::initialize(Services::ClientVersionRegistry *registry) {
  panel_.initialize(registry);
}

void NewMapDialog::show() {
  visible_ = true;
  should_focus_ = true;
  escape_guard_.reset();
  state_ = {};
  state_.description = "Made with Tibia Imgui Map Editor!";
  state_.detected_fluid_mapping = detected_fluid_mapping_;
  panel_.reset();
}

void NewMapDialog::render() {
  if (!visible_) {
    return;
  }

  const bool focus_on_open = should_focus_;
  should_focus_ = false;

  const float default_w = std::max(Config::UI::NEW_MAP_DIALOG_W, 760.0f);
  const float default_h = std::max(Config::UI::NEW_MAP_DIALOG_H, 480.0f);
  Utils::prepareCenteredDialogWindow(ImVec2(default_w, default_h),
                                     focus_on_open, ImGuiCond_Appearing,
                                     ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(
      ImVec2(Config::UI::NEW_MAP_DIALOG_W, Config::UI::NEW_MAP_DIALOG_H),
      ImVec2(FLT_MAX, FLT_MAX));

  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);

  bool keep_open = true;
  if (ImGui::Begin("New Map##EditorModal", &keep_open,
                   Utils::kWorkDialogWindowFlags)) {
    {
      Typography::ScopedFont body_font(Typography::Role::Body);

      // Content area: fill all space minus footer
      const float footer_h = ImGui::GetFrameHeightWithSpacing() +
                             ImGui::GetStyle().ItemSpacing.y * 2.0f;
      float content_h = ImGui::GetContentRegionAvail().y - footer_h;
      if (content_h < 100.0f) {
        content_h = 100.0f;
      }

      bool on_sec_tab = false;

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
            on_sec_tab = true;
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

      const bool can_create =
          !on_sec_tab && !state_.map_name.empty() &&
          (state_.selected_client_index != 0 ||
           state_.selected_template_index >= 0);
      const std::string_view create_disabled_reason =
          on_sec_tab
              ? std::string_view("SEC map creation is not yet implemented")
              : (state_.map_name.empty()
                     ? std::string_view("Enter a map name")
                     : std::string_view("Select a client version first"));

      const std::array<Utils::ModalButtonSpec, 2> footer_buttons{{
          {
              .label = ICON_FA_CHECK " Create Map",
              .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
              .disabled = !can_create,
              .enabled_tooltip = "Create new map with the selected settings",
              .disabled_tooltip = create_disabled_reason,
          },
          {
              .label = ICON_FA_XMARK " Cancel",
              .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
              .enabled_tooltip = "Cancel without creating a map (Esc)",
          },
      }};

      constexpr float kSpacing = 10.0f;
      const int clicked = Utils::renderPatternAFooter(
          footer_buttons, nullptr, Config::UI::MODAL_BUTTON_W, kSpacing);
      const bool esc_cancel = escape_guard_.consumeEscapeIfSafe();
      if (clicked == 0) {
        state_.otbm_version =
            Domain::toRawOtbmVersion(state_.format_profile.otbm_version);
        visible_ = false;
        escape_guard_.reset();
        if (on_confirm_) {
          on_confirm_(state_);
        }
        state_ = {};
      } else if (clicked == 1 || esc_cancel) {
        visible_ = false;
        escape_guard_.reset();
        state_ = {};
      }
    }
  }
  ImGui::End();
  ImGui::PopStyleVar(3);

  if (visible_ && !keep_open &&
      !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
    visible_ = false;
    escape_guard_.reset();
    state_ = {};
  }
}

} // namespace UI
} // namespace MapEditor
