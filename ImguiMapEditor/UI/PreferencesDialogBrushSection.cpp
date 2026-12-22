// Prevent GLFW from including OpenGL headers (glad provides them)
#define GLFW_INCLUDE_NONE
#include "PreferencesDialog.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <imgui.h>

namespace MapEditor {
namespace UI {

void PreferencesDialog::renderBrushesSection() {
  if (!ImGui::CollapsingHeader(ICON_FA_PAINTBRUSH " Brushes",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  if (app_settings_) {
    static constexpr const char *kAnimModes[] = {"Off", "On Hover", "Always"};
    int mode_idx =
        std::clamp(static_cast<int>(app_settings_->uiAnimationMode), 0, 2);
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::Combo("Palette Icon Animation", &mode_idx, kAnimModes, 3)) {
      app_settings_->uiAnimationMode = static_cast<UiAnimationMode>(mode_idx);
      if (on_apply_settings_) {
        on_apply_settings_();
      }
    }
    ImGui::Spacing();
  }

  if (!brush_settings_) {
    ImGui::TextDisabled("Brush settings are unavailable.");
    ImGui::Spacing();
    return;
  }

  bool eraserLeaveUnique = brush_settings_->getEraserLeaveUniqueItems();
  if (ImGui::Checkbox("Eraser leaves unique items", &eraserLeaveUnique)) {
    brush_settings_->setEraserLeaveUniqueItems(eraserLeaveUnique);
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "Preserve complex items (containers with contents, action/unique "
        "IDs, text, teleports, charges), borders on left-drag, and complex "
        "ground on Ctrl-drag for Eraser and Doodad brushes.");
  }

  bool houseRemoveItems = brush_settings_->getHouseBrushRemoveItems();
  if (ImGui::Checkbox("House brush removes moveable items", &houseRemoveItems)) {
    brush_settings_->setHouseBrushRemoveItems(houseRemoveItems);
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "Automatically remove moveable non-ground items from tiles painted "
        "with the House brush.");
  }

  bool autoAssignDoorId = brush_settings_->getAutoAssignDoorId();
  if (ImGui::Checkbox("Auto-assign door ID", &autoAssignDoorId)) {
    brush_settings_->setAutoAssignDoorId(autoAssignDoorId);
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "Automatically assign unique door IDs (1-255) to doors inside houses "
        "when painting with the House brush or placing house doors, and clear "
        "door IDs when erasing house tiles.");
  }

  ImGui::Spacing();
}

} // namespace UI
} // namespace MapEditor
