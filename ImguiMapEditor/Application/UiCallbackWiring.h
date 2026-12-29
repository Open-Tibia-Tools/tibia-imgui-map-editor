#pragma once

#include <functional>

namespace MapEditor {

class AppStateManager;
class ClientVersionManager;
struct DialogContainer;

namespace AppLogic {
class HotkeyController;
class MapOperationHandler;
class MapTabManager;
} // namespace AppLogic

namespace Presentation {
class MenuBar;
} // namespace Presentation

namespace Rendering {
class RenderingManager;
} // namespace Rendering

namespace Services {
class RecentLocationsService;
} // namespace Services

namespace UI {
class ImportMapDialog;
class ImportMonstersDialog;
class MapPanel;
class PaletteWindowManager;
class PreferencesDialog;
class SpawnValidatorDialog;

namespace Ribbon {
class FilePanel;
} // namespace Ribbon
} // namespace UI

/**
 * Dedicated Application-layer wiring collaborator for UI command surfaces:
 * MenuBar, Ribbon FilePanel, PaletteWindowManager, cleanup menu actions,
 * and HotkeyController map/palette actions.
 */
class UiCallbackWiring {
public:
  struct Context {
    AppStateManager *state_manager = nullptr;
    ClientVersionManager *version_manager = nullptr;
    AppLogic::MapTabManager *tab_manager = nullptr;

    Services::RecentLocationsService *recent = nullptr;
    Rendering::RenderingManager *rendering_manager = nullptr;

    UI::MapPanel *map_panel = nullptr;
    UI::PaletteWindowManager *palette_window_manager = nullptr;
    Presentation::MenuBar *menu_bar = nullptr;
    UI::Ribbon::FilePanel *file_panel = nullptr;

    AppLogic::HotkeyController *hotkey = nullptr;
    AppLogic::MapOperationHandler *map_operations = nullptr;

    DialogContainer *dialogs = nullptr;
    UI::ImportMapDialog *import_map = nullptr;
    UI::ImportMonstersDialog *import_monsters = nullptr;
    UI::PreferencesDialog *preferences = nullptr;
    UI::SpawnValidatorDialog *spawn_validator = nullptr;

    std::function<void()> on_new_map;
    std::function<void()> on_close_active_tab;
    std::function<void()> on_open_map_properties;
    std::function<void()> on_open_export_minimap;

    std::function<void()> quit_callback;
    std::function<void()> change_version_callback;
    std::function<void()> open_client_config_callback;
    std::function<void()> trigger_invalid_items_cleanup;
    std::function<void()> trigger_house_items_cleanup;
    std::function<void()> trigger_invalid_zones_cleanup;
    std::function<void()> trigger_invalid_houses_cleanup;
    std::function<void()> trigger_borderize_map;
    std::function<void()> trigger_randomize_map;
  };

  static void wire(const Context &ctx);
};

} // namespace MapEditor
