#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>

namespace MapEditor::Presentation {

inline constexpr ImU32 kPreviewInvalidTileTint = IM_COL32(255, 64, 64, 160);

struct PreviewItemPatternLayout {
  int width = 1;
  int height = 1;
  int layers = 1;
  size_t patternOffset = 0;
};

struct PreviewRenderEntry {
  bool isOccluder = false;
  size_t index = 0;
  Domain::Position worldPos{};
};

struct PreviewEraseSpan {
  int32_t z = 0;
  int32_t y = 0;
  int32_t x0 = 0;
  int32_t x1 = 0;
};

struct PreviewZoneSpan {
  int32_t z = 0;
  int32_t y = 0;
  int32_t x0 = 0;
  int32_t x1 = 0;
  uint32_t zone_color = 0;
  bool is_invalid = false;
};

struct PreviewEdgeSegment {
  int32_t z = 0;
  int32_t x0 = 0;
  int32_t y0 = 0;
  int32_t x1 = 0;
  int32_t y1 = 0;
  uint32_t zone_color = 0;
  bool is_invalid = false;
};

[[nodiscard]] inline constexpr ImU32 resolvePreviewTileTintU32(
    const Services::Preview::PreviewTileData &tile, ImU32 baseTint) noexcept {
  if (tile.is_invalid) {
    return kPreviewInvalidTileTint;
  }
  return tile.is_erase_preview ? IM_COL32_WHITE : baseTint;
}

[[nodiscard]] inline glm::vec4 unpackPreviewImU32Tint(ImU32 color) noexcept {
  return glm::vec4(
      static_cast<float>((color >> IM_COL32_R_SHIFT) & 0xFFu) / 255.0f,
      static_cast<float>((color >> IM_COL32_G_SHIFT) & 0xFFu) / 255.0f,
      static_cast<float>((color >> IM_COL32_B_SHIFT) & 0xFFu) / 255.0f,
      static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFFu) / 255.0f);
}

[[nodiscard]] inline ImU32
getPreviewStyleColor(Services::Preview::PreviewStyle style) noexcept {
  switch (style) {
  case Services::Preview::PreviewStyle::Ghost:
    return IM_COL32(180, 200, 255, 153);
  case Services::Preview::PreviewStyle::Outline:
    return IM_COL32(240, 245, 255, 180);
  default:
    return IM_COL32(180, 200, 255, 153);
  }
}

[[nodiscard]] inline glm::vec2
previewTileToScreen(const Domain::Position &pos, int currentFloor,
                    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
                    const glm::vec2 &viewportSize, float zoom) {
  const float floorOffset =
      Rendering::FloorIterator::getFloorOffset(currentFloor, pos.z) * zoom;
  glm::vec2 localOffset(static_cast<float>(pos.x) - cameraPos.x,
                        static_cast<float>(pos.y) - cameraPos.y);
  localOffset *= Config::Rendering::TILE_SIZE * zoom;
  localOffset.x -= floorOffset;
  localOffset.y -= floorOffset;
  return viewportPos + viewportSize * 0.5f + localOffset;
}

[[nodiscard]] inline bool
isPreviewInViewport(const glm::vec2 &screenPos, const glm::vec2 &viewportPos,
                    const glm::vec2 &viewportSize, float margin) noexcept {
  return screenPos.x >= viewportPos.x - margin &&
         screenPos.x <= viewportPos.x + viewportSize.x + margin &&
         screenPos.y >= viewportPos.y - margin &&
         screenPos.y <= viewportPos.y + viewportSize.y + margin;
}

} // namespace MapEditor::Presentation
