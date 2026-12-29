#include "UI/Preferences/PreferencesSelectionSection.h"

#include "Domain/SelectionSettings.h"
#include "Services/BrushSettingsService.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <imgui.h>

namespace MapEditor::UI {

namespace {

void notifyIfChanged(bool changed, const PreferencesEditorContext &ctx) {
  if (changed) {
    ctx.notifySettingsChanged();
  }
}

} // namespace

void PreferencesSelectionSection::render(
    const PreferencesEditorContext &ctx) const {
  if (!ImGui::CollapsingHeader(ICON_FA_ARROW_POINTER " Selection",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  if (!ctx.selection_settings) {
    ImGui::TextDisabled("Selection settings are unavailable.");
    ImGui::Spacing();
    return;
  }

  auto &settings = *ctx.selection_settings;
  renderCoreOptions(settings, ctx);
  renderAutoBorderOptions(settings, ctx);
  renderMagicWandOptions(settings, ctx);
  ImGui::Spacing();
}

void PreferencesSelectionSection::renderCoreOptions(
    Domain::SelectionSettings &settings,
    const PreferencesEditorContext &ctx) const {
  notifyIfChanged(ImGui::Checkbox("Highlight hover target in Selection mode",
                                  &settings.hover_highlight),
                  ctx);
  Utils::SetTooltipOnHover(
      "Highlight the entity under the cursor in Selection mode (uses the "
      "active Highlighting & Previews style).");

  notifyIfChanged(
      ImGui::Checkbox("Compensate multi-floor selection", &settings.compensated),
      ctx);
  Utils::SetTooltipOnHover(
      "Compensate diagonal floor parallax when selecting across multiple "
      "floors.");

  notifyIfChanged(ImGui::Checkbox("Treat border items as ground",
                                  &settings.border_is_ground),
                  ctx);
  Utils::SetTooltipOnHover(
      "Selecting or deselecting a ground border item also includes the ground "
      "and border items on that tile.");

  notifyIfChanged(ImGui::Checkbox("Merge move (preserve destination items)",
                                  &settings.merge_move),
                  ctx);
  Utils::SetTooltipOnHover(
      "Preserve existing items on destination tiles when drag-moving a "
      "selection.");

  notifyIfChanged(ImGui::Checkbox("Merge paste (preserve destination items)",
                                  &settings.merge_paste),
                  ctx);
  Utils::SetTooltipOnHover(
      "Preserve existing items on destination tiles when pasting clipboard "
      "contents.");
}

void PreferencesSelectionSection::renderAutoBorderOptions(
    Domain::SelectionSettings &settings,
    const PreferencesEditorContext &ctx) const {
  notifyIfChanged(ImGui::Checkbox("Auto-borderize after drag move",
                                  &settings.borderize_drag),
                  ctx);
  Utils::SetTooltipOnHover(
      "Automatically re-border affected tiles after drag-moving a selection. "
      "Requires Auto-Border (A) to be enabled.");

  ImGui::Indent();
  ImGui::BeginDisabled(!settings.borderize_drag);
  int drag_limit = std::clamp(settings.borderize_drag_threshold, 1, 10000);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("Drag borderize tile limit##BorderizeDragLimit",
                       &drag_limit, 1, 10000, "%d tiles")) {
    settings.borderize_drag_threshold = drag_limit;
  }
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Skip automatic drag auto-bordering when moving more tiles than this "
      "limit.",
      ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::EndDisabled();
  ImGui::Unindent();

  notifyIfChanged(
      ImGui::Checkbox("Auto-borderize after paste", &settings.borderize_paste),
      ctx);
  Utils::SetTooltipOnHover(
      "Automatically re-border affected tiles after pasting a selection. "
      "Requires Auto-Border (A) to be enabled.");

  if (ctx.brush_settings && !ctx.brush_settings->getAutoBorder() &&
      (settings.borderize_drag || settings.borderize_paste)) {
    ImGui::TextDisabled(
        "Auto-Border (A) is currently OFF - drag/paste auto-border is paused.");
  }
}

void PreferencesSelectionSection::renderMagicWandOptions(
    Domain::SelectionSettings &settings,
    const PreferencesEditorContext &ctx) const {
  const float btn_h = ImGui::GetFrameHeight();

  static constexpr std::array<const char *, 2> kMagicWandModes = {
      "Viewport", "Connected Neighbours"};
  int wand_mode = std::clamp(settings.magic_wand_mode, 0, 1);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::Combo("Magic Wand mode##SelectionMagicWandMode", &wand_mode,
                   kMagicWandModes.data(),
                   static_cast<int>(kMagicWandModes.size()))) {
    settings.magic_wand_mode = wand_mode;
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Use Tab and click an entity to select matching items across the "
      "visible viewport or only connected neighbours.");

  static constexpr std::array<const char *, 2> kToolShortcutModes = {
      "Toggle (On/Off)", "Press & Hold"};
  int shortcut_mode = settings.tool_shortcuts_press_to_hold ? 1 : 0;
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::Combo(
          "Magic Wand (Tab) & Bucket (Ctrl+D)##SelectionToolShortcutMode",
          &shortcut_mode, kToolShortcutModes.data(),
          static_cast<int>(kToolShortcutModes.size()))) {
    settings.tool_shortcuts_press_to_hold = (shortcut_mode == 1);
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Choose whether Tab (Magic Wand) and Ctrl+D (Bucket Fill) toggle "
      "on/off (default) or stay active only while held.");

  ImGui::Spacing();
  notifyIfChanged(
      ImGui::Checkbox("Constrain Magic Wand to room (inside walls)",
                      &settings.magic_wand_constrain_to_room),
      ctx);
  Utils::SetTooltipOnHover(
      "Keep Magic Wand selections inside the enclosing walls and doors "
      "(applies to both modes). Ground selections include ground beneath "
      "the room walls; WallBrush selections are exempt.");

  notifyIfChanged(
      ImGui::Checkbox("Match visually similar items in Magic Wand",
                      &settings.magic_wand_visual_similarity),
      ctx);
  Utils::SetTooltipOnHover(
      "Also match items with a similar sprite color palette within "
      "the same category (e.g. brick walls with muddy variants, or stone walls "
      "with stone railings).");

  ImGui::Indent();
  ImGui::BeginDisabled(!settings.magic_wand_visual_similarity);
  int visual_threshold =
      std::clamp(settings.magic_wand_visual_similarity_threshold, 50, 95);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt(
          "Similarity threshold##SelectionMagicWandVisualThreshold",
          &visual_threshold, 50, 95, "%d%%")) {
    settings.magic_wand_visual_similarity_threshold = visual_threshold;
  }
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Minimum color palette similarity required to match another item "
      "(higher = stricter, default 75%).",
      ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::SameLine();
  if (ImGui::Button(ICON_FA_ROTATE_LEFT "##ResetMagicWandVisualThreshold",
                    ImVec2(btn_h, btn_h))) {
    settings.magic_wand_visual_similarity_threshold = 75;
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover("Reset similarity threshold to default (75%)",
                           ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::EndDisabled();
  ImGui::Unindent();
}

} // namespace MapEditor::UI
