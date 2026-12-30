#include "AppSettings.h"
#include "ConfigService.h"
#include "Core/ThemeType.h"
#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Services {

AppSettings::AppSettings() : theme(ThemeType::DocumentLight) {}

void AppSettings::setUiFontSize(float size) noexcept {
  if (!std::isfinite(size)) {
    ui_font_size_ = DEFAULT_UI_FONT_SIZE;
    return;
  }
  ui_font_size_ = std::clamp(size, MIN_UI_FONT_SIZE, MAX_UI_FONT_SIZE);
}

void AppSettings::loadFromConfig(const ConfigService &config) {
  theme = static_cast<ThemeType>(
      config.get<int>("app.theme", static_cast<int>(ThemeType::DocumentLight)));
  slotStyle = Core::slotStyleFromString(
      config.get<std::string>("app.slotStyle", "rounded"));
  highlight.mode = Core::highlightModeFromString(
      config.get<std::string>("highlight.mode", "modern"));
  const std::string rawHighlightColor =
      config.get<std::string>("highlight.modern_color", "");
  if (!Core::parseHighlightHexRgb(rawHighlightColor, highlight.modern_color)) {
    highlight.modern_color = Core::kDefaultModernHighlightRgb;
  }
  highlight.modern_pulse = config.get<bool>("highlight.modern_pulse", true);
  highlight.modern_preview_translucent =
      config.get<bool>("highlight.modern_preview_translucent", false);
  const float loadedIconSize =
      config.get<float>("app.paletteIconSize", DEFAULT_PALETTE_ICON_SIZE);
  paletteIconSize =
      std::isfinite(loadedIconSize)
          ? std::clamp(loadedIconSize, MIN_PALETTE_ICON_SIZE,
                       MAX_PALETTE_ICON_SIZE)
          : DEFAULT_PALETTE_ICON_SIZE;
  paletteViewMode = paletteViewModeFromString(
      config.get<std::string>("palette.viewMode", "grid"));
  paletteSortKey = paletteSortKeyFromString(
      config.get<std::string>("palette.sortKey", "default"));
  paletteSortDir = paletteSortDirectionFromString(
      config.get<std::string>("palette.sortDir", "asc"));
  paletteShowLabels = config.get<bool>("palette.showLabels", false);
  paletteGridSpacing = normalizePaletteGridSpacing(
      config.get<int>("palette.gridSpacing", DEFAULT_PALETTE_GRID_SPACING));
  paletteShowDogEar = config.get<bool>("palette.showDogEar", true);
  paletteShowDecayMarkers = config.get<bool>("palette.showDecayMarkers", true);
  paletteFilterAll = config.get<bool>("palette.filterAll", false);
  paletteAllItemsHideEmpty =
      config.get<bool>("palette.allItemsHideEmpty", true);
  paletteTooltipEnabled = config.get<bool>("palette.tooltipEnabled", true);
  paletteTooltipDelayMs = clampPaletteTooltipDelayMs(
      config.get<int>("palette.tooltipDelayMs", DEFAULT_PALETTE_TOOLTIP_DELAY_MS));
  paletteTooltipTileSize = normalizePaletteTooltipTileSize(config.get<int>(
      "palette.tooltipTileSize", DEFAULT_PALETTE_TOOLTIP_TILE_SIZE));
  openPaletteNames = config.get<std::string>("app.openPaletteNames", "");
  uiAnimationMode = uiAnimationModeFromString(
      config.get<std::string>("app.uiAnimationMode", "on_hover"));
  minimapExportDir = config.get<std::string>("minimap.exportDir", "");
  setUiFontSize(config.get<float>("app.uiFontSize", DEFAULT_UI_FONT_SIZE));
  auto clampCol = [](int v) { return static_cast<uint16_t>(std::clamp(v, 0, 132)); };
  const int lt = config.get<int>("preview.outfit_look_type", 128);
  previewOutfit.lookType = (lt > 0 && lt <= 65535) ? static_cast<uint16_t>(lt) : 128;
  previewOutfit.lookItem = 0;
  previewOutfit.lookHead = clampCol(config.get<int>("preview.outfit_look_head", 78));
  previewOutfit.lookBody = clampCol(config.get<int>("preview.outfit_look_body", 116));
  previewOutfit.lookLegs = clampCol(config.get<int>("preview.outfit_look_legs", 95));
  previewOutfit.lookFeet = clampCol(config.get<int>("preview.outfit_look_feet", 76));
  previewOutfit.lookAddons = static_cast<uint16_t>(std::clamp(config.get<int>("preview.outfit_look_addons", 0), 0, 3));
  previewOutfit.lookMount = static_cast<uint16_t>(std::clamp(config.get<int>("preview.outfit_look_mount", 0), 0, 65535));
  previewOutfit.lookMountHead = clampCol(config.get<int>("preview.outfit_mount_head", 0));
  previewOutfit.lookMountBody = clampCol(config.get<int>("preview.outfit_mount_body", 0));
  previewOutfit.lookMountLegs = clampCol(config.get<int>("preview.outfit_mount_legs", 0));
  previewOutfit.lookMountFeet = clampCol(config.get<int>("preview.outfit_mount_feet", 0));
  previewNickname = config.get<std::string>("preview.player_nickname", "Explorer");
  previewSpeed = std::clamp(config.get<int>("preview.player_speed", 220), 10, 1500);
  previewShowNameplate = config.get<bool>("preview.show_nameplate", true);
  previewShowBars = config.get<bool>("preview.show_bars", true);
  previewFloorFadeMs = std::clamp(config.get<int>("preview.floor_fade_ms", 500), 0, 1000);
  previewUndergroundShadePercent =
      std::clamp(config.get<int>("preview.underground_shade_percent", 50), 0, 100);

  searchFinder.query_text =
      config.get<std::string>("search_finder.query_text", "");
  searchFinder.type_filter_bits =
      static_cast<uint32_t>(std::max<int64_t>(
          0, config.get<int64_t>("search_finder.type_filter_bits", 0))) &
      SearchFinderSettings::TYPE_FILTER_VALID_MASK;
  searchFinder.property_filter_bits =
      static_cast<uint32_t>(std::max<int64_t>(
          0, config.get<int64_t>("search_finder.property_filter_bits", 0))) &
      SearchFinderSettings::PROPERTY_FILTER_VALID_MASK;
  searchFinder.selected_server_id = static_cast<uint32_t>(std::max<int64_t>(
      0, config.get<int64_t>("search_finder.selected_server_id", 0)));
  searchFinder.selected_creature_name =
      config.get<std::string>("search_finder.selected_creature_name", "");
  searchFinder.grid_mode = config.get<bool>("search_finder.grid_mode", true);
  searchFinder.tile_size = normalizeSearchFinderTileSize(config.get<int>(
      "search_finder.tile_size", SearchFinderSettings::DEFAULT_TILE_SIZE));
  searchFinder.grid_spacing = normalizePaletteGridSpacing(config.get<int>(
      "search_finder.grid_spacing", SearchFinderSettings::DEFAULT_GRID_SPACING));
  searchFinder.show_labels =
      config.get<bool>("search_finder.show_labels", false);
  searchFinder.show_brush_indicator =
      config.get<bool>("search_finder.show_brush_indicator", true);
  searchFinder.sort_key = normalizeSearchFinderSortKey(static_cast<uint8_t>(
      std::clamp(config.get<int>("search_finder.sort_key", 0), 0, 2)));
  searchFinder.sort_dir = normalizeSearchFinderSortDir(static_cast<uint8_t>(
      std::clamp(config.get<int>("search_finder.sort_dir", 0), 0, 1)));
  const float loadedFinderW = config.get<float>(
      "search_finder.window_width", SearchFinderSettings::DEFAULT_WINDOW_WIDTH);
  const float loadedFinderH = config.get<float>(
      "search_finder.window_height",
      SearchFinderSettings::DEFAULT_WINDOW_HEIGHT);
  searchFinder.window_width =
      std::isfinite(loadedFinderW)
          ? std::clamp(loadedFinderW, SearchFinderSettings::MIN_WINDOW_WIDTH,
                       3840.0f)
          : SearchFinderSettings::DEFAULT_WINDOW_WIDTH;
  searchFinder.window_height =
      std::isfinite(loadedFinderH)
          ? std::clamp(loadedFinderH, SearchFinderSettings::MIN_WINDOW_HEIGHT,
                       2160.0f)
          : SearchFinderSettings::DEFAULT_WINDOW_HEIGHT;

  doubleClickOpensProperties =
      config.get<bool>("properties.doubleClickOpensProperties", true);
  warnDuplicateDoorId =
      config.get<bool>("properties.warnDuplicateDoorId", true);
  useLargeContainerIcons =
      config.get<bool>("properties.useLargeContainerIcons", true);
  showLoadWarningsDialog =
      config.get<bool>("general.show_load_warnings_dialog", true);
  editorCloseAction = normalizeEditorCloseAction(
      config.get<int>("window.editor_close_action",
                      static_cast<int>(EditorCloseAction::ReturnToStartupMenu)));
  alwaysMakeBackup = config.get<bool>("editor.always_make_backup", false);

  const float loadedReplaceW = config.get<float>(
      "replace_tool.window_width", ReplaceToolSettings::DEFAULT_WINDOW_WIDTH);
  const float loadedReplaceH = config.get<float>(
      "replace_tool.window_height", ReplaceToolSettings::DEFAULT_WINDOW_HEIGHT);
  replaceTool.window_width =
      std::isfinite(loadedReplaceW)
          ? std::clamp(loadedReplaceW, ReplaceToolSettings::MIN_WINDOW_WIDTH,
                       3840.0f)
          : ReplaceToolSettings::DEFAULT_WINDOW_WIDTH;
  replaceTool.window_height =
      std::isfinite(loadedReplaceH)
          ? std::clamp(loadedReplaceH, ReplaceToolSettings::MIN_WINDOW_HEIGHT,
                       2160.0f)
          : ReplaceToolSettings::DEFAULT_WINDOW_HEIGHT;
  replaceTool.library_tile_size = normalizeReplaceToolTileSize(config.get<int>(
      "replace_tool.library_tile_size", ReplaceToolSettings::DEFAULT_TILE_SIZE));
  replaceTool.library_grid_spacing = normalizePaletteGridSpacing(config.get<int>(
      "replace_tool.library_grid_spacing",
      ReplaceToolSettings::DEFAULT_GRID_SPACING));
  replaceTool.library_show_labels =
      config.get<bool>("replace_tool.library_show_labels", false);
  replaceTool.library_show_brush_indicator =
      config.get<bool>("replace_tool.library_show_brush_indicator", true);
  replaceTool.library_hide_empty_items =
      config.get<bool>("replace_tool.library_hide_empty_items", true);
  replaceTool.library_related_collapsed =
      config.get<bool>("replace_tool.library_related_collapsed", false);
  replaceTool.rule_icon_size = normalizeReplaceToolTileSize(config.get<int>(
      "replace_tool.rule_icon_size", ReplaceToolSettings::DEFAULT_TILE_SIZE));
  replaceTool.rule_show_labels =
      config.get<bool>("replace_tool.rule_show_labels", false);
  replaceTool.suggestions_tile_size = normalizeReplaceToolTileSize(
      config.get<int>("replace_tool.suggestions_tile_size",
                      ReplaceToolSettings::DEFAULT_TILE_SIZE));
  replaceTool.suggestions_grid_spacing = normalizePaletteGridSpacing(
      config.get<int>("replace_tool.suggestions_grid_spacing",
                      ReplaceToolSettings::DEFAULT_GRID_SPACING));
  replaceTool.suggestions_show_labels =
      config.get<bool>("replace_tool.suggestions_show_labels", false);
  replaceTool.suggestions_show_brush_indicator =
      config.get<bool>("replace_tool.suggestions_show_brush_indicator", true);
  replaceTool.show_similarity_scores =
      config.get<bool>("replace_tool.show_similarity_scores", true);
  const int oklab_schema = config.get<int>("replace_tool.oklab_tuning_schema", 1);
  const int loaded_sort_mode = normalizeReplaceToolOklabSortMode(
      config.get<int>("replace_tool.oklab_sort_mode",
                      ReplaceToolSettings::DEFAULT_OKLAB_SORT_MODE));
  // Upgrade legacy v1 configs that persisted the old BestMatch(0) default to
  // the v2 2-Pass Color(1) default; explicit v2 BestMatch(0) persists verbatim.
  replaceTool.oklab_sort_mode =
      (oklab_schema < ReplaceToolSettings::CURRENT_OKLAB_TUNING_SCHEMA &&
       loaded_sort_mode == 0)
          ? ReplaceToolSettings::DEFAULT_OKLAB_SORT_MODE
          : loaded_sort_mode;
  if (config.contains("replace_tool.oklab_hard_filter")) {
    replaceTool.oklab_hard_filter = normalizeReplaceToolOklabHardFilter(
        config.get<int>("replace_tool.oklab_hard_filter",
                        ReplaceToolSettings::DEFAULT_OKLAB_HARD_FILTER));
  } else if (config.contains("replace_tool.oklab_filter_mode")) {
    // Backward compatibility with legacy v1 [replace_tool].oklab_filter_mode.
    replaceTool.oklab_hard_filter = normalizeReplaceToolOklabHardFilter(
        config.get<int>("replace_tool.oklab_filter_mode",
                        ReplaceToolSettings::DEFAULT_OKLAB_HARD_FILTER));
  } else {
    replaceTool.oklab_hard_filter =
        ReplaceToolSettings::DEFAULT_OKLAB_HARD_FILTER;
  }
  replaceTool.oklab_badge_metric = normalizeReplaceToolOklabBadgeMetric(
      config.get<int>("replace_tool.oklab_badge_metric",
                      ReplaceToolSettings::DEFAULT_OKLAB_BADGE_METRIC));
  replaceTool.strict_door_matching =
      config.get<bool>("replace_tool.strict_door_matching", false);
  spdlog::info(
      "AppSettings: Loaded theme={}, slotStyle={}, paletteIconSize={}, paletteViewMode={}, paletteGridSpacing={}, uiFontSize={}, openPalettes={}",
      static_cast<int>(theme), Core::slotStyleToString(slotStyle),
      paletteIconSize, paletteViewModeToString(paletteViewMode),
      paletteGridSpacing, ui_font_size_, openPaletteNames);
}

