#include "SpriteContourBuilder.h"
#include <algorithm>
#include <cmath>

namespace MapEditor::Rendering {

int SpriteContourBuilder::computeHatchPeriodPx(float zoom) noexcept {
  if (zoom <= 0.0f || zoom >= 1.0f) {
    return kHatchPeriodPx;
  }
  return std::max(
      kHatchPeriodPx,
      static_cast<int>(std::lround(4.0f / std::max(zoom, 0.025f))));
}

} // namespace MapEditor::Rendering
