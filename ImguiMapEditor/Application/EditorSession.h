#pragma once
#include "Core/IEditorSessionView.h"
#include "Domain/CopyBuffer.h"
#include "Domain/GamePreviewState.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/MapInstance.h"
#include "Domain/MinimapViewState.h"
#include "Domain/Search/SearchSessionState.h"
#include "Rendering/Frame/RenderingManager.h" // For SessionID
#include "Services/Preview/PreviewService.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Search/SearchResultLiveTracker.h"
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
class EditorSession : public Core::IEditorSessionView {
public:
  using SessionID = MapEditor::Rendering::RenderingManager::SessionID;

  explicit EditorSession(std::unique_ptr<Domain::MapInstance> document,
                         SessionID session_id,
                         Services::ClientDataService *client_data = nullptr);
  ~EditorSession() override;

  // Non-copyable, movable
  EditorSession(const EditorSession &) = delete;
  EditorSession &operator=(const EditorSession &) = delete;
  EditorSession(EditorSession &&) = default;
  EditorSession &operator=(EditorSession &&) = default;

  // Session ID
  SessionID getID() const noexcept override { return session_id_; }

  // Document access
  Domain::MapInstance *getDocument() { return document_.get(); }
  const Domain::MapInstance *getDocument() const { return document_.get(); }

  // Map access (Delegated)
  Domain::ChunkedMap *getMap() override { return document_->getMap(); }
  const Domain::ChunkedMap *getMap() const override {
    return document_->getMap();
  }

  // Non-owning service / settings accessors
  Services::ClientDataService *getClientData() const override {
    return client_data_;
  }
  void setSelectionSettings(const Domain::SelectionSettings *settings) noexcept {
    selection_settings_ = settings;
  }
  const Domain::SelectionSettings *getSelectionSettings() const noexcept {
    return selection_settings_;
  }
  void setViewSettings(const Services::ViewSettings *view_settings) noexcept {
    view_settings_ = view_settings;
  }
  const Services::ViewSettings *getViewSettings() const noexcept override {
    return view_settings_;
  }
  void setBrushSystem(Brushes::BrushSystem *brush_system) noexcept {
    brush_system_ = brush_system;
  }
  Brushes::BrushSystem *getBrushSystem() const noexcept override {
    return brush_system_;
  }

  // Selection access
  Services::Selection::SelectionService &getSelectionService() override {
    return *selection_service_;
  }
  const Services::Selection::SelectionService &
  getSelectionService() const override {
    return *selection_service_;
  }

  // Selection operations
  void selectRegion(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y,
                    int16_t z);
  void clearSelection() override;
  void deleteSelection() override;

  // Selection transformation helpers (undoable + precise tile invalidation)
  size_t borderizeSelection() override;
  size_t randomizeSelection() override;
  size_t rotateSelection(bool clockwise = true) override;

  // Undo/Redo (resolves ItemTypes via client_data_ and restores selection)
  bool canUndo() const override { return document_->canUndo(); }
  bool canRedo() const override { return document_->canRedo(); }
  std::string undo() override;
  std::string redo() override;
  Domain::History::HistoryManager &getHistoryManager() override {
    return document_->getHistoryManager();
  }

  // Metadata (Delegated)
  const std::filesystem::path &getFilePath() const {
    return document_->getFilePath();
  }
  void setFilePath(const std::filesystem::path &path) {
    document_->setFilePath(path);
  }
  [[nodiscard]] const std::optional<std::filesystem::file_time_type> &
  getDiskMtime() const noexcept {
    return document_->getDiskMtime();
  }
  void setDiskMtime(
      std::optional<std::filesystem::file_time_type> mtime) noexcept {
    document_->setDiskMtime(mtime);
  }
  void refreshDiskMtimeFromPath() noexcept {
    document_->refreshDiskMtimeFromPath();
  }
  std::string getDisplayName() const override { return document_->getDisplayName(); }

  // Dirty state (Delegated)
  bool isModified() const override { return document_->isModified(); }
  void setModified(bool modified) override {
    if (modified) {
      ++map_mutation_epoch_;
    }
    document_->setModified(modified);
  }
  [[nodiscard]] uint64_t getMapMutationEpoch() const noexcept override {
    return map_mutation_epoch_;
  }

  // Precise tile invalidation + dirty state notification (avoids invalidateAll)
  void notifyTilesMutated(std::span<const Domain::Position> positions);

  // Visual-only cache/index invalidation for uncommitted stroke updates and
  // cancelled-stroke rollbacks (NEVER marks document modified).
  void notifyTilesVisualRollback(std::span<const Domain::Position> positions);

