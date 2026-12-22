#include "PreviewOverlay.h"
#include "Core/Config.h"
#include "Rendering/Visibility/FloorIterator.h"
#include <algorithm>
#include <numeric>

namespace MapEditor::Rendering {

void PreviewOverlay::render(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos, const glm::vec2 &cameraPos,
    const glm::vec2 &viewportPos, const glm::vec2 &viewportSize, float zoom,
    Services::Preview::PreviewStyle style, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems, bool animateCreatures,
    int currentFloor) {
  if (!drawList || !clientData || !spriteCache || tiles.empty()) {
    return;
  }

  const int viewFloor =
      (currentFloor >= 0) ? currentFloor : static_cast<int>(anchorWorldPos.z);
  ImU32 tintColor = getStyleColor(style);
  float tileSizePx = Config::Rendering::TILE_SIZE * zoom;
  const bool drawOutlineBorder = style == Services::Preview::PreviewStyle::Outline;
  const float outlineThickness = std::max(1.0f, zoom * 1.5f);

  const auto hasRelativeTile = [&tiles](int x, int y, int z) {
    return std::any_of(
        tiles.begin(), tiles.end(),
        [x, y, z](const Services::Preview::PreviewTileData &candidate) {
          return candidate.relativePosition.x == x &&
                 candidate.relativePosition.y == y &&
                 candidate.relativePosition.z == z;
        });
  };

  sorted_indices_.resize(tiles.size());
  std::iota(sorted_indices_.begin(), sorted_indices_.end(), size_t{0});
  std::sort(sorted_indices_.begin(), sorted_indices_.end(),
            [&tiles](size_t a, size_t b) {
              const auto &pa = tiles[a].relativePosition;
              const auto &pb = tiles[b].relativePosition;
              if (pa.z != pb.z) {
                return pa.z > pb.z;
              }
              const int32_t da = pa.x + pa.y;
              const int32_t db = pb.x + pb.y;
              if (da != db) {
                return da < db;
              }
              return pa.x < pb.x;
            });

  for (const size_t tileIdx : sorted_indices_) {
    const auto &tile = tiles[tileIdx];
    Domain::Position worldPos;
    worldPos.x = anchorWorldPos.x + tile.relativePosition.x;
    worldPos.y = anchorWorldPos.y + tile.relativePosition.y;
    worldPos.z =
        static_cast<int16_t>(anchorWorldPos.z + tile.relativePosition.z);
    if (worldPos.z < 0 || worldPos.z > 15) {
      continue;
    }

    glm::vec2 screenPos = tileToScreen(worldPos, viewFloor, cameraPos,
                                       viewportPos, viewportSize, zoom);
    const float cullMargin =
        tile.has_spawn
            ? tileSizePx * static_cast<float>(std::max(tile.spawn_radius, 0) + 1)
            : tileSizePx * 3.0f;
    if (!isInViewport(screenPos, viewportPos, viewportSize, cullMargin)) {
      continue;
    }

    const ImU32 tileTint =
        tile.is_invalid ? IM_COL32(255, 64, 64, 160) : tintColor;
    renderTile(drawList, clientData, spriteManager, spriteCache, tile, worldPos,
               viewFloor, cameraPos, viewportPos, viewportSize, zoom, tileTint,
               map, animTicks, animateItems, animateCreatures);

    const auto &rel = tile.relativePosition;
    const ImVec2 topLeft(screenPos.x, screenPos.y);
    const ImVec2 topRight(screenPos.x + tileSizePx, screenPos.y);
    const ImVec2 bottomLeft(screenPos.x, screenPos.y + tileSizePx);
    const ImVec2 bottomRight(screenPos.x + tileSizePx,
                             screenPos.y + tileSizePx);
    if (tile.zone_color != 0) {
      auto sameZone = [&tiles, &tile](int x, int y, int z) {
        return std::any_of(tiles.begin(), tiles.end(), [&](const auto &c) {
          return c.relativePosition.x == x && c.relativePosition.y == y &&
                 c.relativePosition.z == z && c.zone_color == tile.zone_color &&
                 c.is_invalid == tile.is_invalid;
        });
      };
      const ImU32 zBorder =
          tile.is_invalid
              ? IM_COL32(255, 64, 64, 220)
              : IM_COL32((tile.zone_color >> 16) & 0xFF,
                         (tile.zone_color >> 8) & 0xFF,
                         tile.zone_color & 0xFF, 220);
      if (!sameZone(rel.x, rel.y - 1, rel.z)) drawList->AddLine(topLeft, topRight, zBorder, 1.5f);
      if (!sameZone(rel.x + 1, rel.y, rel.z)) drawList->AddLine(topRight, bottomRight, zBorder, 1.5f);
      if (!sameZone(rel.x, rel.y + 1, rel.z)) drawList->AddLine(bottomLeft, bottomRight, zBorder, 1.5f);
      if (!sameZone(rel.x - 1, rel.y, rel.z)) drawList->AddLine(topLeft, bottomLeft, zBorder, 1.5f);
    }
    if (!drawOutlineBorder) continue;
    if (!hasRelativeTile(rel.x, rel.y - 1, rel.z)) drawList->AddLine(topLeft, topRight, tileTint, outlineThickness);
    if (!hasRelativeTile(rel.x + 1, rel.y, rel.z)) drawList->AddLine(topRight, bottomRight, tileTint, outlineThickness);
    if (!hasRelativeTile(rel.x, rel.y + 1, rel.z)) drawList->AddLine(bottomLeft, bottomRight, tileTint, outlineThickness);
    if (!hasRelativeTile(rel.x - 1, rel.y, rel.z)) drawList->AddLine(topLeft, bottomLeft, tileTint, outlineThickness);
  }
}

void PreviewOverlay::renderCulled(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos,
    const Services::Preview::PreviewBounds & /*bounds*/,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom,
    Services::Preview::PreviewStyle style, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems, bool animateCreatures,
    int currentFloor) {
  render(drawList, clientData, spriteManager, spriteCache, tiles,
         anchorWorldPos, cameraPos, viewportPos, viewportSize, zoom, style, map,
         animTicks, animateItems, animateCreatures, currentFloor);
}

glm::vec2 PreviewOverlay::tileToScreen(const Domain::Position &pos,
                                       int currentFloor,
                                       const glm::vec2 &cameraPos,
                                       const glm::vec2 &viewportPos,
                                       const glm::vec2 &viewportSize,
                                       float zoom) const {
  const float floorOffset =
      FloorIterator::getFloorOffset(currentFloor, pos.z) * zoom;
  glm::vec2 localOffset(static_cast<float>(pos.x) - cameraPos.x,
                        static_cast<float>(pos.y) - cameraPos.y);
  localOffset *= Config::Rendering::TILE_SIZE * zoom;
  localOffset.x -= floorOffset;
  localOffset.y -= floorOffset;
  return viewportPos + viewportSize * 0.5f + localOffset;
}

ImU32 PreviewOverlay::getStyleColor(Services::Preview::PreviewStyle style) {
  switch (style) {
  case Services::Preview::PreviewStyle::Ghost:
    return IM_COL32(180, 200, 255, 153);
  case Services::Preview::PreviewStyle::Outline:
    return IM_COL32(240, 245, 255, 180);
  case Services::Preview::PreviewStyle::Tinted:
    return IM_COL32(160, 255, 160, 180);
  default:
    return IM_COL32(180, 200, 255, 153);
  }
}

bool PreviewOverlay::isInViewport(const glm::vec2 &screenPos,
                                  const glm::vec2 &viewportPos,
                                  const glm::vec2 &viewportSize,
                                  float margin) const {
  return screenPos.x >= viewportPos.x - margin &&
         screenPos.x <= viewportPos.x + viewportSize.x + margin &&
         screenPos.y >= viewportPos.y - margin &&
         screenPos.y <= viewportPos.y + viewportSize.y + margin;
}

} // namespace MapEditor::Rendering
