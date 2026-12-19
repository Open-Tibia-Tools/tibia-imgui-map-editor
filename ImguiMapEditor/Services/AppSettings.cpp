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
}

// apply() removed - theme and typography application belong in the UI/Application layer.
// Callers should use UI::ApplyTheme(settings.theme) and
// UI::Typography::setBaseSize(settings.getUiFontSize()) directly.

} // namespace Services
} // namespace MapEditor
