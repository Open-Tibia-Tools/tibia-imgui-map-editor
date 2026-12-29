#include "UI/Preferences/PreferencesEditorTab.h"

#include "Services/AppSettings.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/HighlightPreferencesSection.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <imgui.h>

namespace MapEditor::UI {

namespace SC = SemanticColors;

void PreferencesEditorTab::render(const PreferencesEditorContext &ctx) const {
  ImGui::Spacing();

  appearance_section_.render(ctx);

  if (ctx.app_settings &&
      Widgets::renderHighlightPreferencesSection(ctx.app_settings->highlight)) {
    ctx.notifySettingsChanged();
  }

  renderTypographySection(ctx);
  brush_section_.render(ctx);
  selection_section_.render(ctx);
  renderPropertiesSection(ctx);
  renderPaletteTooltipSection(ctx);
  renderMinimapSection(ctx);
  renderIngamePreviewSection(ctx);
}

void PreferencesEditorTab::renderTypographySection(
    const PreferencesEditorContext &ctx) const {
  if (!ImGui::CollapsingHeader(ICON_FA_FONT " Typography",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  ImGui::TextUnformatted("UI Font Size (Verdana)");

  const int min_pt = static_cast<int>(Typography::MIN_BASE_SIZE);
  const int max_pt = static_cast<int>(Typography::MAX_BASE_SIZE);
  const int default_pt = static_cast<int>(Typography::DEFAULT_BASE_SIZE);
  const float current_size = ctx.app_settings ? ctx.app_settings->getUiFontSize()
                                              : Typography::getBaseSize();
  int font_pt =
      std::clamp(static_cast<int>(std::lround(current_size)), min_pt, max_pt);

  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("##UiFontSize", &font_pt, min_pt, max_pt, "%d pt")) {
    const float next_size = static_cast<float>(font_pt);
    if (ctx.app_settings) {
      ctx.app_settings->setUiFontSize(next_size);
    }
    Typography::setBaseSize(next_size);
  }
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    ctx.notifySettingsChanged();
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(font_pt == default_pt);
  if (ImGui::Button(ICON_FA_ROTATE_LEFT " Reset##UiFontSizeReset")) {
    if (ctx.app_settings) {
      ctx.app_settings->setUiFontSize(Typography::DEFAULT_BASE_SIZE);
    }
    Typography::setBaseSize(Typography::DEFAULT_BASE_SIZE);
    ctx.notifySettingsChanged();
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Reset UI font size to default (%d pt)", default_pt);
  }

  const int small_pt =
      static_cast<int>(std::lround(Typography::getSize(Typography::Role::Small)));
  const int body_pt =
      static_cast<int>(std::lround(Typography::getSize(Typography::Role::Body)));
  const int title_pt =
      static_cast<int>(std::lround(Typography::getSize(Typography::Role::Title)));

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
      ImGui::TextColored(SC::HeaderText(), "Title (%d pt) - primary headings",
                         title_pt);
    }
  }
  ImGui::EndChild();
  ImGui::Spacing();
}

