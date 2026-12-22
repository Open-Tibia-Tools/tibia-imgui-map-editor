#pragma once
#include "Domain/CopyBuffer.h"
#include "Domain/GamePreviewState.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/MapInstance.h"
#include "Domain/MinimapViewState.h"
#include "Rendering/Frame/RenderingManager.h" // For SessionID
#include "Rendering/Selection/SelectionDataProviderAdapter.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>

namespace MapEditor {

namespace Brushes {
class BrushSystem;
}

namespace Domain {
struct SelectionSettings;
}

namespace Services {
class ClientDataService;
struct ViewSettings;
} // namespace Services

namespace AppLogic {

/**
 * Per-map editing session.
 * Bundles map data + selection state + view state + undo history.
 * One EditorSession per open tab.
 */
class EditorSession {
public:
  using SessionID = MapEditor::Rendering::RenderingManager::SessionID;

  explicit EditorSession(std::unique_ptr<Domain::MapInstance> document,
                         SessionID session_id,
                         Services::ClientDataService *client_data = nullptr);
  ~EditorSession();

  // Non-copyable, movable
  EditorSession(const EditorSession &) = delete;
  EditorSession &operator=(const EditorSession &) = delete;
  EditorSession(EditorSession &&) = default;
  EditorSession &operator=(EditorSession &&) = default;

  // Session ID
  SessionID getID() const { return session_id_; }

  // Document access
  Domain::MapInstance *getDocument() { return document_.get(); }
  const Domain::MapInstance *getDocument() const { return document_.get(); }

  // Map access (Delegated)
  Domain::ChunkedMap *getMap() { return document_->getMap(); }
  const Domain::ChunkedMap *getMap() const { return document_->getMap(); }

  // Non-owning service / settings accessors
  Services::ClientDataService *getClientData() const { return client_data_; }
  void setSelectionSettings(const Domain::SelectionSettings *settings) noexcept {
    selection_settings_ = settings;
  }
  const Domain::SelectionSettings *getSelectionSettings() const noexcept {
    return selection_settings_;
  }
  void setViewSettings(const Services::ViewSettings *view_settings) noexcept {
    view_settings_ = view_settings;
  }
  const Services::ViewSettings *getViewSettings() const noexcept {
    return view_settings_;
  }
  void setBrushSystem(Brushes::BrushSystem *brush_system) noexcept {
    brush_system_ = brush_system;
  }
  Brushes::BrushSystem *getBrushSystem() const noexcept {
    return brush_system_;
  }

  // Selection access
  Services::Selection::SelectionService &getSelectionService() {
    return *selection_service_;
  }
  const Services::Selection::SelectionService &getSelectionService() const {
    return *selection_service_;
  }

  /**
   * Get selection data provider for rendering layer.
   * Returns adapter that implements ISelectionDataProvider interface.
   */
  const Rendering::ISelectionDataProvider *getSelectionProvider() const {
    return &selection_adapter_;
  }

  // Selection operations
  void selectRegion(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y,
                    int16_t z);
  void clearSelection();
  void deleteSelection();

  // Selection transformation helpers (undoable + precise tile invalidation)
  size_t borderizeSelection();
  size_t randomizeSelection();
  size_t rotateSelection(bool clockwise = true);

  // Undo/Redo (resolves ItemTypes via client_data_ and restores selection)
  bool canUndo() const { return document_->canUndo(); }
  bool canRedo() const { return document_->canRedo(); }
  std::string undo();
  std::string redo();
  Domain::History::HistoryManager &getHistoryManager() {
    return document_->getHistoryManager();
  }

  // Metadata (Delegated)
  const std::filesystem::path &getFilePath() const {
    return document_->getFilePath();
  }
  void setFilePath(const std::filesystem::path &path) {
    document_->setFilePath(path);
  }
  std::string getDisplayName() const { return document_->getDisplayName(); }

  // Dirty state (Delegated)
  bool isModified() const { return document_->isModified(); }
  void setModified(bool modified) {
    if (modified) {
      ++map_mutation_epoch_;
    }
    document_->setModified(modified);
  }
  [[nodiscard]] uint64_t getMapMutationEpoch() const noexcept {
    return map_mutation_epoch_;
  }

  // Precise tile invalidation + dirty state notification (avoids invalidateAll)
  void notifyTilesMutated(std::span<const Domain::Position> positions);

