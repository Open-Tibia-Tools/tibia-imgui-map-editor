#include "UI/PreferencesDialog.h"

#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cfloat>
#include <imgui.h>

namespace MapEditor::UI {

namespace SC = SemanticColors;

PreferencesDialog::PreferencesDialog() = default;
PreferencesDialog::~PreferencesDialog() = default;

void PreferencesDialog::show() {
  should_open_ = true;
  secondary_client_tab_.refreshPresets();
}

PreferencesDialog::Result PreferencesDialog::render() {
  Result result = Result::None;

  if (should_open_) {
    ImGui::OpenPopup("Preferences###PreferencesDialog");
    should_open_ = false;
    is_open_ = true;
    secondary_client_tab_.onDialogOpened();
  }

  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(640, 500), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(540, 420),
                                      ImVec2(FLT_MAX, FLT_MAX));

  if (ImGui::BeginPopupModal("Preferences###PreferencesDialog", &is_open_, 0)) {
    secondary_client_tab_.onDialogOpened();
    const ImGuiStyle &style = ImGui::GetStyle();
    bool opened_client_config = false;

    renderHeaderBar(opened_client_config);

    const float footer_height =
        ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
    renderTabBar(footer_height);

    const bool close_clicked = renderFooter();
    if (close_clicked || opened_client_config || shouldCloseOnEscape()) {
      closeModal(result);
    }

    ImGui::EndPopup();

    if (opened_client_config && on_open_client_config_) {
      on_open_client_config_();
    }
  } else if (is_open_) {
    secondary_client_tab_.onDialogClosed();
    is_open_ = false;
    result = Result::Closed;
  }

  return result;
}

void PreferencesDialog::renderHeaderBar(bool &opened_client_config) const {
  const ImGuiStyle &style = ImGui::GetStyle();
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::HeaderText(), ICON_FA_GEAR " Preferences");

  const char *manage_label = ICON_FA_SLIDERS " Manage Clients...";
  const float manage_w =
      ImGui::CalcTextSize(manage_label).x + style.FramePadding.x * 2.0f + 8.0f;
  ImGui::SameLine(std::max(
      0.0f,
      ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - manage_w));
  ImGui::BeginDisabled(!on_open_client_config_);
  if (ImGui::Button(manage_label, ImVec2(manage_w, 0))) {
    opened_client_config = true;
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      on_open_client_config_
          ? "Open Client Configuration to add, edit, or test client profiles"
          : "Client Configuration is unavailable",
      ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::Separator();
  ImGui::Spacing();
}

void PreferencesDialog::renderTabBar(float footer_height) {
  if (!ImGui::BeginTabBar("PreferencesTabs")) {
    return;
  }

  if (ImGui::BeginTabItem(ICON_FA_PEN " Editor")) {
    const float body_h =
        std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_height);
    if (ImGui::BeginChild("##PrefsEditorBody", ImVec2(0, body_h),
                          ImGuiChildFlags_None)) {
      const PreferencesEditorContext editor_ctx{
          .app_settings = app_settings_,
          .view_settings = view_settings_,
          .selection_settings = selection_settings_,
          .brush_settings = brush_settings_,
          .theme_ptr = theme_ptr_,
          .on_apply_settings = &on_apply_settings_,
      };
      editor_tab_.render(editor_ctx);
    }
    ImGui::EndChild();
    ImGui::EndTabItem();
  }

  if (ImGui::BeginTabItem(ICON_FA_KEYBOARD " Hotkeys")) {
    const float body_h =
        std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_height);
    if (ImGui::BeginChild("##PrefsHotkeysBody", ImVec2(0, body_h),
                          ImGuiChildFlags_None)) {
      hotkeys_tab_.render();
    }
    ImGui::EndChild();
    ImGui::EndTabItem();
  }

  if (ImGui::BeginTabItem(ICON_FA_CLONE " Secondary Client")) {
    const float body_h =
        std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_height);
    if (ImGui::BeginChild("##PrefsSecondaryBody", ImVec2(0, body_h),
                          ImGuiChildFlags_None)) {
      secondary_client_tab_.render();
    }
    ImGui::EndChild();
    ImGui::EndTabItem();
  }

  ImGui::EndTabBar();
}

bool PreferencesDialog::renderFooter() const {
  ImGui::Separator();
  ImGui::Spacing();
  constexpr float kButtonWidth = 110.0f;
  ImGui::SetCursorPosX(
      ImGui::GetCursorPosX() +
      std::max(0.0f, (ImGui::GetContentRegionAvail().x - kButtonWidth) * 0.5f));
  return ImGui::Button(ICON_FA_CHECK " Close", ImVec2(kButtonWidth, 0));
}

bool PreferencesDialog::shouldCloseOnEscape() const {
  return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
         !ImGui::IsAnyItemActive() && !hotkeys_tab_.isEditorModalOpen() &&
         ImGui::IsKeyPressed(ImGuiKey_Escape);
}

void PreferencesDialog::closeModal(Result &result) {
  secondary_client_tab_.onDialogClosed();
  result = Result::Closed;
  ImGui::CloseCurrentPopup();
  is_open_ = false;
}

} // namespace MapEditor::UI
