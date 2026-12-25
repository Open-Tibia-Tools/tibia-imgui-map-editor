#pragma once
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
