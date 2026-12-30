#pragma once
#include "Core/HighlightSettings.h"
#include "Core/SlotStyle.h"
#include "Core/UiAnimationMode.h"
#include "Domain/Outfit.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

// Forward declare ThemeType from Theme.h to avoid including imgui
enum class ThemeType;

namespace MapEditor {
namespace Services {

// Forward declaration
class ConfigService;

enum class PaletteViewMode : uint8_t {
  Grid = 0,
  List = 1,
};

enum class PaletteSortKey : uint8_t {
  Default = 0,
  ById = 1,
  ByName = 2,
};

enum class PaletteSortDirection : uint8_t {
  Ascending = 0,
  Descending = 1,
};

enum class EditorCloseAction : uint8_t {
  ReturnToStartupMenu = 0,
  ExitApplication = 1,
};

[[nodiscard]] constexpr EditorCloseAction
normalizeEditorCloseAction(int value) noexcept {
  return value == static_cast<int>(EditorCloseAction::ExitApplication)
             ? EditorCloseAction::ExitApplication
             : EditorCloseAction::ReturnToStartupMenu;
}

[[nodiscard]] constexpr int normalizePaletteGridSpacing(int spacing) noexcept {
  if (spacing == 2 || spacing == 4 || spacing == 6) {
    return spacing;
  }
  return 4;
}

[[nodiscard]] constexpr int clampPaletteTooltipDelayMs(int delayMs) noexcept {
  return std::clamp(delayMs, 0, 5000);
}

[[nodiscard]] constexpr int
normalizePaletteTooltipTileSize(int tileSize) noexcept {
  if (tileSize == 24 || tileSize == 32 || tileSize == 48 || tileSize == 64 ||
      tileSize == 96) {
    return tileSize;
  }
  return 32;
}

[[nodiscard]] constexpr int
normalizeSearchFinderTileSize(int tileSize) noexcept {
  if (tileSize == 32 || tileSize == 48 || tileSize == 64 || tileSize == 96 ||
      tileSize == 128) {
    return tileSize;
  }
  return 48;
}

[[nodiscard]] constexpr uint8_t
normalizeSearchFinderSortKey(uint8_t key) noexcept {
  return key <= 2u ? key : 0u;
}

[[nodiscard]] constexpr uint8_t
normalizeSearchFinderSortDir(uint8_t dir) noexcept {
  return dir <= 1u ? dir : 0u;
}

[[nodiscard]] constexpr int
normalizeReplaceToolTileSize(int tileSize) noexcept {
  if (tileSize == 24 || tileSize == 32 || tileSize == 48 || tileSize == 64 ||
      tileSize == 96 || tileSize == 128) {
    return tileSize;
  }
  return 32;
}

[[nodiscard]] constexpr int
normalizeReplaceToolOklabSortMode(int mode) noexcept {
  // Matches Domain::Replace::OklabSortMode: BestMatch=0, Color=1, Shape=2,
  // SameClassFirst=3, SimilarName=4.
  if (mode >= 0 && mode <= 4) {
    return mode;
  }
  return 1;
}

[[nodiscard]] constexpr int
normalizeReplaceToolOklabHardFilter(int mode) noexcept {
  // Matches Domain::Replace::SuggestionFilterMode: None=0, Similar=1, Exact=2.
  if (mode >= 0 && mode <= 2) {
    return mode;
  }
  return 0;
}

[[nodiscard]] constexpr int
normalizeReplaceToolOklabBadgeMetric(int metric) noexcept {
  // Matches Domain::Replace::OklabBadgeMetric: ActiveSort=0, OverallMatch=1.
  if (metric >= 0 && metric <= 1) {
    return metric;
  }
  return 0;
}

/**
 * Persisted UI & preference state for Advanced Replace Tool ([replace_tool]).
 * Rule sets themselves are stored separately in replace_rules.toml.
 */
struct ReplaceToolSettings {
  static constexpr float DEFAULT_WINDOW_WIDTH = 1400.0f;
  static constexpr float DEFAULT_WINDOW_HEIGHT = 850.0f;
  static constexpr float MIN_WINDOW_WIDTH = 800.0f;
  static constexpr float MIN_WINDOW_HEIGHT = 520.0f;
  static constexpr int DEFAULT_TILE_SIZE = 32;
  static constexpr int DEFAULT_GRID_SPACING = 4;
  static constexpr int DEFAULT_OKLAB_SORT_MODE = 1;    // Color (2-Pass default)
  static constexpr int DEFAULT_OKLAB_HARD_FILTER = 0;  // None
  static constexpr int DEFAULT_OKLAB_BADGE_METRIC = 0; // ActiveSort
  static constexpr int CURRENT_OKLAB_TUNING_SCHEMA = 2;

