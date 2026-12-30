#pragma once

#include "IO/Zones/ZoneCodecRegistry.h"
#include "Domain/Zones/ZoneToolRegistry.h"
#include "UI/Panels/Zones/ZonePanelRegistry.h"
#include <memory>

// Forward declarations
namespace MapEditor {
namespace AppLogic {
class HotkeyController;
class MapOperationHandler;
class StartupController;
} // namespace AppLogic
namespace Controllers {
class MapInputController;
class ReplaceController;
class SearchController;
}
namespace Services {
class ClipboardService;
}
namespace UI {
class StartupDialog;
class MapPanel;
class IngameBoxWindow;
class MinimapWindow;
class BrowseTileWindow;
class PaletteWindowManager;
class IconTextureCache;
namespace Panels {
class BrushSettingsPanel;
class SearchResultsPanel;
} // namespace Panels
namespace Ribbon {
class RibbonController;
class EditPanel;
class FilePanel;
class ThemePanel;
} // namespace Ribbon
} // namespace UI
namespace Presentation {
class MenuBar;
class MainWindow;
class WorkspaceController;
} // namespace Presentation
} // namespace MapEditor

namespace MapEditor {

/**
 * Container for UI components and controllers.
 * Extracted from Application to group UI ownership.
 */
struct UIComponentContainer {
  UIComponentContainer();
  ~UIComponentContainer();
  UIComponentContainer(UIComponentContainer &&) noexcept;
  UIComponentContainer &operator=(UIComponentContainer &&) noexcept;
  UIComponentContainer(const UIComponentContainer &) = delete;
  UIComponentContainer &operator=(const UIComponentContainer &) = delete;

  void releaseGpuResources() noexcept;
  void cancelPendingFileDialogs() noexcept;

  // Registries, caches & shared services (destroyed last)
  std::unique_ptr<UI::IconTextureCache> icon_texture_cache;
  std::unique_ptr<IO::ZoneCodecRegistry> zone_codecs;
  std::unique_ptr<Domain::ZoneToolRegistry> zone_tools;
  std::unique_ptr<UI::ZonePanelRegistry> zone_panels;
  std::unique_ptr<Services::ClipboardService> clipboard_service;

  // Dockable tool windows, dialogs & panels (outlive controllers referencing them)
  std::unique_ptr<UI::StartupDialog> startup_dialog;
  std::unique_ptr<UI::MapPanel> map_panel;
  std::unique_ptr<UI::IngameBoxWindow> ingame_box_window;
  std::unique_ptr<UI::MinimapWindow> minimap_window;
  std::unique_ptr<UI::BrowseTileWindow> browse_tile_window;
  std::unique_ptr<UI::PaletteWindowManager> palette_window_manager;
  std::unique_ptr<UI::Panels::BrushSettingsPanel> brush_settings_panel;
  std::unique_ptr<UI::Panels::SearchResultsPanel> search_results_panel;

  // Controllers & top-level views (destroyed first in reverse declaration order)
  std::unique_ptr<Presentation::MenuBar> menu_bar;
  std::unique_ptr<AppLogic::HotkeyController> hotkey_controller;
  std::unique_ptr<Controllers::MapInputController> input_controller;
  std::unique_ptr<Controllers::SearchController> search_controller;
  std::unique_ptr<Controllers::ReplaceController> replace_controller;
  // Declared before map_operations so map_operations (which holds a callback
  // referencing startup_controller) is destroyed first.
  std::unique_ptr<AppLogic::StartupController> startup_controller;
  std::unique_ptr<AppLogic::MapOperationHandler> map_operations;
  std::unique_ptr<UI::Ribbon::RibbonController> ribbon_controller;
  std::unique_ptr<Presentation::MainWindow> main_window;
  std::unique_ptr<Presentation::WorkspaceController> workspace_controller;

  // Side pointers (non-owning) for wiring
  UI::Ribbon::EditPanel *edit_panel_ptr = nullptr;
  UI::Ribbon::FilePanel *file_panel_ptr = nullptr;
};

} // namespace MapEditor
