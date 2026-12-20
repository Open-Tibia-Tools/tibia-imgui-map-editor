#pragma once
#include "ISelectionStrategy.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include <cstddef>

namespace MapEditor {
namespace Services {
class ClientDataService;
}
} // namespace MapEditor

namespace MapEditor::AppLogic {

/**
 * Pixel-Perfect Selection Strategy.
 * Matches TileRendererDiagonal's exact reverse diagonal & 4-stage render order
 * using SpriteGeometry and O(1) SpriteAlphaMaskCache hit testing strictly on
 * active_floor (REDUX parity).
 */
class PixelPerfectSelectionStrategy : public ISelectionStrategy {
public:
  explicit PixelPerfectSelectionStrategy(
      Services::ClientDataService *client_data);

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

  Services::ClientDataService *client_data_ = nullptr;
  mutable Rendering::SpriteAlphaMaskCache fallback_mask_cache_;
  mutable int cached_search_range_ = 4;
  mutable size_t cached_item_count_ = 0;
  mutable uint64_t cached_sprite_cache_gen_ = 0;
  mutable bool cached_check_dims_ = false;
  mutable bool search_range_valid_ = false;
};

} // namespace MapEditor::AppLogic
