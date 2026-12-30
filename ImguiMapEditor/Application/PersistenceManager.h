#pragma once

namespace MapEditor::Brushes {
class BrushSystem;
}

namespace MapEditor::Services {
class SettingsRegistry;
}

namespace MapEditor::UI {
class PaletteWindowManager;
}

namespace MapEditor {

class PlatformManager;
class ClientVersionManager;

/**
 * Stateless coordinator for persisting user preferences and full application
 * state on shutdown.
 */
class PersistenceManager {
public:
  /**
   * Persist preferences changed at runtime (brush settings, secondary client
   * config, and general settings registry).
   */
  static void savePreferences(Services::SettingsRegistry &settings,
                              Brushes::BrushSystem *brush_system,
                              const ClientVersionManager *version_manager);

  /**
   * Persist full application state during shutdown (palette window layout,
   * window geometry, brush settings, secondary client, and settings registry).
   */
  static void
  saveApplicationState(Services::SettingsRegistry &settings,
                       const PlatformManager &platform,
                       const ClientVersionManager &version_manager,
                       Brushes::BrushSystem *brush_system = nullptr,
                       UI::PaletteWindowManager *palette_window_manager = nullptr);
};

} // namespace MapEditor