  float window_width = DEFAULT_WINDOW_WIDTH;
  float window_height = DEFAULT_WINDOW_HEIGHT;
  int library_tile_size = DEFAULT_TILE_SIZE;
  int library_grid_spacing = DEFAULT_GRID_SPACING;
  bool library_show_labels = false;
  bool library_show_brush_indicator = true;
  bool library_hide_empty_items = true;
  bool library_related_collapsed = false;
  int rule_icon_size = DEFAULT_TILE_SIZE;
  bool rule_show_labels = false;
  int suggestions_tile_size = DEFAULT_TILE_SIZE;
  int suggestions_grid_spacing = DEFAULT_GRID_SPACING;
  bool suggestions_show_labels = false;
  bool suggestions_show_brush_indicator = true;
  bool show_similarity_scores = true;
  int oklab_sort_mode = DEFAULT_OKLAB_SORT_MODE;
  int oklab_hard_filter = DEFAULT_OKLAB_HARD_FILTER;
  int oklab_badge_metric = DEFAULT_OKLAB_BADGE_METRIC;
  bool strict_door_matching = false;
};

/**
 * Persisted state for FindItemDialog in SearchAndSelect mode ([search_finder]).
 * Decay markers reuse global AppSettings::paletteShowDecayMarkers.
 */
struct SearchFinderSettings {
  static constexpr int DEFAULT_TILE_SIZE = 48;
  static constexpr int DEFAULT_GRID_SPACING = 4;
  static constexpr float DEFAULT_WINDOW_WIDTH = 960.0f;
  static constexpr float DEFAULT_WINDOW_HEIGHT = 680.0f;
  static constexpr float MIN_WINDOW_WIDTH = 680.0f;
  static constexpr float MIN_WINDOW_HEIGHT = 460.0f;
  static constexpr uint32_t TYPE_FILTER_VALID_MASK = (1u << 15u) - 1u;
  static constexpr uint32_t PROPERTY_FILTER_VALID_MASK = (1u << 22u) - 1u;

  std::string query_text;
  uint32_t type_filter_bits = 0;
  uint32_t property_filter_bits = 0;
  uint32_t selected_server_id = 0;
  std::string selected_creature_name;
  bool grid_mode = true;
  int tile_size = DEFAULT_TILE_SIZE;
  int grid_spacing = DEFAULT_GRID_SPACING;
  bool show_labels = false;
  bool show_brush_indicator = true;
  uint8_t sort_key = 0;
  uint8_t sort_dir = 0;
  float window_width = DEFAULT_WINDOW_WIDTH;
  float window_height = DEFAULT_WINDOW_HEIGHT;
};

[[nodiscard]] inline const char *
paletteViewModeToString(PaletteViewMode mode) noexcept {
  switch (mode) {
  case PaletteViewMode::Grid:
    return "grid";
  case PaletteViewMode::List:
    return "list";
  }
  return "grid";
}

[[nodiscard]] inline PaletteViewMode
paletteViewModeFromString(std::string_view value) noexcept {
  if (value == "list") {
    return PaletteViewMode::List;
  }
  return PaletteViewMode::Grid;
}

[[nodiscard]] inline const char *
paletteSortKeyToString(PaletteSortKey key) noexcept {
  switch (key) {
  case PaletteSortKey::Default:
    return "default";
  case PaletteSortKey::ById:
    return "id";
  case PaletteSortKey::ByName:
    return "name";
  }
  return "default";
}

[[nodiscard]] inline PaletteSortKey
paletteSortKeyFromString(std::string_view value) noexcept {
  if (value == "id") {
    return PaletteSortKey::ById;
  }
  if (value == "name") {
    return PaletteSortKey::ByName;
  }
  return PaletteSortKey::Default;
}

[[nodiscard]] inline const char *
paletteSortDirectionToString(PaletteSortDirection dir) noexcept {
  switch (dir) {
  case PaletteSortDirection::Ascending:
    return "asc";
  case PaletteSortDirection::Descending:
    return "desc";
  }
  return "asc";
}

[[nodiscard]] inline PaletteSortDirection
paletteSortDirectionFromString(std::string_view value) noexcept {
  if (value == "desc") {
    return PaletteSortDirection::Descending;
  }
  return PaletteSortDirection::Ascending;
}

/**
 * Application-wide settings that persist between sessions.
 * Holds UI preferences, theme, window state, etc.
 */
struct AppSettings {
  static constexpr float DEFAULT_UI_FONT_SIZE = 15.0f;
  static constexpr float MIN_UI_FONT_SIZE = 12.0f;
  static constexpr float MAX_UI_FONT_SIZE = 20.0f;

