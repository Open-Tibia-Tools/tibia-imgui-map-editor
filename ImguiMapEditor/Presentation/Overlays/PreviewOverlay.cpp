#include "PreviewOverlay.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Visibility/FloorIterator.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace MapEditor::Rendering {

namespace {

[[nodiscard]] inline uint64_t packRelativeKey(int32_t x, int32_t y,
                                              int32_t z) noexcept {
  const uint64_t ux = static_cast<uint64_t>(static_cast<uint32_t>(x) & 0xFFFFFFu);
  const uint64_t uy = static_cast<uint64_t>(static_cast<uint32_t>(y) & 0xFFFFFFu);
  const uint64_t uz = static_cast<uint64_t>(static_cast<uint32_t>(z) & 0xFFFFu);
  return (uz << 48) | (uy << 24) | ux;
}

[[nodiscard]] inline size_t hashPackedKey(uint64_t k) noexcept {
  k ^= k >> 33;
  k *= 0xff51afd7ed558ccdULL;
  k ^= k >> 33;
  k *= 0xc4ceb9fe1a85ec53ULL;
  k ^= k >> 33;
  return static_cast<size_t>(k);
}

} // namespace

void PreviewOverlay::rebuildTileLookup(
    const std::vector<Services::Preview::PreviewTileData> &tiles) {
  size_t desired = 64;
  const size_t minSlots = tiles.size() * 2 + 1;
  while (desired < minSlots) {
    desired <<= 1;
  }
  if (tile_lookup_.size() < desired) {
    tile_lookup_.assign(desired, TileLookupSlot{});
    lookup_gen_ = 1;
  } else {
    ++lookup_gen_;
    if (lookup_gen_ == 0) {
      for (auto &slot : tile_lookup_) {
        slot.gen = 0;
      }
      lookup_gen_ = 1;
    }
  }

  const size_t mask = tile_lookup_.size() - 1;
  for (const auto &t : tiles) {
    const uint64_t key = packRelativeKey(
        t.relativePosition.x, t.relativePosition.y, t.relativePosition.z);
    size_t idx = hashPackedKey(key) & mask;
    while (tile_lookup_[idx].gen == lookup_gen_ &&
           tile_lookup_[idx].key != key) {
      idx = (idx + 1) & mask;
    }
    auto &slot = tile_lookup_[idx];
    if (slot.gen != lookup_gen_) {
      slot.key = key;
      slot.gen = lookup_gen_;
      slot.zone_color = t.zone_color;
      slot.is_invalid = t.is_invalid;
    } else if (t.zone_color != 0) {
      slot.zone_color = t.zone_color;
      slot.is_invalid = t.is_invalid;
    }
  }
}

const PreviewOverlay::TileLookupSlot *
PreviewOverlay::findRelativeTile(int32_t x, int32_t y,
                                 int32_t z) const noexcept {
  if (tile_lookup_.empty()) {
    return nullptr;
  }
  const uint64_t key = packRelativeKey(x, y, z);
  const size_t mask = tile_lookup_.size() - 1;
  size_t idx = hashPackedKey(key) & mask;
  while (tile_lookup_[idx].gen == lookup_gen_) {
    if (tile_lookup_[idx].key == key) {
      return &tile_lookup_[idx];
    }
    idx = (idx + 1) & mask;
  }
  return nullptr;
}

