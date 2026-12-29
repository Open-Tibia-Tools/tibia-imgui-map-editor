#include "UI/Preferences/PreferencesBrushSection.h"

#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <imgui.h>

namespace MapEditor::UI {

void PreferencesBrushSection::render(const PreferencesEditorContext &ctx) const {
  if (!ImGui::CollapsingHeader(ICON_FA_PAINTBRUSH " Brushes",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  if (ctx.app_settings) {
    renderPaletteAnimationControl(ctx);
  }

  if (!ctx.brush_settings) {
    ImGui::TextDisabled("Brush settings are unavailable.");
    ImGui::Spacing();
    return;
  }

  renderBrushBehaviorOptions(ctx);
  ImGui::Spacing();
}

void PreferencesBrushSection::renderPaletteAnimationControl(
    const PreferencesEditorContext &ctx) const {
  static constexpr std::array<const char *, 3> kAnimModes = {
      "Off", "On Hover", "Always"};
  int mode_idx =
      std::clamp(static_cast<int>(ctx.app_settings->uiAnimationMode), 0, 2);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::Combo("Palette Icon Animation", &mode_idx, kAnimModes.data(),
                   static_cast<int>(kAnimModes.size()))) {
    ctx.app_settings->uiAnimationMode = static_cast<UiAnimationMode>(mode_idx);
    ctx.notifySettingsChanged();
  }
  ImGui::Spacing();
}

void PreferencesBrushSection::renderBrushBehaviorOptions(
    const PreferencesEditorContext &ctx) const {
  auto *brush_settings = ctx.brush_settings;
  auto renderBrushCheckbox = [&](const char *label, bool value, auto setter,
                                 const char *tooltip) {
    if (ImGui::Checkbox(label, &value)) {
      (brush_settings->*setter)(value);
      ctx.notifySettingsChanged();
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("%s", tooltip);
    }
  };

  renderBrushCheckbox(
      "Eraser leaves unique items", brush_settings->getEraserLeaveUniqueItems(),
      &Services::BrushSettingsService::setEraserLeaveUniqueItems,
      "Preserve complex items (containers with contents, action/unique "
      "IDs, text, teleports, charges), borders on left-drag, and complex "
      "ground on Ctrl-drag for Eraser and Doodad brushes.");

  renderBrushCheckbox(
      "Erase matching carpet only", brush_settings->getCarpetBrushEraseLike(),
      &Services::BrushSettingsService::setCarpetBrushEraseLike,
      "ON (default): Ctrl-erasing removes only items belonging to the "
      "active carpet brush.\n"
      "OFF (RME legacy): Ctrl-erasing with a carpet brush removes any "
      "carpet item on the tile.");

  renderBrushCheckbox(
      "Erase matching doodad only", brush_settings->getDoodadBrushEraseLike(),
      &Services::BrushSettingsService::setDoodadBrushEraseLike,
      "ON (default): Ctrl-erasing removes only items belonging to the "
      "active doodad brush (non-doodad ground/wall items are always "
      "protected).\n"
      "OFF (RME legacy): Ctrl-erasing with a doodad brush removes any "
      "doodad item on the tile.");

  renderBrushCheckbox(
      "Stack carpets (no merge)", brush_settings->getCarpetStackMode(),
      &Services::BrushSettingsService::setCarpetStackMode,
      "ON (default): Each carpet stroke builds an independent layer on top "
      "without merging with or erasing existing carpets (Ctrl-erase peels "
      "off the top layer).\n"
      "OFF (RME legacy): Painting merges with same carpet and replaces "
      "other carpets.\n"
      "Tip: Hold Alt while painting to temporarily invert this setting.");

  renderBrushCheckbox(
      "House brush removes moveable items",
      brush_settings->getHouseBrushRemoveItems(),
      &Services::BrushSettingsService::setHouseBrushRemoveItems,
      "Automatically remove moveable non-ground items from tiles painted "
      "with the House brush.");

  renderBrushCheckbox(
      "Auto-assign door ID", brush_settings->getAutoAssignDoorId(),
      &Services::BrushSettingsService::setAutoAssignDoorId,
      "Automatically assign unique door IDs (1-255) to doors inside houses "
      "when painting with the House brush or placing house doors, and clear "
      "door IDs when erasing house tiles.");
}

} // namespace MapEditor::UI