void PreferencesEditorTab::renderPropertiesSection(
    const PreferencesEditorContext &ctx) const {
  if (!ctx.app_settings) {
    return;
  }
  if (!ImGui::CollapsingHeader(ICON_FA_SLIDERS " Properties",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  auto &app_settings = *ctx.app_settings;
  ImGui::Spacing();
  if (ImGui::Checkbox("Double-click opens Properties",
                      &app_settings.doubleClickOpensProperties)) {
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Double-clicking a tile in Selection mode opens its floating Properties "
      "window.");

  if (ImGui::Checkbox("Warn on duplicate house Door ID",
                      &app_settings.warnDuplicateDoorId)) {
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Show a confirmation warning when assigning a Door ID already used by "
      "another door in the same house.");

  if (ImGui::Checkbox("Large container icons (32px)",
                      &app_settings.useLargeContainerIcons)) {
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Use 32x32 pixel item slots inside container grids instead of compact "
      "16x16 icons.");
  ImGui::Spacing();
}

void PreferencesEditorTab::renderPaletteTooltipSection(
    const PreferencesEditorContext &ctx) const {
  if (!ctx.app_settings) {
    return;
  }
  if (!ImGui::CollapsingHeader(ICON_FA_COMMENT_DOTS " Palette Tooltips",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  auto &app_settings = *ctx.app_settings;
  ImGui::Spacing();
  if (ImGui::Checkbox("Show grid and palette tooltips",
                      &app_settings.paletteTooltipEnabled)) {
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Show detailed brush and item preview cards when hovering palette "
      "tiles.");

  ImGui::BeginDisabled(!app_settings.paletteTooltipEnabled);

  const int delay_steps =
      std::clamp((app_settings.paletteTooltipDelayMs + 50) / 100, 1, 50);
  float delay_sec = static_cast<float>(delay_steps) * 0.1f;
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderFloat("Tooltip Hover Delay##PaletteTooltipDelay", &delay_sec,
                         0.1f, 5.0f, "%.1f s")) {
    const int snapped_steps =
        std::clamp(static_cast<int>(std::lround(delay_sec * 10.0f)), 1, 50);
    app_settings.paletteTooltipDelayMs = snapped_steps * 100;
  }
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Delay before a palette hover tooltip appears (0.1 to 5.0 seconds).",
      ImGuiHoveredFlags_AllowWhenDisabled);

  static constexpr std::array<const char *, 5> kTileSizeLabels = {
      "24x24 px (Compact)",
      "32x32 px (Default)",
      "48x48 px (Large)",
      "64x64 px (Extra Large)",
      "96x96 px (Huge)",
  };
  static_assert(kTileSizeLabels.size() ==
                Services::AppSettings::PALETTE_TOOLTIP_TILE_SIZES.size());

  const int normalized_size =
      Services::normalizePaletteTooltipTileSize(app_settings.paletteTooltipTileSize);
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
                   kTileSizeLabels.data(),
                   static_cast<int>(kTileSizeLabels.size()))) {
    app_settings.paletteTooltipTileSize =
        Services::AppSettings::PALETTE_TOOLTIP_TILE_SIZES[static_cast<size_t>(
            size_idx)];
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Sprite tile size used inside palette hover tooltip preview grids.",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::EndDisabled();
  ImGui::Spacing();
}

void PreferencesEditorTab::renderMinimapSection(
    const PreferencesEditorContext &ctx) const {
  if (!ctx.view_settings) {
    return;
  }
  if (!ImGui::CollapsingHeader(ICON_FA_MAP " Minimap",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  int delay = std::clamp(ctx.view_settings->minimap_update_delay_ms, 50, 5000);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("Minimap Update Delay", &delay, 50, 5000, "%d ms")) {
    ctx.view_settings->minimap_update_delay_ms = delay;
  }
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Debounce interval for refreshing dirty minimap chunks while editing.");
  ImGui::Spacing();
}

void PreferencesEditorTab::renderIngamePreviewSection(
    const PreferencesEditorContext &ctx) const {
  if (!ctx.app_settings) {
    return;
  }
  if (!ImGui::CollapsingHeader(ICON_FA_GAMEPAD " Ingame Preview",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  auto &app_settings = *ctx.app_settings;
  ImGui::Spacing();
  int fade_ms = std::clamp(app_settings.previewFloorFadeMs, 0, 1000);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("Floor Fade##PreviewFloorFade", &fade_ms, 0, 1000,
                       "%d ms")) {
    app_settings.previewFloorFadeMs = fade_ms;
  }
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Duration of smooth floor fade transitions in Ingame Preview.");

  int shade_pct =
      std::clamp(app_settings.previewUndergroundShadePercent, 0, 100);
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("Underground Shade##PreviewUndergroundShade", &shade_pct,
                       0, 100, "%d%%")) {
    app_settings.previewUndergroundShadePercent = shade_pct;
  }
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    ctx.notifySettingsChanged();
  }
  Utils::SetTooltipOnHover(
      "Darkness overlay over lower underground floors in Ingame Preview.");
  ImGui::Spacing();
}

} // namespace MapEditor::UI
