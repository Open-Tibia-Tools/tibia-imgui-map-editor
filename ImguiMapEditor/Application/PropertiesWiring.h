#pragma once

#include "Core/TeleportPreviewTypes.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstdint>
#include <functional>

namespace MapEditor {

class ClientVersionManager;
struct DialogContainer;

namespace AppLogic {
class EditorSession;
class HotkeyController;
class MapTabManager;
} // namespace AppLogic

namespace Brushes {
class BrushController;
class BrushSystem;
} // namespace Brushes

namespace Controllers {
class MapInputController;
class SearchController;
} // namespace Controllers

namespace Core {
class ICanvasModeService;
} // namespace Core

namespace Domain {
struct SelectionSettings;
} // namespace Domain

namespace Presentation {
class WorkspaceController;
} // namespace Presentation

namespace Rendering {
struct AnimationTicks;
class RenderingManager;
} // namespace Rendering

namespace Services {
struct AppSettings;
class ClipboardService;
class TechnicalItemRegistry;
struct ViewSettings;
} // namespace Services

namespace UI {
class BrowseTileWindow;
class MapPanel;
class MinimapWindow;
class PaletteWindowManager;
} // namespace UI

/**
 * Dedicated Application-layer wiring collaborator for the Properties subsystem:
 * - Wires dockable BrowseTileWindow callbacks, MapInputController double-click
 *   and FE-3 teleport eyedropper hooks, HotkeyController Esc/Ctrl+B hooks, and
 *   WorkspaceController session-close cleanup.
 * - Builds ProcessContext / MapContextActionDispatcher::Context cleanly.
 * - Cancels all 3 properties controllers on tab switch, tab close, session
 *   destroy, map reload, and client unload.
 */
class PropertiesWiring {
public:
  struct Context {
    AppLogic::MapTabManager *tab_manager = nullptr;
    ClientVersionManager *version_manager = nullptr;
    Services::AppSettings *app_settings = nullptr;
    Services::ViewSettings *view_settings = nullptr;
    const Domain::SelectionSettings *selection_settings = nullptr;
    Brushes::BrushSystem *brush_system = nullptr;
    Brushes::BrushController *brush_controller = nullptr;
    Core::ICanvasModeService *mode_coordinator = nullptr;
    Rendering::RenderingManager *rendering_manager = nullptr;
    UI::MapPanel *map_panel = nullptr;
    UI::MinimapWindow *minimap = nullptr;
    UI::BrowseTileWindow *browse_tile = nullptr;
    UI::PaletteWindowManager *palette_window_manager = nullptr;
    Controllers::MapInputController *input_controller = nullptr;
    AppLogic::HotkeyController *hotkey = nullptr;
    Controllers::SearchController *search_controller = nullptr;
    Presentation::WorkspaceController *workspace_controller = nullptr;
    DialogContainer *dialogs = nullptr;
    Services::ClipboardService *clipboard = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    const Rendering::AnimationTicks *anim_ticks = nullptr;
    std::function<void()> on_replace_selected_tiles;
  };

  static void wire(const Context &ctx);

  static bool openEntityProperties(
      const Context &ctx,
      const Services::Properties::PropertyTarget &target);

  static void cancelAll(DialogContainer *dialogs) noexcept;

  static void cancelForSession(DialogContainer *dialogs,
                               uint64_t session_id) noexcept;

  static void selectRawBrush(const Context &ctx, uint16_t server_id);

  [[nodiscard]] static Core::TeleportPreviewProvider
  buildTeleportPreviewProvider(const Context &ctx,
                               AppLogic::EditorSession *active);
  static Core::TeleportPreviewProvider
  buildTeleportPreviewProvider(const Context &&,
                               AppLogic::EditorSession *) = delete;

  [[nodiscard]] static Presentation::EntityPropertiesController::ProcessContext
  buildEntityProcessContext(const Context &ctx,
                            AppLogic::EditorSession *active);
  static Presentation::EntityPropertiesController::ProcessContext
  buildEntityProcessContext(const Context &&,
                            AppLogic::EditorSession *) = delete;

  [[nodiscard]] static Presentation::MapContextActionDispatcher::Context
  buildContextMenuDispatchContext(const Context &ctx,
                                  AppLogic::EditorSession &active);

  static void processBrowseTileFrame(const Context &ctx,
                                     AppLogic::EditorSession *active);

  static void processDialogsFrame(const Context &ctx,
                                  AppLogic::EditorSession *active);
};

} // namespace MapEditor
