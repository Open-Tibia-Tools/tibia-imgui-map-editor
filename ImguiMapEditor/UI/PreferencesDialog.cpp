#include "UI/PreferencesDialog.h"

#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <imgui.h>

namespace MapEditor::UI {

namespace SC = SemanticColors;

PreferencesDialog::PreferencesDialog() = default;
PreferencesDialog::~PreferencesDialog() = default;

void PreferencesDialog::show() {
  should_open_ = true;
  is_open_ = true;
  escape_guard_.reset();
  secondary_client_tab_.refreshPresets();
}

PreferencesDialog::Result PreferencesDialog::render() {
  if (!is_open_ && !should_open_) {
    return Result::None;
  }

  Result result = Result::None;
  const bool focus_on_open = should_open_;
  if (should_open_) {
    should_open_ = false;
    is_open_ = true;
    secondary_client_tab_.onDialogOpened();
  }

  // Capture BEFORE rendering tabs/sub-windows so closing HotkeyEditorModal via
  // Esc can never fall through and double-close PreferencesDialog.
  const bool editor_was_open = hotkeys_tab_.isEditorModalOpen();

  const ImGuiViewport *vp = ImGui::GetMainViewport();
  const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
  const float init_w = std::min(680.0f * dpi, vp->WorkSize.x * 0.92f);
  const float init_h = std::min(520.0f * dpi, vp->WorkSize.y * 0.90f);
  Utils::prepareCenteredDialogWindow(ImVec2(init_w, init_h),
                                     focus_on_open && !editor_was_open,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(540.0f, 420.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  bool keep_open = true;
  bool opened_client_config = false;
  bool close_clicked = false;
  bool esc_close = false;

  if (ImGui::Begin("Preferences###PreferencesDialog", &keep_open,
                   Utils::kWorkDialogWindowFlags)) {
    secondary_client_tab_.onDialogOpened();
    const ImGuiStyle &style = ImGui::GetStyle();

    ImGui::BeginDisabled(editor_was_open);
    renderHeaderBar(opened_client_config);

    const float footer_height =
        ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
    renderTabBar(footer_height);

    close_clicked = renderFooter();
    ImGui::EndDisabled();

    const bool editor_blocking =
        editor_was_open || hotkeys_tab_.isEditorModalOpen();
    esc_close = escape_guard_.consumeEscapeIfSafe(editor_blocking);
  }
  ImGui::End();

  // Render HotkeyEditorModal as a sibling non-docking window outside
  // BeginDisabled so it remains fully interactive while Preferences is dimmed.
  hotkeys_tab_.renderEditorModal();

  const bool editor_still_blocking =
      editor_was_open || hotkeys_tab_.isEditorModalOpen();
  const bool titlebar_x_close =
      !keep_open && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
  if (!editor_still_blocking &&
      (close_clicked || opened_client_config || esc_close ||
       titlebar_x_close)) {
    closeModal(result);
  }

  if (opened_client_config && on_open_client_config_) {
    on_open_client_config_();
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
  Utils::SetActionTooltip(
      static_cast<bool>(on_open_client_config_),
      "Open Client Configuration to add, edit, or test client profiles",
      "Client Configuration is unavailable");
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
      hotkeys_tab_.render(/*render_editor_inline=*/false);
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
  const std::array<Utils::ModalButtonSpec, 1> buttons{{
      {
          .label = ICON_FA_XMARK " Close",
          .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
          .enabled_tooltip = "Close Preferences (Esc)",
      },
  }};
  return Utils::renderPatternAFooter(buttons, nullptr, 110.0f) == 0;
}

void PreferencesDialog::closeModal(Result &result) {
  secondary_client_tab_.onDialogClosed();
  result = Result::Closed;
  is_open_ = false;
  should_open_ = false;
  escape_guard_.reset();
}

} // namespace MapEditor::UI
