#pragma once

#include <functional>
#include <memory>

// Forward declarations
namespace MapEditor::Domain {
struct Position;
namespace Tileset {
class TilesetRegistry;
}
namespace Palette {
class PaletteRegistry;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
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
class IEditorSessionView;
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
    std::function<void(const Services::ClientDataService *)>
        on_client_data_changed;
    std::function<void(Services::SpriteManager *)> on_sprite_manager_changed;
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
  void bindSession(Core::IEditorSessionView *session,
                   const Services::ClientDataService *client_data,
                   Services::SpriteManager *sprite_manager,
                   Domain::Tileset::TilesetRegistry *tileset_registry,
                   Domain::Palette::PaletteRegistry *palette_registry,
                   const Domain::Position *initial_camera_pos = nullptr,
                   bool reuse_workspace_client = false);

  /**
   * Unbind the workspace tools.
   * Clears references to the session and map data to prevent use-after-free.
   * Should be called when the active session is closed or destroyed.
   */
  void unbindSession();

  using SearchSessionBoundCallback =
      std::function<void(const Core::IEditorSessionView *,
                         const Services::ClientDataService *)>;
  void setSearchSessionBoundCallback(SearchSessionBoundCallback cb) {
    on_search_session_bound_ = std::move(cb);
  }
  void setSearchSessionUnboundCallback(std::function<void()> cb) {
    on_search_session_unbound_ = std::move(cb);
  }
  void setClosePropertiesDialogsCallback(std::function<void()> cb) {
    hooks_.on_close_properties_dialogs = std::move(cb);
  }
  void setReplaceSessionBoundCallback(
      std::function<void(Core::IEditorSessionView *)> cb) {
    on_replace_session_bound_ = std::move(cb);
  }
  void setReplaceSessionUnboundCallback(std::function<void()> cb) {
    on_replace_session_unbound_ = std::move(cb);
  }
  void setParitySessionBoundCallback(
      std::function<void(Core::IEditorSessionView *)> cb) {
    on_parity_session_bound_ = std::move(cb);
  }
  void setParitySessionUnboundCallback(std::function<void()> cb) {
    on_parity_session_unbound_ = std::move(cb);
  }

private:
  UI::MapPanel &map_panel_;
  UI::MinimapWindow &minimap_window_;
  UI::BrowseTileWindow &browse_tile_window_;
  UI::PaletteWindowManager *palette_window_manager_ = nullptr;
  Brushes::BrushController &brush_controller_;
  Core::ICanvasModeService &mode_service_;
  SessionHooks hooks_;
  SearchSessionBoundCallback on_search_session_bound_;
  std::function<void()> on_search_session_unbound_;
  std::function<void(Core::IEditorSessionView *)> on_replace_session_bound_;
  std::function<void()> on_replace_session_unbound_;
  std::function<void(Core::IEditorSessionView *)> on_parity_session_bound_;
  std::function<void()> on_parity_session_unbound_;
  bool palette_state_restored_ = false;
};

} // namespace MapEditor::Presentation
