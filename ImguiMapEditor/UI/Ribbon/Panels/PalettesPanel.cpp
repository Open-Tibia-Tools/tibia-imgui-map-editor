#include "PalettesPanel.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <imgui_internal.h>

#include "../../../Domain/Palette/Palette.h"
#include "../../../Services/AppSettings.h"
#include "UI/Ribbon/Utils/RibbonUtils.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "UI/Windows/Palettes/HardcodedPaletteFactory.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI::Ribbon {

using namespace Domain::Palette;

PalettesPanel::PalettesPanel(PaletteWindowManager *windowManager,
                             Domain::Palette::PaletteRegistry &paletteRegistry,
                             Services::AppSettings *appSettings)
    : windowManager_(windowManager), paletteRegistry_(&paletteRegistry),
      appSettings_(appSettings) {}

void PalettesPanel::Render() {
  if (!windowManager_) {
    ImGui::TextDisabled("Window manager not available");
    return;
  }

  // Get all palette names from registry (using injected member)
  if (!paletteRegistry_) {
    ImGui::TextDisabled("Palette registry not available");
    return;
  }
  const auto &paletteNames = paletteRegistry_->getPaletteNames();

  if (paletteNames.empty()) {
    ImGui::TextDisabled("No palettes loaded");
    return;
  }

  // Render a button for each dynamic XML palette
  bool first = true;
  for (const auto &paletteName : paletteNames) {
    if (!first) {
      ImGui::SameLine();
    }
    first = false;
    renderPaletteButton(paletteName);
  }

  ImGui::SameLine();
  ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);

  for (const auto &desc : getHardcodedPaletteDescriptors()) {
    if (!windowManager_->isHardcodedPaletteAvailable(desc.id)) {
      continue;
    }
    ImGui::SameLine();
    const std::string fullId = std::string(kHardcodedPalettePrefix) + std::string(desc.id);
    const bool isActive = windowManager_->isPaletteWindowVisible(fullId);
    const std::string label = " " + std::string(desc.displayName);
    const std::string tip = "Open " + std::string(desc.displayName) + " palette";
    Utils::RenderToggleButton(
        desc.icon, isActive, tip.c_str(),
        [this, fullId]() { windowManager_->showOrFocusPalette(fullId); },
        label.c_str());
  }

  ImGui::SameLine();
  const float btnH = ImGui::GetFrameHeight();
  if (ImGui::Button(ICON_FA_PLUS "##NewPalette", ImVec2(btnH, btnH))) {
    windowManager_->createNewPaletteWindow();
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Open an additional palette window");
  }

  // Separator before icon size slider
  ImGui::SameLine();
  ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
  ImGui::SameLine();

  // Icon size slider
  if (appSettings_) {
    ImGui::SetNextItemWidth(100.0f);
    if (ImGui::SliderFloat("##PaletteIconSize", &appSettings_->paletteIconSize,
                           Services::AppSettings::MIN_PALETTE_ICON_SIZE,
                           Services::AppSettings::MAX_PALETTE_ICON_SIZE,
                           "%.0f px")) {
      appSettings_->paletteIconSize = std::round(std::clamp(
          appSettings_->paletteIconSize,
          Services::AppSettings::MIN_PALETTE_ICON_SIZE,
          Services::AppSettings::MAX_PALETTE_ICON_SIZE));
      if (appSettings_->paletteViewMode == Services::PaletteViewMode::List) {
        appSettings_->paletteViewMode = Services::PaletteViewMode::Grid;
        windowManager_->persistSettings();
      }
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      windowManager_->persistSettings();
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Palette icon size");
    }
  }
}

void PalettesPanel::renderPaletteButton(const std::string &paletteName) {
  bool isActive = windowManager_->isPaletteWindowVisible(paletteName);

  // Use generic palette icon - could be customized per palette if needed
  const char *icon = ICON_FA_PALETTE;

  // Truncate long names for button label
  std::string label = " " + paletteName;
  if (label.length() > 15) {
    label = " " + paletteName.substr(0, 12) + "...";
  }

  std::string tooltip = "Open " + paletteName;

  Utils::RenderToggleButton(
      icon, isActive, tooltip.c_str(),
      [this, &paletteName]() {
        windowManager_->togglePaletteWindow(paletteName);
      },
      label.c_str());
}

} // namespace MapEditor::UI::Ribbon