void PreviewOverlay::render(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos, const glm::vec2 &cameraPos,
    const glm::vec2 &viewportPos, const glm::vec2 &viewportSize, float zoom,
    Services::Preview::PreviewStyle style, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems, bool animateCreatures,
    int currentFloor, uint64_t previewRevision) {
  if (!drawList || !clientData || !spriteCache || !(zoom > 0.0f) ||
      !std::isfinite(zoom)) {
    return;
  }
  if (tiles.empty()) {
    has_cached_frame_ = false;
    occlusion_scratch_.occluders.clear();
    return;
  }

  const int viewFloor =
      (currentFloor >= 0) ? currentFloor : static_cast<int>(anchorWorldPos.z);
  ImU32 tintColor = getStyleColor(style);
  float tileSizePx = Config::Rendering::TILE_SIZE * zoom;
  const bool drawOutlineBorder = style == Services::Preview::PreviewStyle::Outline;
  const float outlineThickness = std::max(1.0f, zoom * 1.5f);

  const auto hasRelativeTile = [this](int32_t x, int32_t y, int32_t z) noexcept {
    return findRelativeTile(x, y, z) != nullptr;
  };

  const uint32_t mapRev = map ? map->getRevision() : 0u;
  const bool cacheHit =
      previewRevision != 0 && has_cached_frame_ &&
      cached_preview_revision_ == previewRevision &&
      cached_tiles_ptr_ == tiles.data() && cached_tiles_size_ == tiles.size() &&
      cached_anchor_ == anchorWorldPos && cached_map_ == map &&
      cached_map_revision_ == mapRev && cached_client_data_ == clientData &&
      cached_tech_items_ == technical_items_;
  if (!cacheHit) {
    rebuildTileLookup(tiles);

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

    Services::Preview::collectPreviewSeOccluders(
        tiles, anchorWorldPos, map, clientData, occlusion_scratch_,
        technical_items_);

    render_entries_.clear();
    render_entries_.reserve(tiles.size() + occlusion_scratch_.occluders.size());
    for (size_t i = 0; i < tiles.size(); ++i) {
      const auto &tile = tiles[i];
      if (tile.items.empty() && !tile.creature_name.has_value()) {
        continue;
      }
      const Domain::Position worldPos{
          anchorWorldPos.x + tile.relativePosition.x,
          anchorWorldPos.y + tile.relativePosition.y,
          static_cast<int16_t>(anchorWorldPos.z + tile.relativePosition.z)};
      if (worldPos.z < 0 || worldPos.z > 15) {
        continue;
      }
      render_entries_.push_back(RenderEntry{false, i, worldPos});
    }
    for (size_t i = 0; i < occlusion_scratch_.occluders.size(); ++i) {
      const auto &occ = occlusion_scratch_.occluders[i];
      if (occ.tile && occ.worldPos.z >= 0 && occ.worldPos.z <= 15) {
        render_entries_.push_back(RenderEntry{true, i, occ.worldPos});
      }
    }
    std::sort(render_entries_.begin(), render_entries_.end(),
              [](const RenderEntry &a, const RenderEntry &b) {
                if (a.worldPos.z != b.worldPos.z) {
                  return a.worldPos.z > b.worldPos.z;
                }
                const int32_t da = a.worldPos.x + a.worldPos.y;
                const int32_t db = b.worldPos.x + b.worldPos.y;
                if (da != db) {
                  return da < db;
                }
                if (a.worldPos.x != b.worldPos.x) {
                  return a.worldPos.x < b.worldPos.x;
                }
                return a.isOccluder < b.isOccluder;
              });

    has_cached_frame_ = (previewRevision != 0);
    cached_preview_revision_ = previewRevision;
    cached_tiles_ptr_ = tiles.data();
    cached_tiles_size_ = tiles.size();
    cached_anchor_ = anchorWorldPos;
    cached_map_ = map;
    cached_map_revision_ = mapRev;
    cached_client_data_ = clientData;
    cached_tech_items_ = technical_items_;
  }

  // Pass 1: World-space sprites interleaved with untouched SE 2.5D occluders.
  for (const auto &entry : render_entries_) {
    const glm::vec2 screenPos = tileToScreen(entry.worldPos, viewFloor,
                                             cameraPos, viewportPos,
                                             viewportSize, zoom);
    if (!isInViewport(screenPos, viewportPos, viewportSize, tileSizePx * 3.0f)) {
      continue;
    }
    if (entry.isOccluder) {
      const auto &occ = occlusion_scratch_.occluders[entry.index];
      renderOccluderTile(drawList, clientData, spriteCache, *occ.tile,
                         occ.worldPos, viewFloor, cameraPos, viewportPos,
                         viewportSize, zoom, map, animTicks, animateItems);
    } else {
      const auto &tile = tiles[entry.index];
      const ImU32 tileTint =
          tile.is_invalid ? IM_COL32(255, 64, 64, 160) : tintColor;
      renderTileSprites(drawList, clientData, spriteManager, spriteCache, tile,
                        entry.worldPos, viewFloor, cameraPos, viewportPos,
                        viewportSize, zoom, tileTint, map, animTicks,
                        animateItems, animateCreatures);
    }
  }

  // Pass 2: UI indicators, washes, zone borders, and footprint outline on top.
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
    renderTileOverlays(drawList, tile, worldPos, viewFloor, cameraPos,
                       viewportPos, viewportSize, zoom);

    const auto &rel = tile.relativePosition;
    const ImVec2 topLeft(screenPos.x, screenPos.y);
    const ImVec2 topRight(screenPos.x + tileSizePx, screenPos.y);
    const ImVec2 bottomLeft(screenPos.x, screenPos.y + tileSizePx);
    const ImVec2 bottomRight(screenPos.x + tileSizePx,
                             screenPos.y + tileSizePx);
    if (tile.zone_color != 0) {
      auto sameZone = [this, &tile](int32_t x, int32_t y, int32_t z) noexcept {
        const auto *slot = findRelativeTile(x, y, z);
        return slot != nullptr && slot->zone_color == tile.zone_color &&
               slot->is_invalid == tile.is_invalid;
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
    int currentFloor, uint64_t previewRevision) {
  render(drawList, clientData, spriteManager, spriteCache, tiles,
         anchorWorldPos, cameraPos, viewportPos, viewportSize, zoom, style, map,
         animTicks, animateItems, animateCreatures, currentFloor,
         previewRevision);
}

glm::vec2 PreviewOverlay::tileToScreen(const Domain::Position &pos,
                                       int currentFloor,
                                       const glm::vec2 &cameraPos,
                                       const glm::vec2 &viewportPos,
                                       const glm::vec2 &viewportSize,
                                       float zoom) const {
  const float baseOffset =
      FloorIterator::getFloorOffset(currentFloor, currentFloor);
  const float floorOffset =
      (baseOffset +
       static_cast<float>(currentFloor - pos.z) * Config::Rendering::TILE_SIZE) *
      zoom;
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
