#pragma once

namespace MapEditor::Rendering {

/**
 * Shared zoom-adaptive diagonal hatch period helper for GPU silhouette and
 * tile-span fallback overlays.
 */
struct SpriteContourBuilder {
  static constexpr int kHatchPeriodPx = 4;

  [[nodiscard]] static int computeHatchPeriodPx(float zoom) noexcept;
};

} // namespace MapEditor::Rendering
