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
  paletteIconSize = config.get<float>("app.paletteIconSize", 48.0f);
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
  spdlog::info(
      "AppSettings: Loaded theme={}, paletteIconSize={}, uiFontSize={}, openPalettes={}",
      static_cast<int>(theme), paletteIconSize, ui_font_size_, openPaletteNames);
}

void AppSettings::saveToConfig(ConfigService &config) const {
  spdlog::info(
      "AppSettings: Saving theme={}, paletteIconSize={}, uiFontSize={}, openPalettes={}",
      static_cast<int>(theme), paletteIconSize, ui_font_size_, openPaletteNames);
  config.set("app.theme", static_cast<int>(theme));
  config.set("app.paletteIconSize", paletteIconSize);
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
}

// apply() removed - theme and typography application belong in the UI/Application layer.
// Callers should use UI::ApplyTheme(settings.theme) and
// UI::Typography::setBaseSize(settings.getUiFontSize()) directly.

} // namespace Services
} // namespace MapEditor
