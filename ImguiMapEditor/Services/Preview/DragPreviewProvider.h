#pragma once
#include "Domain/Spatial/ChunkTileMask.h"
#include "IPreviewProvider.h"
#include "Services/Selection/SelectionService.h"
#include <cstddef>

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services::Preview {

/**
 * Preview provider for drag operations.
 *
 * Extracts only the selected pointer-free entities from the map, deduplicated
 * per tile and preserving ascending item stack order, following the cursor.
 */
class DragPreviewProvider : public IPreviewProvider {
public:
  /**
   * Create drag preview from selection.
   * @param selectionService Current selection service (must outlive provider)
   * @param map Map to extract items from (must outlive provider)
   * @param dragStartPos Position where drag started
   */
  DragPreviewProvider(const Selection::SelectionService &selectionService,
                      const Domain::ChunkedMap *map,
                      const Domain::Position &dragStartPos);

  // IPreviewProvider interface
  bool isActive() const override;
  Domain::Position getAnchorPosition() const override;
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override;
  void updateCursorPosition(const Domain::Position &cursor) override;
  [[nodiscard]] std::optional<PreviewFootprintMaskView>
  getFootprintMask() const override;
  [[nodiscard]] size_t getEstimatedTileCount() const override {
    return tiles_.size();
  }
  [[nodiscard]] size_t getEstimatedChunkCount() const override {
    return relativeMask_.chunkCount();
  }
  uint64_t getContentRevision() const noexcept override { return 1u; }
  bool isPasteOrDragPreview() const noexcept override { return true; }
  bool isAnchorInvariantRigid() const noexcept override { return true; }

private:
  const Selection::SelectionService *selection_service_;
  const Domain::ChunkedMap *map_;
  Domain::Position dragStartPos_;
  Domain::Position currentPos_{0, 0, 0};

  std::vector<PreviewTileData> tiles_;
  Domain::ChunkTileMask relativeMask_;
  PreviewBounds bounds_;

  void buildPreview();

  Domain::Position relativeToDragStart(const Domain::Position &pos) const noexcept {
    return Domain::Position{pos.x - dragStartPos_.x, pos.y - dragStartPos_.y,
                            static_cast<int16_t>(pos.z - dragStartPos_.z)};
  }
};

} // namespace MapEditor::Services::Preview
