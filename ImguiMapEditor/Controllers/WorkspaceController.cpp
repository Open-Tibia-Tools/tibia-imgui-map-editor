#include "WorkspaceController.h"
#include "Application/EditorSession.h"
#include "Brushes/BrushController.h"
#include "Core/ICanvasModeService.h"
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
    AppLogic::EditorSession *session, Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager,
    Services::ViewSettings *view_settings,
    Domain::Tileset::TilesetRegistry *tileset_registry,
    Domain::Palette::PaletteRegistry *palette_registry,
    const Domain::Position *initial_camera_pos) {
  if (hooks_.on_close_properties_dialogs) {
    hooks_.on_close_properties_dialogs();
  }
  current_map_ = session ? session->getMap() : nullptr;

  map_panel_.setEditorSession(session);
  if (session && session->getMap()) {
    map_panel_.setMapBounds(session->getMap()->getWidth(),
                            session->getMap()->getHeight());
  }
  if (initial_camera_pos) {
    map_panel_.setCameraCenter(*initial_camera_pos);
  }

  // 2. Notify peer controllers via injected hooks
  if (hooks_.on_client_data_changed) {
    hooks_.on_client_data_changed(client_data);
  }
  if (hooks_.on_sprite_manager_changed) {
    hooks_.on_sprite_manager_changed(sprite_manager);
  }
  if (hooks_.on_search_map_loaded) {
    hooks_.on_search_map_loaded(session ? session->getMap() : nullptr,
                                client_data, sprite_manager, view_settings);
  }

  // 4. Update Minimap
  minimap_window_.setMap(session ? session->getMap() : nullptr, client_data);

  // 5. Update BrowseTileWindow
  browse_tile_window_.setMap(session ? session->getMap() : nullptr, client_data,
                             sprite_manager);
  if (session) {
    browse_tile_window_.setSelection(&session->getSelectionService());
    browse_tile_window_.setSession(session, session);
  }

  // 6. Initialize PaletteWindowManager (now requires both registries)
  if (palette_window_manager_ && tileset_registry && palette_registry) {
    palette_window_manager_->initialize(client_data, sprite_manager,
                                        &brush_controller_, *tileset_registry,
                                        *palette_registry);
    palette_window_manager_->setMapSession(
        session ? session->getMap() : nullptr,
        session ? &session->getHistoryManager() : nullptr);
    palette_window_manager_->restoreState();
  }

  // 7. Update BrushController
  if (session) {
    brush_controller_.initialize(session->getMap(),
                                 &session->getHistoryManager(), client_data);

    // Wire preview service & selection mask (selecting a brush preserves SelectionService)
    brush_controller_.setPreviewService(&session->getPreviewService());
    brush_controller_.setSelectionService(&session->getSelectionService());
    brush_controller_.refreshPreviewProvider();
  }
}

void WorkspaceController::unbindSession() {
  if (hooks_.on_close_properties_dialogs) {
    hooks_.on_close_properties_dialogs();
  }

  // Cancel incremental search and clean up cached results for this session's map
  if (current_map_ && hooks_.on_search_forget_map) {
    hooks_.on_search_forget_map(current_map_);
  }
  if (hooks_.on_search_cancel) {
    hooks_.on_search_cancel();
  }
  if (hooks_.on_search_map_loaded) {
    hooks_.on_search_map_loaded(nullptr, nullptr, nullptr, nullptr);
  }
  current_map_ = nullptr;

  map_panel_.setEditorSession(nullptr);

  if (hooks_.on_client_data_changed) {
    hooks_.on_client_data_changed(nullptr);
  }
  if (hooks_.on_sprite_manager_changed) {
    hooks_.on_sprite_manager_changed(nullptr);
  }

  minimap_window_.setMap(nullptr, nullptr);

  browse_tile_window_.setMap(nullptr, nullptr, nullptr);
  browse_tile_window_.setSelection(nullptr);
  browse_tile_window_.setSession(nullptr, nullptr);

  // Reset controllers that hold pointers to session/client data
  mode_service_.forgetSelectedBrush();
  brush_controller_.setSelectionService(nullptr);
  brush_controller_.initialize(nullptr, nullptr, nullptr);
  brush_controller_.refreshPreviewProvider();
  brush_controller_.setPreviewService(nullptr);
  if (palette_window_manager_) {
    palette_window_manager_->unbindSession();
  }
}

} // namespace MapEditor::Presentation
