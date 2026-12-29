#pragma once

#include <functional>
#include <memory>

namespace MapEditor {

class ClientVersionManager;

namespace AppLogic {
class EditorSession;
class MapOperationHandler;
class MapTabManager;
} // namespace AppLogic

namespace Brushes {
class BrushController;
class BrushSystem;
} // namespace Brushes

namespace Controllers {
class MapInputController;
} // namespace Controllers

namespace Core {
class ICanvasModeService;
} // namespace Core

namespace Domain {
class ChunkedMap;
struct Position;
struct SelectionSettings;
} // namespace Domain

namespace Presentation {
class MainWindow;
} // namespace Presentation

namespace Rendering {
class RenderingManager;
} // namespace Rendering

namespace Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace UI {
class BrowseTileWindow;
class IngameBoxWindow;
class MapPanel;
class MinimapWindow;
class PaletteWindowManager;
class UnsavedChangesModal;
} // namespace UI

/**
 * Dedicated Application-layer wiring collaborator for map operations,
 * tab/session lifecycle synchronization, map input, and minimap callbacks.
 */
class MapCallbackWiring {
public:
  struct NewMapContext {
    AppLogic::MapTabManager *tab_manager = nullptr;
    AppLogic::MapOperationHandler *map_operations = nullptr;
    ClientVersionManager *version_manager = nullptr;
  };

  struct CloseTabContext {
    AppLogic::MapTabManager *tab_manager = nullptr;
    AppLogic::MapOperationHandler *map_operations = nullptr;
    UI::UnsavedChangesModal *unsaved_modal = nullptr;
    std::function<void(int)> request_close_tab;
    std::function<void()> on_close_properties_dialogs;
  };

  struct Context {
    ClientVersionManager *version_manager = nullptr;
    AppLogic::MapTabManager *tab_manager = nullptr;

    Services::ViewSettings *view_settings = nullptr;
    Domain::SelectionSettings *selection_settings = nullptr;
    Brushes::BrushSystem *brush_system = nullptr;

    Rendering::RenderingManager *rendering_manager = nullptr;

    UI::MapPanel *map_panel = nullptr;
    UI::MinimapWindow *minimap = nullptr;
    UI::IngameBoxWindow *ingame_box = nullptr;
    UI::BrowseTileWindow *browse_tile = nullptr;
    UI::PaletteWindowManager *palette_window_manager = nullptr;
    Presentation::MainWindow *main_window = nullptr;

    Controllers::MapInputController *input_controller = nullptr;
    AppLogic::MapOperationHandler *map_operations = nullptr;
    Brushes::BrushController *brush_controller = nullptr;
    Core::ICanvasModeService *mode_coordinator = nullptr;

    UI::UnsavedChangesModal *unsaved_modal = nullptr;

    std::function<void(int)> request_close_tab;
    std::function<void()> on_close_properties_dialogs;
    std::function<void(AppLogic::EditorSession *)> on_tab_session_switched;
    std::function<void()> on_open_export_minimap;
    std::function<void(std::unique_ptr<Domain::ChunkedMap>,
                       std::unique_ptr<Services::ClientDataService>,
                       std::unique_ptr<Services::SpriteManager>,
                       const Domain::Position &)>
        on_map_loaded;
  };

  static void wire(const Context &ctx);
  static void createInstantUnnamedMap(const NewMapContext &ctx);
  static void requestCloseTabWithUnsavedCheck(const CloseTabContext &ctx,
                                              int index);
};

} // namespace MapEditor
