#pragma once

#include <functional>
#include <memory>

// Forward declarations
namespace MapEditor::Domain {
struct Position;
class ChunkedMap;
namespace Tileset {
class TilesetRegistry;
}
namespace Palette {
class PaletteRegistry;
}
} // namespace MapEditor::Domain

namespace MapEditor::AppLogic {
class EditorSession;
}

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace MapEditor::Services

namespace MapEditor::UI {
class MapPanel;
class MinimapWindow;
class BrowseTileWindow;
class PaletteWindowManager;
} // namespace MapEditor::UI

namespace MapEditor::Brushes {
class BrushController;
}

namespace MapEditor::Core {
class ICanvasModeService;
}

namespace MapEditor::Presentation {

/**
 * Controller responsible for synchronizing UI workspace tools with the active
 * editor session. Manages the "View" aspect of the current session across
 * multiple components.
 */
class WorkspaceController {
public:
  struct SessionHooks {
    std::function<void(Services::ClientDataService *)> on_client_data_changed;
    std::function<void(Services::SpriteManager *)> on_sprite_manager_changed;
    std::function<void(Domain::ChunkedMap *, Services::ClientDataService *,
                       Services::SpriteManager *, Services::ViewSettings *)>
        on_search_map_loaded;
    std::function<void(const Domain::ChunkedMap *)> on_search_forget_map;
    std::function<void()> on_search_cancel;
    std::function<void()> on_close_properties_dialogs;
  };

  WorkspaceController(UI::MapPanel &map_panel,
                      UI::MinimapWindow &minimap_window,
                      UI::BrowseTileWindow &browse_tile_window,
                      UI::PaletteWindowManager *palette_window_manager,
                      Brushes::BrushController &brush_controller,
                      Core::ICanvasModeService &mode_service,
                      SessionHooks hooks);

  /**
   * Bind the workspace tools to a new active session.
   * Updates all UI components with the new map, client data, and renderer.
   */
  void bindSession(AppLogic::EditorSession *session,
                   Services::ClientDataService *client_data,
                   Services::SpriteManager *sprite_manager,
                   Services::ViewSettings *view_settings,
                   Domain::Tileset::TilesetRegistry *tileset_registry,
                   Domain::Palette::PaletteRegistry *palette_registry,
                   const Domain::Position *initial_camera_pos = nullptr);

  /**
   * Unbind the workspace tools.
   * Clears references to the session and map data to prevent use-after-free.
   * Should be called when the active session is closed or destroyed.
   */
  void unbindSession();

private:
  UI::MapPanel &map_panel_;
  UI::MinimapWindow &minimap_window_;
  UI::BrowseTileWindow &browse_tile_window_;
  UI::PaletteWindowManager *palette_window_manager_ = nullptr;
  Brushes::BrushController &brush_controller_;
  Core::ICanvasModeService &mode_service_;
  SessionHooks hooks_;
  const Domain::ChunkedMap* current_map_ = nullptr;
};

} // namespace MapEditor::Presentation
