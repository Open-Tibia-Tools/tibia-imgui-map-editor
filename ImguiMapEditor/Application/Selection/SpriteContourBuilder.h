#pragma once
#include "Application/Selection/ISelectionStrategy.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <vector>

namespace MapEditor::Rendering {
class SpriteAlphaMaskCache;
}

namespace MapEditor::AppLogic {

/**
 * Builds a merged 4-neighbor outer silhouette contour from one or more
 * SpritePartRects and their cached 1-bit alpha masks. Multi-tile sprites
 * share a single union mask so internal sub-tile seams are eliminated.
 */
struct SpriteContourBuilder {
  static constexpr int kMaxContourMaskDim = 256;
  static constexpr int kHatchPeriodPx = 4;

  [[nodiscard]] static int computeHatchPeriodPx(float zoom) noexcept;

  static void appendRectPerimeter(const glm::vec2 &min_px,
                                  const glm::vec2 &max_px,
                                  std::vector<ContourSegment> &out_segments);

  static void appendRectHatch(const glm::vec2 &min_px, const glm::vec2 &max_px,
                              std::vector<ContourSegment> &out_hatch_segments,
                              int hatch_period_px = kHatchPeriodPx);

  static void
  build(std::span<const Rendering::SpritePartRect> parts,
        const Rendering::SpriteAlphaMaskCache *cache, glm::vec2 &io_min_px,
        glm::vec2 &io_max_px, std::vector<ContourSegment> &out_segments,
        std::span<const Rendering::SpritePartRect> occluder_parts = {},
        std::vector<ContourSegment> *out_hatch_segments = nullptr,
        int hatch_period_px = kHatchPeriodPx);
};

} // namespace MapEditor::AppLogic