void AppSettings::saveToConfig(ConfigService &config) const {
  const float sanitizedIconSize =
      std::isfinite(paletteIconSize)
          ? std::clamp(paletteIconSize, MIN_PALETTE_ICON_SIZE,
                       MAX_PALETTE_ICON_SIZE)
          : DEFAULT_PALETTE_ICON_SIZE;
  const int sanitizedGridSpacing =
      normalizePaletteGridSpacing(paletteGridSpacing);
  const int sanitizedTooltipDelay =
      clampPaletteTooltipDelayMs(paletteTooltipDelayMs);
  const int sanitizedTooltipTileSize =
      normalizePaletteTooltipTileSize(paletteTooltipTileSize);
  spdlog::info(
      "AppSettings: Saving theme={}, slotStyle={}, paletteIconSize={}, paletteViewMode={}, paletteGridSpacing={}, uiFontSize={}, openPalettes={}",
      static_cast<int>(theme), Core::slotStyleToString(slotStyle),
      sanitizedIconSize, paletteViewModeToString(paletteViewMode),
      sanitizedGridSpacing, ui_font_size_, openPaletteNames);
  config.set("app.theme", static_cast<int>(theme));
  config.set("app.slotStyle", Core::slotStyleToString(slotStyle));
  config.set("highlight.mode",
             std::string(Core::highlightModeToString(highlight.mode)));
  config.set("highlight.modern_color",
             Core::formatHighlightHexRgb(highlight.modern_color));
  config.set("highlight.modern_pulse", highlight.modern_pulse);
  config.set("highlight.modern_preview_translucent",
             highlight.modern_preview_translucent);
  config.set("app.paletteIconSize", sanitizedIconSize);
  config.set("palette.viewMode",
             std::string(paletteViewModeToString(paletteViewMode)));
  config.set("palette.sortKey",
             std::string(paletteSortKeyToString(paletteSortKey)));
  config.set("palette.sortDir",
             std::string(paletteSortDirectionToString(paletteSortDir)));
  config.set("palette.showLabels", paletteShowLabels);
  config.set("palette.gridSpacing", sanitizedGridSpacing);
  config.set("palette.showDogEar", paletteShowDogEar);
  config.set("palette.showDecayMarkers", paletteShowDecayMarkers);
  config.set("palette.filterAll", paletteFilterAll);
  config.set("palette.allItemsHideEmpty", paletteAllItemsHideEmpty);
  config.set("palette.tooltipEnabled", paletteTooltipEnabled);
  config.set("palette.tooltipDelayMs", sanitizedTooltipDelay);
  config.set("palette.tooltipTileSize", sanitizedTooltipTileSize);
  config.set("app.openPaletteNames", openPaletteNames);
  config.set("app.uiAnimationMode",
             std::string(uiAnimationModeToString(uiAnimationMode)));
  config.set("minimap.exportDir", minimapExportDir);
  config.set("app.uiFontSize", ui_font_size_);
  config.set("preview.outfit_look_type", static_cast<int>(previewOutfit.lookType));
  config.set("preview.outfit_look_head", static_cast<int>(previewOutfit.lookHead));
  config.set("preview.outfit_look_body", static_cast<int>(previewOutfit.lookBody));
  config.set("preview.outfit_look_legs", static_cast<int>(previewOutfit.lookLegs));
  config.set("preview.outfit_look_feet", static_cast<int>(previewOutfit.lookFeet));
  config.set("preview.outfit_look_addons", static_cast<int>(previewOutfit.lookAddons));
  config.set("preview.outfit_look_mount", static_cast<int>(previewOutfit.lookMount));
  config.set("preview.outfit_mount_head", static_cast<int>(previewOutfit.lookMountHead));
  config.set("preview.outfit_mount_body", static_cast<int>(previewOutfit.lookMountBody));
  config.set("preview.outfit_mount_legs", static_cast<int>(previewOutfit.lookMountLegs));
  config.set("preview.outfit_mount_feet", static_cast<int>(previewOutfit.lookMountFeet));
  config.set("preview.player_nickname", previewNickname);
  config.set("preview.player_speed", std::clamp(previewSpeed, 10, 1500));
  config.set("preview.show_nameplate", previewShowNameplate);
  config.set("preview.show_bars", previewShowBars);
  config.set("preview.floor_fade_ms", std::clamp(previewFloorFadeMs, 0, 1000));
  config.set("preview.underground_shade_percent",
             std::clamp(previewUndergroundShadePercent, 0, 100));

  config.set("search_finder.query_text", searchFinder.query_text);
  config.set("search_finder.type_filter_bits",
             searchFinder.type_filter_bits &
                 SearchFinderSettings::TYPE_FILTER_VALID_MASK);
  config.set("search_finder.property_filter_bits",
             searchFinder.property_filter_bits &
                 SearchFinderSettings::PROPERTY_FILTER_VALID_MASK);
  config.set("search_finder.selected_server_id",
             searchFinder.selected_server_id);
  config.set("search_finder.selected_creature_name",
             searchFinder.selected_creature_name);
  config.set("search_finder.grid_mode", searchFinder.grid_mode);
  config.set("search_finder.tile_size",
             normalizeSearchFinderTileSize(searchFinder.tile_size));
  config.set("search_finder.grid_spacing",
             normalizePaletteGridSpacing(searchFinder.grid_spacing));
  config.set("search_finder.show_labels", searchFinder.show_labels);
  config.set("search_finder.show_brush_indicator",
             searchFinder.show_brush_indicator);
  config.set("search_finder.sort_key",
             static_cast<int>(
                 normalizeSearchFinderSortKey(searchFinder.sort_key)));
  config.set("search_finder.sort_dir",
             static_cast<int>(
                 normalizeSearchFinderSortDir(searchFinder.sort_dir)));
  const float sanitizedFinderW =
      std::isfinite(searchFinder.window_width)
          ? std::clamp(searchFinder.window_width,
                       SearchFinderSettings::MIN_WINDOW_WIDTH, 3840.0f)
          : SearchFinderSettings::DEFAULT_WINDOW_WIDTH;
  const float sanitizedFinderH =
      std::isfinite(searchFinder.window_height)
          ? std::clamp(searchFinder.window_height,
                       SearchFinderSettings::MIN_WINDOW_HEIGHT, 2160.0f)
          : SearchFinderSettings::DEFAULT_WINDOW_HEIGHT;
  config.set("search_finder.window_width", sanitizedFinderW);
  config.set("search_finder.window_height", sanitizedFinderH);

  config.set("properties.doubleClickOpensProperties",
             doubleClickOpensProperties);
  config.set("properties.warnDuplicateDoorId", warnDuplicateDoorId);
  config.set("properties.useLargeContainerIcons", useLargeContainerIcons);
  config.set("general.show_load_warnings_dialog", showLoadWarningsDialog);
  config.set("window.editor_close_action", static_cast<int>(editorCloseAction));
  config.set("editor.always_make_backup", alwaysMakeBackup);

  const float sanitizedReplaceW =
      std::isfinite(replaceTool.window_width)
          ? std::clamp(replaceTool.window_width,
                       ReplaceToolSettings::MIN_WINDOW_WIDTH, 3840.0f)
          : ReplaceToolSettings::DEFAULT_WINDOW_WIDTH;
  const float sanitizedReplaceH =
      std::isfinite(replaceTool.window_height)
          ? std::clamp(replaceTool.window_height,
                       ReplaceToolSettings::MIN_WINDOW_HEIGHT, 2160.0f)
          : ReplaceToolSettings::DEFAULT_WINDOW_HEIGHT;
  config.set("replace_tool.window_width", sanitizedReplaceW);
  config.set("replace_tool.window_height", sanitizedReplaceH);
  config.set("replace_tool.library_tile_size",
             normalizeReplaceToolTileSize(replaceTool.library_tile_size));
  config.set("replace_tool.library_grid_spacing",
             normalizePaletteGridSpacing(replaceTool.library_grid_spacing));
  config.set("replace_tool.library_show_labels",
             replaceTool.library_show_labels);
  config.set("replace_tool.library_show_brush_indicator",
             replaceTool.library_show_brush_indicator);
  config.set("replace_tool.library_hide_empty_items",
             replaceTool.library_hide_empty_items);
  config.set("replace_tool.library_related_collapsed",
             replaceTool.library_related_collapsed);
  config.set("replace_tool.rule_icon_size",
             normalizeReplaceToolTileSize(replaceTool.rule_icon_size));
  config.set("replace_tool.rule_show_labels", replaceTool.rule_show_labels);
  config.set("replace_tool.suggestions_tile_size",
             normalizeReplaceToolTileSize(replaceTool.suggestions_tile_size));
  config.set("replace_tool.suggestions_grid_spacing",
             normalizePaletteGridSpacing(replaceTool.suggestions_grid_spacing));
  config.set("replace_tool.suggestions_show_labels",
             replaceTool.suggestions_show_labels);
  config.set("replace_tool.suggestions_show_brush_indicator",
             replaceTool.suggestions_show_brush_indicator);
  config.set("replace_tool.show_similarity_scores",
             replaceTool.show_similarity_scores);
  config.set("replace_tool.oklab_tuning_schema",
             ReplaceToolSettings::CURRENT_OKLAB_TUNING_SCHEMA);
  config.set("replace_tool.oklab_sort_mode",
             normalizeReplaceToolOklabSortMode(replaceTool.oklab_sort_mode));
  config.set("replace_tool.oklab_hard_filter",
             normalizeReplaceToolOklabHardFilter(replaceTool.oklab_hard_filter));
  config.set("replace_tool.oklab_badge_metric",
             normalizeReplaceToolOklabBadgeMetric(
                 replaceTool.oklab_badge_metric));
  config.set("replace_tool.strict_door_matching",
             replaceTool.strict_door_matching);
}

// apply() removed - theme and typography application belong in the UI/Application layer.
// Callers should use UI::ApplyTheme(settings.theme) and
// UI::Typography::setBaseSize(settings.getUiFontSize()) directly.

} // namespace Services
} // namespace MapEditor
