// Prevent GLFW from including OpenGL headers (glad provides them)
#define GLFW_INCLUDE_NONE
#include "PreferencesDialog.h"
#include "Services/AppSettings.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void PreferencesDialog::renderTypographySection() {
  if (!ImGui::CollapsingHeader(ICON_FA_FONT " Typography",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  ImGui::TextUnformatted("UI Font Size (Verdana)");

  const int min_pt = static_cast<int>(Typography::MIN_BASE_SIZE);
  const int max_pt = static_cast<int>(Typography::MAX_BASE_SIZE);
  const int default_pt = static_cast<int>(Typography::DEFAULT_BASE_SIZE);
  const float current_size =
      app_settings_ ? app_settings_->getUiFontSize() : Typography::getBaseSize();
  int font_pt = std::clamp(static_cast<int>(std::lround(current_size)),
                           min_pt, max_pt);

  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("##UiFontSize", &font_pt, min_pt, max_pt, "%d pt")) {
    const float next_size = static_cast<float>(font_pt);
    if (app_settings_) {
      app_settings_->setUiFontSize(next_size);
    }
    Typography::setBaseSize(next_size);
  }
  if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) {
    on_apply_settings_();
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(font_pt == default_pt);
  if (ImGui::Button(ICON_FA_ROTATE_LEFT " Reset##UiFontSizeReset")) {
    if (app_settings_) {
      app_settings_->setUiFontSize(Typography::DEFAULT_BASE_SIZE);
    }
    Typography::setBaseSize(Typography::DEFAULT_BASE_SIZE);
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Reset UI font size to default (%d pt)", default_pt);
  }

  const int small_pt = static_cast<int>(
      std::lround(Typography::getSize(Typography::Role::Small)));
  const int body_pt = static_cast<int>(
      std::lround(Typography::getSize(Typography::Role::Body)));
  const int title_pt = static_cast<int>(
      std::lround(Typography::getSize(Typography::Role::Title)));

  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextColored(SC::MutedText(),
                       "Verdana | Small %d pt | Default %d pt | Title %d pt",
                       small_pt, body_pt, title_pt);
  }

  ImGui::Spacing();
  if (ImGui::BeginChild("##TypographyPreview", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(SC::MutedText(),
                         "Small (%d pt) - secondary metadata and hints",
                         small_pt);
    }
    ImGui::Text("Default (%d pt) - body text, menus, buttons, inputs, tables",
                body_pt);
    {
      Typography::ScopedFont title_font(Typography::Role::Title);
      ImGui::TextColored(SC::HeaderText(),
                         "Title (%d pt) - primary headings",
                         title_pt);
    }
  }
  ImGui::EndChild();
  ImGui::Spacing();
}

void PreferencesDialog::renderIngamePreviewSection() {
  if (!app_settings_) {
    return;
  }
  if (!ImGui::CollapsingHeader(ICON_FA_GAMEPAD " Ingame Preview",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  int fade_ms = std::clamp(app_settings_->previewFloorFadeMs, 0, 1000);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("Floor Fade##PreviewFloorFade", &fade_ms, 0, 1000, "%d ms")) {
    app_settings_->previewFloorFadeMs = fade_ms;
  }
  if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) {
    on_apply_settings_();
  }
  Utils::SetTooltipOnHover("Duration of smooth floor fade transitions in Ingame Preview.");

  int shade_pct = std::clamp(app_settings_->previewUndergroundShadePercent, 0, 100);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("Underground Shade##PreviewUndergroundShade", &shade_pct, 0, 100, "%d%%")) {
    app_settings_->previewUndergroundShadePercent = shade_pct;
  }
  if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) {
    on_apply_settings_();
  }
  Utils::SetTooltipOnHover("Darkness overlay over lower underground floors in Ingame Preview.");
  ImGui::Spacing();
}

} // namespace UI
} // namespace MapEditor
