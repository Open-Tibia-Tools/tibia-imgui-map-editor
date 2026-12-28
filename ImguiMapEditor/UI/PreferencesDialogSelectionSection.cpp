#include "PreferencesDialog.h"
#include "Domain/SelectionSettings.h"
#include "Services/BrushSettingsService.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <imgui.h>

namespace MapEditor {
namespace UI {

void PreferencesDialog::renderSelectionSection() {
  if (!ImGui::CollapsingHeader(ICON_FA_ARROW_POINTER " Selection",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  if (!selection_settings_) {
    ImGui::TextDisabled("Selection settings are unavailable.");
    ImGui::Spacing();
    return;
  }

  auto applyIfChanged = [this](bool changed) {
    if (changed && on_apply_settings_) {
      on_apply_settings_();
    }
  };
  const float btn_h = ImGui::GetFrameHeight();

  applyIfChanged(ImGui::Checkbox(
      "Highlight hover target in Selection mode",
      &selection_settings_->hover_highlight));
  Utils::SetTooltipOnHover(
      "Highlight the entity under the cursor in Selection mode (uses the "
      "active Highlighting & Previews style).");

  applyIfChanged(ImGui::Checkbox(
      "Compensate multi-floor selection",
      &selection_settings_->compensated));
  Utils::SetTooltipOnHover(
      "Compensate diagonal floor parallax when selecting across multiple "
      "floors.");

  applyIfChanged(ImGui::Checkbox(
      "Treat border items as ground",
      &selection_settings_->border_is_ground));
  Utils::SetTooltipOnHover(
      "Selecting or deselecting a ground border item also includes the ground "
      "and border items on that tile.");

  applyIfChanged(ImGui::Checkbox(
      "Merge move (preserve destination items)",
      &selection_settings_->merge_move));
  Utils::SetTooltipOnHover(
      "Preserve existing items on destination tiles when drag-moving a "
      "selection.");

  applyIfChanged(ImGui::Checkbox(
      "Merge paste (preserve destination items)",
      &selection_settings_->merge_paste));
  Utils::SetTooltipOnHover(
      "Preserve existing items on destination tiles when pasting clipboard "
      "contents.");

  applyIfChanged(ImGui::Checkbox(
      "Auto-borderize after drag move",
      &selection_settings_->borderize_drag));
  Utils::SetTooltipOnHover(
      "Automatically re-border affected tiles after drag-moving a selection. "
      "Requires Auto-Border (A) to be enabled.");

  ImGui::Indent();
  ImGui::BeginDisabled(!selection_settings_->borderize_drag);
  int drag_limit =
      std::clamp(selection_settings_->borderize_drag_threshold, 1, 10000);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("Drag borderize tile limit##BorderizeDragLimit",
                       &drag_limit, 1, 10000, "%d tiles")) {
    selection_settings_->borderize_drag_threshold = drag_limit;
  }
  if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) {
    on_apply_settings_();
  }
  Utils::SetTooltipOnHover(
      "Skip automatic drag auto-bordering when moving more tiles than this "
      "limit.",
      ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::EndDisabled();
  ImGui::Unindent();

  applyIfChanged(ImGui::Checkbox(
      "Auto-borderize after paste",
      &selection_settings_->borderize_paste));
  Utils::SetTooltipOnHover(
      "Automatically re-border affected tiles after pasting a selection. "
      "Requires Auto-Border (A) to be enabled.");

  if (brush_settings_ && !brush_settings_->getAutoBorder() &&
      (selection_settings_->borderize_drag ||
       selection_settings_->borderize_paste)) {
    ImGui::TextDisabled(
        "Auto-Border (A) is currently OFF - drag/paste auto-border is paused.");
  }

  static constexpr const char *kMagicWandModes[] = {"Viewport",
                                                    "Connected Neighbours"};
  int wand_mode = std::clamp(selection_settings_->magic_wand_mode, 0, 1);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::Combo("Magic Wand mode##SelectionMagicWandMode", &wand_mode,
                   kMagicWandModes, 2)) {
    selection_settings_->magic_wand_mode = wand_mode;
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  Utils::SetTooltipOnHover(
      "Use Tab and click an entity to select matching items across the "
      "visible viewport or only connected neighbours.");

  static constexpr const char *kToolShortcutModes[] = {
      "Toggle (On/Off)", "Press & Hold"};
  int shortcut_mode =
      selection_settings_->tool_shortcuts_press_to_hold ? 1 : 0;
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::Combo("Magic Wand (Tab) & Bucket (Ctrl+D)##SelectionToolShortcutMode",
                   &shortcut_mode, kToolShortcutModes, 2)) {
    selection_settings_->tool_shortcuts_press_to_hold = (shortcut_mode == 1);
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  Utils::SetTooltipOnHover(
      "Choose whether Tab (Magic Wand) and Ctrl+D (Bucket Fill) toggle "
      "on/off (default) or stay active only while held.");

  ImGui::Spacing();
  applyIfChanged(ImGui::Checkbox(
      "Constrain Magic Wand to room (inside walls)",
      &selection_settings_->magic_wand_constrain_to_room));
  Utils::SetTooltipOnHover(
      "Keep Magic Wand selections inside the enclosing walls and doors "
      "(applies to both modes). Ground selections include ground beneath "
      "the room walls; WallBrush selections are exempt.");

  applyIfChanged(ImGui::Checkbox(
      "Match visually similar items in Magic Wand",
      &selection_settings_->magic_wand_visual_similarity));
  Utils::SetTooltipOnHover(
      "Also match items with a similar sprite color palette within "
      "the same category (e.g. brick walls with muddy variants, or stone walls "
      "with stone railings).");

  ImGui::Indent();
  ImGui::BeginDisabled(!selection_settings_->magic_wand_visual_similarity);
  int visual_threshold = std::clamp(
      selection_settings_->magic_wand_visual_similarity_threshold, 50, 95);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("Similarity threshold##SelectionMagicWandVisualThreshold",
                       &visual_threshold, 50, 95, "%d%%")) {
    selection_settings_->magic_wand_visual_similarity_threshold =
        visual_threshold;
  }
  if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) {
    on_apply_settings_();
  }
  Utils::SetTooltipOnHover(
      "Minimum color palette similarity required to match another item "
      "(higher = stricter, default 75%).",
      ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::SameLine();
  if (ImGui::Button(ICON_FA_ROTATE_LEFT "##ResetMagicWandVisualThreshold",
                    ImVec2(btn_h, btn_h))) {
    selection_settings_->magic_wand_visual_similarity_threshold = 75;
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  Utils::SetTooltipOnHover("Reset similarity threshold to default (75%)",
                           ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::EndDisabled();
  ImGui::Unindent();

  ImGui::Spacing();
}

} // namespace UI
} // namespace MapEditor
