#include "WorkspaceController.h"
#include "Brushes/BrushController.h"
#include "Core/ICanvasModeService.h"
#include "Core/IEditorSessionView.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewService.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include <utility>

namespace MapEditor::Presentation {

WorkspaceController::WorkspaceController(
    UI::MapPanel &map_panel, UI::MinimapWindow &minimap_window,
    UI::BrowseTileWindow &browse_tile_window,
    UI::PaletteWindowManager *palette_window_manager,
    Brushes::BrushController &brush_controller,
    Core::ICanvasModeService &mode_service, SessionHooks hooks)
    : map_panel_(map_panel), minimap_window_(minimap_window),
      browse_tile_window_(browse_tile_window),
      palette_window_manager_(palette_window_manager),
      brush_controller_(brush_controller), mode_service_(mode_service),
      hooks_(std::move(hooks)) {}

void WorkspaceController::bindSession(
    Core::IEditorSessionView *session,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager,
    Domain::Tileset::TilesetRegistry *tileset_registry,
    Domain::Palette::PaletteRegistry *palette_registry,
    const Domain::Position *initial_camera_pos,
    bool reuse_workspace_client) {
  if (!reuse_workspace_client && hooks_.on_close_properties_dialogs) {
    hooks_.on_close_properties_dialogs();
  }

  map_panel_.setEditorSession(session);
  if (session && session->getMap()) {
    map_panel_.setMapBounds(session->getMap()->getWidth(),
                            session->getMap()->getHeight());
    if (sprite_manager) {
      sprite_manager->setActiveFluidMapping(
          session->getMap()->getFormatProfile().fluid_mapping);
    }
  }
  if (initial_camera_pos) {
    map_panel_.centerOnTile(*initial_camera_pos);
  }

  // 2. Notify peer controllers via injected hooks
  if (hooks_.on_client_data_changed) {
    hooks_.on_client_data_changed(client_data);
  }
  if (hooks_.on_sprite_manager_changed) {
    hooks_.on_sprite_manager_changed(sprite_manager);
  }

  // 4. Update Minimap
  minimap_window_.setMap(session ? session->getMap() : nullptr, client_data);

  // 5. Reset BrowseTileWindow transient view state for new session
  browse_tile_window_.reset();

  // 6. Initialize PaletteWindowManager (only initialize & restore layout on
  // initial workspace load so second-tab opens preserve in-session layout)
  if (palette_window_manager_ && tileset_registry && palette_registry) {
    if (!reuse_workspace_client || !palette_state_restored_) {
      palette_window_manager_->initialize(client_data, sprite_manager,
                                          &brush_controller_, *tileset_registry,
                                          *palette_registry);
      palette_window_manager_->setMapSession(
          session ? session->getMap() : nullptr,
          session ? &session->getHistoryManager() : nullptr);
      palette_window_manager_->restoreState();
      palette_state_restored_ = true;
    } else {
      palette_window_manager_->setMapSession(
          session ? session->getMap() : nullptr,
          session ? &session->getHistoryManager() : nullptr);
    }
  }

  // 7. Update BrushController
  if (session) {
    brush_controller_.initialize(session->getMap(),
                                 &session->getHistoryManager(), client_data,
                                 session->getID());

    // Wire preview service & selection mask (selecting a brush preserves SelectionService)
    brush_controller_.setPreviewService(&session->getPreviewService());
    brush_controller_.setSelectionService(&session->getSelectionService());
    brush_controller_.refreshPreviewProvider();
  }

  if (on_search_session_bound_) {
    on_search_session_bound_(session, client_data);
  }
  if (on_replace_session_bound_) {
    on_replace_session_bound_(session);
  }
  if (on_parity_session_bound_) {
    on_parity_session_bound_(session);
  }
}

void WorkspaceController::unbindSession() {
  if (hooks_.on_close_properties_dialogs) {
    hooks_.on_close_properties_dialogs();
  }
  if (on_parity_session_unbound_) {
    on_parity_session_unbound_();
  }
  if (on_search_session_unbound_) {
    on_search_session_unbound_();
  }
  if (on_replace_session_unbound_) {
    on_replace_session_unbound_();
  }

  map_panel_.setEditorSession(nullptr);

  if (hooks_.on_client_data_changed) {
    hooks_.on_client_data_changed(nullptr);
  }
  if (hooks_.on_sprite_manager_changed) {
    hooks_.on_sprite_manager_changed(nullptr);
  }

  minimap_window_.setMap(nullptr, nullptr);

  browse_tile_window_.reset();

  // Reset controllers that hold pointers to session/client data
  mode_service_.forgetSelectedBrush();
  brush_controller_.setSelectionService(nullptr);
  brush_controller_.initialize(nullptr, nullptr, nullptr);
  brush_controller_.refreshPreviewProvider();
  brush_controller_.setPreviewService(nullptr);
  if (palette_window_manager_) {
    palette_window_manager_->unbindSession();
  }
  palette_state_restored_ = false;
}

} // namespace MapEditor::Presentation
