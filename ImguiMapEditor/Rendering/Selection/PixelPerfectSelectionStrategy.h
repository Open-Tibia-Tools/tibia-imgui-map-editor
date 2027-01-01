#pragma once
#include "ISelectionStrategy.h"
#include "Rendering/Selection/TilePartCollector.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"

namespace MapEditor {
namespace Services {
class ClientDataService;
}
} // namespace MapEditor

namespace MapEditor::Rendering {

/**
 * Pixel-Perfect Selection Strategy.
 * Matches TileRendererDiagonal's exact reverse diagonal & 4-stage render order
 * using SpriteGeometry and O(1) SpriteAlphaMaskCache hit testing strictly on
 * active_floor (REDUX parity).
 */
class PixelPerfectSelectionStrategy : public ISelectionStrategy {
public:
  explicit PixelPerfectSelectionStrategy(
      const Services::ClientDataService *client_data);

  [[nodiscard]] Domain::Selection::SelectionEntry
  selectAt(const Domain::ChunkedMap *map, const Domain::Position &pos,
           const glm::vec2 &pixel_offset = {0.0f, 0.0f},
           const SelectionPickContext &ctx = {}) const override;

  [[nodiscard]] HoverTargetInfo
  pickHoverTarget(const Domain::ChunkedMap *map, const Domain::Position &pos,
                  const glm::vec2 &pixel_offset = {0.0f, 0.0f},
                  const SelectionPickContext &ctx = {}) const override;

private:
  [[nodiscard]] HoverTargetInfo
  pickInternal(const Domain::ChunkedMap *map, const Domain::Position &pos,
               const glm::vec2 &pixel_offset,
               const SelectionPickContext &ctx) const;

  [[nodiscard]] int computeSearchRange(const SelectionPickContext &ctx) const;

  const Services::ClientDataService *client_data_ = nullptr;
  mutable Rendering::SpriteAlphaMaskCache fallback_mask_cache_;
  mutable TilePartCollector::SearchRangeCache search_range_cache_{};
};

} // namespace MapEditor::Rendering
