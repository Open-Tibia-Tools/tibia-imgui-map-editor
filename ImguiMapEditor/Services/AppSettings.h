#pragma once
#include "Core/UiAnimationMode.h"
#include "Domain/Outfit.h"
#include <cstdint>
#include <string>

// Forward declare ThemeType from Theme.h to avoid including imgui
enum class ThemeType;

namespace MapEditor {
namespace Services {

// Forward declaration
class ConfigService;

/**
 * Application-wide settings that persist between sessions.
 * Holds UI preferences, theme, window state, etc.
 */
struct AppSettings {
  static constexpr float DEFAULT_UI_FONT_SIZE = 15.0f;
  static constexpr float MIN_UI_FONT_SIZE = 12.0f;
  static constexpr float MAX_UI_FONT_SIZE = 20.0f;

  // Theme (ThemeType is in global namespace from theme.h)
  ThemeType theme;

  // Palette icon size (32-128 pixels)
  float paletteIconSize = 48.0f;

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