  static constexpr float DEFAULT_PALETTE_ICON_SIZE = 32.0f;
  static constexpr float MIN_PALETTE_ICON_SIZE = 32.0f;
  static constexpr float MAX_PALETTE_ICON_SIZE = 128.0f;
  static constexpr int DEFAULT_PALETTE_GRID_SPACING = 4;
  static constexpr int DEFAULT_PALETTE_TOOLTIP_DELAY_MS = 500;
  static constexpr int MIN_PALETTE_TOOLTIP_DELAY_MS = 0;
  static constexpr int MAX_PALETTE_TOOLTIP_DELAY_MS = 5000;
  static constexpr int DEFAULT_PALETTE_TOOLTIP_TILE_SIZE = 32;
  static constexpr std::array<int, 5> PALETTE_TOOLTIP_TILE_SIZES{24, 32, 48, 64,
                                                                 96};

  // Theme (ThemeType is in global namespace from theme.h)
  ThemeType theme;

  // Global sprite/tile slot chrome style (Rounded vs Classic Sunken)
  Core::SlotStyle slotStyle = Core::SlotStyle::Rounded;

  // Global selection & preview highlighting style ([highlight])
  Core::HighlightSettings highlight;

  // Palette icon size (32-128 pixels, default 32)
  float paletteIconSize = DEFAULT_PALETTE_ICON_SIZE;

  // Globally synced palette display & behavior settings ([palette])
  PaletteViewMode paletteViewMode = PaletteViewMode::Grid;
  PaletteSortKey paletteSortKey = PaletteSortKey::Default;
  PaletteSortDirection paletteSortDir = PaletteSortDirection::Ascending;
  bool paletteShowLabels = false;
  int paletteGridSpacing = DEFAULT_PALETTE_GRID_SPACING;
  bool paletteShowDogEar = true;
  bool paletteShowDecayMarkers = true;
  bool paletteFilterAll = false;
  bool paletteAllItemsHideEmpty = true;
  bool paletteTooltipEnabled = true;
  int paletteTooltipDelayMs = DEFAULT_PALETTE_TOOLTIP_DELAY_MS;
  int paletteTooltipTileSize = DEFAULT_PALETTE_TOOLTIP_TILE_SIZE;

  // Open palette names (comma-separated list of visible palette window names)
  std::string openPaletteNames;

  // Palette/tileset icon animation mode (Off / OnHover / Always)
  UiAnimationMode uiAnimationMode = UiAnimationMode::OnHover;

  // Last directory used for minimap export
  std::string minimapExportDir;

  // Persisted FindItemDialog state ([search_finder])
  SearchFinderSettings searchFinder;

  // Persisted Properties dialog & inspector behavior ([properties])
  bool doubleClickOpensProperties = true;
  bool warnDuplicateDoorId = true;
  bool useLargeContainerIcons = true;

  // Map safety & diagnostics ([general], [window], [editor])
  bool showLoadWarningsDialog = true;
  EditorCloseAction editorCloseAction = EditorCloseAction::ReturnToStartupMenu;
  bool alwaysMakeBackup = false;

  // Persisted Advanced Replace Tool UI preferences ([replace_tool])
  ReplaceToolSettings replaceTool;

  // Persisted Ingame Preview player profile
  Domain::Outfit previewOutfit{
      .lookType = 128, .lookItem = 0, .lookHead = 78, .lookBody = 116,
      .lookLegs = 95, .lookFeet = 76, .lookAddons = 0, .lookMount = 0};
  std::string previewNickname = "Explorer";
  int32_t previewSpeed = 220;
  bool previewShowNameplate = true;
  bool previewShowBars = true;
  int previewFloorFadeMs = 500;
  int previewUndergroundShadePercent = 50;

  // Constructor with default theme
  AppSettings();

  // Global UI base font size (clamped to [MIN_UI_FONT_SIZE, MAX_UI_FONT_SIZE])
  [[nodiscard]] float getUiFontSize() const noexcept { return ui_font_size_; }
  void setUiFontSize(float size) noexcept;

  // Persistence
  void loadFromConfig(const ConfigService &config);
  void saveToConfig(ConfigService &config) const;

  // Theme and typography application live in the UI/Application layer -
  // call ApplyTheme(settings.theme) and UI::Typography::setBaseSize(settings.getUiFontSize()).

private:
  float ui_font_size_ = DEFAULT_UI_FONT_SIZE;
};

} // namespace Services
} // namespace MapEditor
