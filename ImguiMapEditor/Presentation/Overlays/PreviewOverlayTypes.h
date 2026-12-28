#pragma once

#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/Preview/PreviewTypes.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <vector>

namespace MapEditor::Presentation {

inline constexpr ImU32 kPreviewInvalidTileTint = IM_COL32(255, 64, 64, 160);
inline constexpr ImU32 kPreviewModernPrimaryTint = IM_COL32(255, 255, 255, 210);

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

struct PreviewResolvedSpritePart {
  Rendering::SpritePartRect part{}; // Anchor-relative world px (scale = 1.0f)
  Services::Preview::PreviewItemRole role =
      Services::Preview::PreviewItemRole::Primary;
  bool isOccluder = false;
  bool isInvalid = false;
  bool isErasePreview = false;
  bool isCreature = false;
  bool isPrimaryFootprint = true;
};

struct PreviewResolvedSolidRect {
  float left = 0.0f; // Anchor-relative world px
  float top = 0.0f;
  float width = Config::Rendering::TILE_SIZE;
  float height = Config::Rendering::TILE_SIZE;
  Services::Preview::PreviewItemRole role =
      Services::Preview::PreviewItemRole::Primary;
  bool isInvalid = false;
  bool isErasePreview = false;
  bool isPrimaryFootprint = true;
};

struct PreviewResolvedPartsSnapshot {
  std::vector<PreviewResolvedSpritePart> parts;
  std::vector<PreviewResolvedSolidRect> solidRects;
  bool hasAnimatedItems = false;
  bool hasAnimatedCreatures = false;
  bool hasAnimatedPrimary = false;
  bool hasAnyPrimaryTarget = false;
  bool hasAnyAlertTarget = false;
  size_t primaryTileCount = 0;

  void clear() noexcept {
    parts.clear();
    solidRects.clear();
    hasAnimatedItems = false;
    hasAnimatedCreatures = false;
    hasAnimatedPrimary = false;
    hasAnyPrimaryTarget = false;
    hasAnyAlertTarget = false;
    primaryTileCount = 0;
  }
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
  bool is_erase_footprint = false;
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

[[nodiscard]] inline constexpr bool isPreviewHighlightTargetRole(
    Services::Preview::PreviewItemRole role) noexcept {
  return role == Services::Preview::PreviewItemRole::Primary ||
         role == Services::Preview::PreviewItemRole::AutoBorderDelta;
}

[[nodiscard]] inline constexpr ImU32 resolvePreviewTileTintU32(
    const Services::Preview::PreviewTileData &tile, ImU32 baseTint) noexcept {
  if (tile.is_invalid) {
    return kPreviewInvalidTileTint;
  }
  return tile.is_erase_preview ? IM_COL32_WHITE : baseTint;
}

[[nodiscard]] inline constexpr ImU32 resolvePreviewItemTintU32(
    const Services::Preview::PreviewTileData &tile,
    Services::Preview::PreviewItemRole role, ImU32 baseTint,
    bool modernHighlight) noexcept {
  if (!modernHighlight) {
    return resolvePreviewTileTintU32(tile, baseTint);
  }
  if (tile.is_invalid || role == Services::Preview::PreviewItemRole::Doomed) {
    return kPreviewInvalidTileTint;
  }
  if (role == Services::Preview::PreviewItemRole::ContextExisting ||
      role == Services::Preview::PreviewItemRole::Surviving) {
    return IM_COL32_WHITE;
  }
  return kPreviewModernPrimaryTint;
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

/**
 * Lightweight stack-local ICoordinateTransformer adapter backed by the exact
 * previewTileToScreen() projection for preview silhouette and perimeter passes.
 */
class PreviewCameraAdapter final : public Domain::ICoordinateTransformer {
public:
  PreviewCameraAdapter(int view_floor, const glm::vec2 &camera_pos,
                       const glm::vec2 &viewport_pos,
                       const glm::vec2 &viewport_size, float zoom) noexcept
      : view_floor_(view_floor), camera_pos_(camera_pos),
        viewport_pos_(viewport_pos), viewport_size_(viewport_size),
        zoom_(zoom) {}

  Domain::Position screenToTile(const glm::vec2 &screen_pos) const override {
    const float floor_offset =
        Rendering::FloorIterator::getFloorOffset(view_floor_, view_floor_) *
        zoom_;
    const float tile_px = Config::Rendering::TILE_SIZE * zoom_;
    const glm::vec2 local =
        (screen_pos - (viewport_pos_ + viewport_size_ * 0.5f) +
         glm::vec2(floor_offset, floor_offset)) /
        tile_px;
    return Domain::Position{
        static_cast<int32_t>(std::floor(local.x + camera_pos_.x)),
        static_cast<int32_t>(std::floor(local.y + camera_pos_.y)),
        static_cast<int16_t>(view_floor_),
    };
  }

  glm::vec2 tileToScreen(const Domain::Position &tile_pos) const override {
    return previewTileToScreen(tile_pos, view_floor_, camera_pos_,
                               viewport_pos_, viewport_size_, zoom_);
  }

  glm::vec2 getCameraPosition() const override { return camera_pos_; }
  float getZoom() const override { return zoom_; }
  int getCurrentFloor() const override { return view_floor_; }
  glm::vec2 getViewportPos() const override { return viewport_pos_; }
  glm::vec2 getViewportSize() const override { return viewport_size_; }

private:
  int view_floor_ = Config::Map::GROUND_LAYER;
  glm::vec2 camera_pos_{0.0f};
  glm::vec2 viewport_pos_{0.0f};
  glm::vec2 viewport_size_{0.0f};
  float zoom_ = 1.0f;
};

} // namespace MapEditor::Presentation
