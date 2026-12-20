// Prevent GLFW from including OpenGL headers (glad provides them)
#define GLFW_INCLUDE_NONE
#include "PreferencesDialog.h"
#include "Domain/SelectionSettings.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <iterator>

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

  applyIfChanged(ImGui::Checkbox(
      "Highlight hover target in Selection mode",
      &selection_settings_->hover_highlight));
  Utils::SetTooltipOnHover(
      "Draw a depth-occluded silhouette outline around the entity under the "
      "cursor (works in both Smart and Pixel-Perfect modes).");

  ImGui::Indent();
  ImGui::BeginDisabled(!selection_settings_->hover_highlight);
  ImGui::SetNextItemWidth(220.0f);
  ImGui::ColorEdit4(
      "Hover outline color##SelectionHoverColor",
      selection_settings_->hover_highlight_color.data(),
      ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf);
  if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) {
    on_apply_settings_();
  }
  Utils::SetTooltipOnHover(
      "Color of the selection hover contour outline (also used by Magic Wand "
      "Tab preview).",
      ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::SameLine();
  const float btn_h = ImGui::GetFrameHeight();
  if (ImGui::Button(ICON_FA_ROTATE_LEFT "##ResetHoverColor",
                    ImVec2(btn_h, btn_h))) {
    selection_settings_->hover_highlight_color =
        Domain::SelectionSettings::kDefaultHoverHighlightColor;
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  Utils::SetTooltipOnHover("Reset hover outline color to default",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  applyIfChanged(ImGui::Checkbox(
      "Diagonal hatch fill", &selection_settings_->hover_highlight_hatch));
  Utils::SetTooltipOnHover(
      "Fill the visible sprite silhouette with 45-degree diagonal hatch "
      "stripes (also used by Magic Wand Tab preview).",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::Indent();
  ImGui::BeginDisabled(!selection_settings_->hover_highlight_hatch);
  int hatch_opacity =
      std::clamp(selection_settings_->hover_highlight_hatch_opacity, 5, 60);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("Hatch opacity##SelectionHoverHatchOpacity",
                       &hatch_opacity, 5, 60, "%d%%")) {
    selection_settings_->hover_highlight_hatch_opacity = hatch_opacity;
  }
  if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) {
    on_apply_settings_();
  }
  Utils::SetTooltipOnHover("Opacity of diagonal hatch stripes.",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  applyIfChanged(ImGui::Checkbox(
      "Sync hatch color with outline",
      &selection_settings_->hover_highlight_hatch_sync_color));
  Utils::SetTooltipOnHover(
      "Use the hover outline color for diagonal hatch stripes.",
      ImGuiHoveredFlags_AllowWhenDisabled);

  if (!selection_settings_->hover_highlight_hatch_sync_color) {
    ImGui::SetNextItemWidth(220.0f);
    ImGui::ColorEdit3(
        "Hatch color##SelectionHoverHatchColor",
        selection_settings_->hover_highlight_hatch_color.data());
    if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) {
      on_apply_settings_();
    }
    Utils::SetTooltipOnHover("Custom color for diagonal hatch stripes.",
                             ImGuiHoveredFlags_AllowWhenDisabled);
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_ROTATE_LEFT "##ResetHoverHatchColor",
                      ImVec2(btn_h, btn_h))) {
      selection_settings_->hover_highlight_hatch_color =
          Domain::SelectionSettings::kDefaultHoverHighlightColor;
      if (on_apply_settings_) {
        on_apply_settings_();
      }
    }
    Utils::SetTooltipOnHover("Reset hatch color to default",
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }
  ImGui::EndDisabled();
  ImGui::Unindent();

  ImGui::EndDisabled();
  ImGui::Unindent();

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
      "Hold Tab and click an entity to select matching items across the "
      "visible viewport or only connected neighbours.");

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

void PreferencesDialog::renderPaletteTooltipSection() {
  if (!app_settings_) {
    return;
  }
  if (!ImGui::CollapsingHeader(ICON_FA_COMMENT_DOTS " Palette Tooltips",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  if (ImGui::Checkbox("Show grid and palette tooltips",
                      &app_settings_->paletteTooltipEnabled)) {
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  Utils::SetTooltipOnHover(
      "Show detailed brush and item preview cards when hovering palette tiles.");

  ImGui::BeginDisabled(!app_settings_->paletteTooltipEnabled);

  int delay_steps =
      std::clamp((app_settings_->paletteTooltipDelayMs + 50) / 100, 1, 50);
  float delay_sec = static_cast<float>(delay_steps) * 0.1f;
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderFloat("Tooltip Hover Delay##PaletteTooltipDelay", &delay_sec,
                         0.1f, 5.0f, "%.1f s")) {
    const int snapped_steps =
        std::clamp(static_cast<int>(std::lround(delay_sec * 10.0f)), 1, 50);
    app_settings_->paletteTooltipDelayMs = snapped_steps * 100;
  }
  if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) {
    on_apply_settings_();
  }
  Utils::SetTooltipOnHover(
      "Delay before a palette hover tooltip appears (0.1 to 5.0 seconds).",
      ImGuiHoveredFlags_AllowWhenDisabled);

  static constexpr const char *kTileSizeLabels[] = {
      "24x24 px (Compact)",
      "32x32 px (Default)",
      "48x48 px (Large)",
      "64x64 px (Extra Large)",
      "96x96 px (Huge)",
  };
  static_assert(std::size(kTileSizeLabels) ==
                Services::AppSettings::PALETTE_TOOLTIP_TILE_SIZES.size());

  const int normalized_size = Services::normalizePaletteTooltipTileSize(
      app_settings_->paletteTooltipTileSize);
  int size_idx = 1;
  for (size_t i = 0; i < Services::AppSettings::PALETTE_TOOLTIP_TILE_SIZES.size();
       ++i) {
    if (Services::AppSettings::PALETTE_TOOLTIP_TILE_SIZES[i] ==
        normalized_size) {
      size_idx = static_cast<int>(i);
      break;
    }
  }

  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::Combo("Tooltip Tile Size##PaletteTooltipTileSize", &size_idx,
                   kTileSizeLabels,
                   static_cast<int>(std::size(kTileSizeLabels)))) {
    app_settings_->paletteTooltipTileSize =
        Services::AppSettings::PALETTE_TOOLTIP_TILE_SIZES[static_cast<size_t>(
            size_idx)];
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  Utils::SetTooltipOnHover(
      "Sprite tile size used inside palette hover tooltip preview grids.",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::EndDisabled();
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