  // Notify observers when the map's 3-axis format profile changes in-place
  // (e.g. Map Properties apply or Undo/Redo), even if modified_ was already true.
  void notifyFormatProfileChanged() override {
    if (document_) {
      document_->notifyFormatProfileChanged();
    }
  }

protected:
  void notifyTilesMutatedRange(const Domain::Position *positions,
                               size_t count) override {
    notifyTilesMutated(std::span<const Domain::Position>(positions, count));
  }
  void notifyTilesVisualRollbackRange(const Domain::Position *positions,
                                      size_t count) override {
    notifyTilesVisualRollback(
        std::span<const Domain::Position>(positions, count));
  }

public:

  // Incrementally reconciles Search Results & active canvas pulse for mutated tiles
  void reconcileSearchResults(std::span<const Domain::Position> positions);

  // Reconciles all tracked Search Results & active pulse after bulk map ops
  void reconcileTrackedSearchResults() override;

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
  using FormatProfileChangedCallback =
      Domain::MapInstance::FormatProfileChangedCallback;
  void setOnFormatProfileChangedCallback(FormatProfileChangedCallback cb) {
    document_->setOnFormatProfileChangedCallback(std::move(cb));
  }
  using MapBoundsChangedCallback =
      Domain::MapInstance::MapBoundsChangedCallback;
  void setOnMapBoundsChangedCallback(MapBoundsChangedCallback cb) {
    document_->setOnMapBoundsChangedCallback(std::move(cb));
  }

  // RME-style Paste Preview Mode
  bool isPasting() const override { return is_pasting_; }
  bool isPasteReplaceMode() const override { return paste_replace_mode_; }
  void startPaste(const std::vector<Domain::CopyBuffer::CopiedTile> &tiles,
                  bool replace_mode = false,
                  const Domain::IZoneClipboardPayload *zone_payload = nullptr) override;
  void cancelPaste() override;
  void confirmPaste(const Domain::Position &target_pos,
                    bool replace_mode = false) override;

  // View state (preserved when switching tabs)
  using ViewState = Core::SessionViewState;
  ViewState &getViewState() override { return view_state_; }
  const ViewState &getViewState() const override { return view_state_; }

  // Minimap state (preserved when switching tabs)
  Domain::MinimapViewState &getMinimapState() { return minimap_state_; }
  const Domain::MinimapViewState &getMinimapState() const {
    return minimap_state_;
  }

  // Ingame preview state (preserved when switching tabs)
  using IngamePreviewState = Domain::IngamePreviewState;
  IngamePreviewState &getIngamePreviewState() { return ingame_preview_state_; }
  const IngamePreviewState &getIngamePreviewState() const {
    return ingame_preview_state_;
  }

  // Browse Tile state (preserved when switching tabs)
  using BrowseTileState = Core::BrowseTileState;
  BrowseTileState &getBrowseTileState() override { return browse_tile_state_; }
  const BrowseTileState &getBrowseTileState() const override {
    return browse_tile_state_;
  }

  // Per-tab map-scoped brush & entity palette state (preserved across tab switches)
  Domain::MapBrushSessionState &getMapBrushState() noexcept {
    return map_brush_state_;
  }
  const Domain::MapBrushSessionState &getMapBrushState() const noexcept {
    return map_brush_state_;
  }

  // Per-tab search state (preserved across tab switches)
  Domain::Search::SearchSessionState &getSearchState() noexcept {
    return search_state_;
  }
  const Domain::Search::SearchSessionState &getSearchState() const noexcept {
    return search_state_;
  }

  // Per-tab search canvas pulse target (preserved across tab switches)
  const Domain::Search::SearchCanvasPulseTarget &
  getSearchPulseTarget() const noexcept override {
    return search_state_.canvasPulse();
  }
  void dismissSearchCanvasPulse() noexcept override {
    search_state_.dismissCanvasPulse();
  }

  // Preview service (centralized preview system)
  Services::Preview::PreviewService &getPreviewService() override {
    return preview_service_;
  }
  const Services::Preview::PreviewService &getPreviewService() const override {
    return preview_service_;
  }

  // BE-1: Per-session incremental map-wide Unique ID collision index
  [[nodiscard]] Services::Properties::PropertyUniquenessIndex &
  getUniquenessIndex() noexcept {
    return uniqueness_index_;
  }
  [[nodiscard]] const Services::Properties::PropertyUniquenessIndex &
  getUniquenessIndex() const noexcept {
    return uniqueness_index_;
  }
  void updateUniquenessIndexForTiles(
      std::span<const Domain::Position> positions);
  void invalidateUniquenessIndex() noexcept override { uniqueness_index_.invalidate(); }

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
  Domain::Search::SearchSessionState search_state_;
  Services::Search::SearchResultLiveTracker search_live_tracker_;

  // Preview service
  Services::Preview::PreviewService preview_service_;

  // BE-1: Incremental Unique ID index (lazy-built, updated per mutated tile)
  Services::Properties::PropertyUniquenessIndex uniqueness_index_;
};

} // namespace AppLogic
} // namespace MapEditor
