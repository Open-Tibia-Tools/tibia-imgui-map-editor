#include "Application/PersistenceManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/PlatformManager.h"
#include "Brushes/BrushSystem.h"
#include "Services/SettingsRegistry.h"
#include "UI/Windows/PaletteWindowManager.h"

namespace MapEditor {

void PersistenceManager::savePreferences(
    Services::SettingsRegistry &settings, Brushes::BrushSystem *brush_system,
    const ClientVersionManager *version_manager) {
  if (brush_system) {
    brush_system->saveSettings();
  }
  if (version_manager && version_manager->hasSecondaryClient()) {
    version_manager->getSecondaryClient()->saveSettingsToConfig(
        settings.getConfig());
  }
  settings.save();
}

void PersistenceManager::saveApplicationState(
    Services::SettingsRegistry &settings, const PlatformManager &platform,
    const ClientVersionManager &version_manager,
    Brushes::BrushSystem *brush_system,
    UI::PaletteWindowManager *palette_window_manager) {
  if (palette_window_manager) {
    palette_window_manager->saveState();
  }
  platform.saveWindowState(settings.getConfig());
  savePreferences(settings, brush_system, &version_manager);
}

} // namespace MapEditor