  // Modified callback (Delegated)
  using ModifiedCallback = Domain::MapInstance::ModifiedCallback;
  void setOnModifiedCallback(ModifiedCallback cb) {
    document_->setOnModifiedCallback(std::move(cb));
  }
  using TilesMutatedCallback = Domain::MapInstance::TilesMutatedCallback;
  void setOnTilesMutatedCallback(TilesMutatedCallback cb) {
    on_tiles_mutated_callback_ = cb;
    document_->setOnTilesMutatedCallback(std::move(cb));
  }

  // RME-style Paste Preview Mode
  bool isPasting() const { return is_pasting_; }
  bool isPasteReplaceMode() const { return paste_replace_mode_; }
  void startPaste(const std::vector<Domain::CopyBuffer::CopiedTile> &tiles,
                  bool replace_mode = false,
                  const Domain::IZoneClipboardPayload *zone_payload = nullptr);
  void cancelPaste();
  void confirmPaste(const Domain::Position &target_pos,
                    bool replace_mode = false);

  // View state (preserved when switching tabs)
  struct ViewState {
    float camera_x = 0.0f;
    float camera_y = 0.0f;
    float zoom = 1.0f;
    int current_floor = 7;
    // Per-map lighting settings
    bool lighting_enabled = false;
    int server_light_intensity = 40;
    int server_light_color = 215;
    int client_ambient_percent = 0;
    int ambient_light = 128; // Legacy compat
    // Per-map window visibility
    bool show_ingame_box = false;
  };
  ViewState &getViewState() { return view_state_; }
  const ViewState &getViewState() const { return view_state_; }

  // Minimap state (preserved when switching tabs)
  Domain::MinimapViewState &getMinimapState() { return minimap_state_; }
  const Domain::MinimapViewState &getMinimapState() const {
    return minimap_state_;
  }

  // Ingame preview state (preserved when switching tabs)
  struct IngamePreviewState {
    bool initialized = false;
    bool is_open = false;
    int32_t locked_x = 0;
    int32_t locked_y = 0;
    int16_t locked_z = 7;
    // Configurable preview dimensions
    int width_tiles = 15;
    int height_tiles = 11;
    Domain::GamePreviewState game_state;
  };
  IngamePreviewState &getIngamePreviewState() { return ingame_preview_state_; }
  const IngamePreviewState &getIngamePreviewState() const {
    return ingame_preview_state_;
  }

  // Browse Tile state (preserved when switching tabs)
  struct BrowseTileState {
    bool is_open = false;
  };
  BrowseTileState &getBrowseTileState() { return browse_tile_state_; }
  const BrowseTileState &getBrowseTileState() const {
    return browse_tile_state_;
  }

  // Per-tab map-scoped brush & entity palette state (preserved across tab switches)
  Domain::MapBrushSessionState &getMapBrushState() noexcept {
    return map_brush_state_;
  }
  const Domain::MapBrushSessionState &getMapBrushState() const noexcept {
    return map_brush_state_;
  }

  // Preview service (centralized preview system)
  Services::Preview::PreviewService &getPreviewService() {
    return preview_service_;
  }
  const Services::Preview::PreviewService &getPreviewService() const {
    return preview_service_;
  }

private:
  std::unique_ptr<Domain::MapInstance> document_;
  std::unique_ptr<Services::Selection::SelectionService> selection_service_;
  Services::ClientDataService *client_data_ = nullptr;
  const Domain::SelectionSettings *selection_settings_ = nullptr;
  const Services::ViewSettings *view_settings_ = nullptr;
  Brushes::BrushSystem *brush_system_ = nullptr;
  SessionID session_id_;
  TilesMutatedCallback on_tiles_mutated_callback_;
  uint64_t map_mutation_epoch_ = 0;

  // Paste Preview State
  bool is_pasting_ = false;
  bool paste_replace_mode_ = false;
  std::vector<Domain::CopyBuffer::CopiedTile> paste_preview_;
  std::unique_ptr<Domain::IZoneClipboardPayload> paste_zone_payload_;

  ViewState view_state_;
  Domain::MinimapViewState minimap_state_;
  IngamePreviewState ingame_preview_state_;
  BrowseTileState browse_tile_state_;
  Domain::MapBrushSessionState map_brush_state_;

  // Preview service
  Services::Preview::PreviewService preview_service_;

  // Selection adapter for rendering (wraps SelectionService to ISelectionDataProvider)
  mutable Rendering::SelectionDataProviderAdapter selection_adapter_;
};

} // namespace AppLogic
} // namespace MapEditor
