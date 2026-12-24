#include "PreviewOverlay.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Utils/PatternCalculator.h"
#include <algorithm>
#include <cmath>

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

int PreviewOverlay::classifyItemLayer(const Domain::ItemType *type) noexcept {
  if (!type) {
    return 2;
  }
  if (type->isGround()) {
    return 0;
  }
  if (type->isOnBottom()) {
    return 1;
  }
  if (type->isOnTop()) {
    return 3;
  }
  return 2;
}

PreviewOverlay::ItemPatternLayout PreviewOverlay::resolveItemPatternLayout(
    const Services::Preview::PreviewItemData &item,
    const Domain::ItemType &itemType, const Domain::Position &worldPos,
    const Domain::ChunkedMap *map, Services::ClientDataService *clientData,
    const AnimationTicks *animTicks, bool animateItems, bool previewHookSouth,
    bool previewHookEast, uint8_t previewWallFallback, bool replaceMapHooks) {
  ItemPatternLayout layout;
  layout.width = std::max(1, static_cast<int>(itemType.width));
  layout.height = std::max(1, static_cast<int>(itemType.height));
  layout.layers = std::max(1, static_cast<int>(itemType.layers));
  const int patX = std::max(1, static_cast<int>(itemType.pattern_x));
  const int patY = std::max(1, static_cast<int>(itemType.pattern_y));
  const int patZ = std::max(1, static_cast<int>(itemType.pattern_z));
  const int frames = std::max(1, static_cast<int>(itemType.frames));

  Utils::MapPatternContext pctx;
  pctx.tile_x = worldPos.x;
  pctx.tile_y = worldPos.y;
  pctx.tile_z = worldPos.z;
  pctx.has_subtype = true;
  if (item.explicit_subtype.has_value()) {
    pctx.subtype = *item.explicit_subtype;
  } else if (itemType.isFluidContainer()) {
    pctx.subtype = Domain::LIQUID_NONE;
  } else {
    pctx.subtype = static_cast<uint16_t>(item.subtype);
  }

  if (itemType.isHangable()) {
    ResolvedTileHooks hooks;
    hooks.hook_south = itemType.hookSouth() || previewHookSouth;
    hooks.hook_east = itemType.hookEast() || previewHookEast;
    hooks.wall_hook_fallback = previewWallFallback;
    if (!replaceMapHooks && map) {
      if (const auto *mapTile = map->getTile(worldPos)) {
        auto acc = [&](const Domain::Item *ti) {
          if (!ti) {
            return;
          }
          const auto *t =
              ti->getType()
                  ? ti->getType()
                  : clientData->getItemTypeByServerId(ti->getServerId());
          hooks.accumulate(t, ti->getServerId(), clientData);
        };
        if (mapTile->hasGround()) {
          acc(mapTile->getGround());
        }
        for (const auto &ti : mapTile->getItems()) {
          acc(ti.get());
        }
      }
    }
    pctx.hook_south = hooks.hook_south;
    pctx.hook_east = hooks.hook_east;
    pctx.fallback_wall_pattern = hooks.wall_hook_fallback;
  }

  const auto pat = Utils::calculateMapPattern(itemType, pctx);
  const int frame =
      (animateItems && animTicks && frames > 1)
          ? ItemAnimation::getPhase(itemType, animTicks->global_ms, worldPos.x,
                                    worldPos.y, worldPos.z)
          : 0;
  layout.patternOffset = static_cast<size_t>(
      ((((frame % frames) * patZ + pat.z) * patY + pat.y) * patX + pat.x) *
      layout.layers);
  return layout;
}

void PreviewOverlay::rebuildSpecialOverlays(
    const std::vector<Services::Preview::PreviewTileData> &tiles) {
  cached_special_overlay_indices_.clear();
  cached_zone_spans_.clear();
  cached_zone_edges_.clear();
  cached_outline_edges_.clear();
  pass2_spans_built_ = false;
  pass2_outline_built_ = false;
  has_any_zone_ = false;
  for (size_t i = 0; i < tiles.size(); ++i) {
    const auto &t = tiles[i];
    if (t.zone_color != 0) {
      has_any_zone_ = true;
    }
    if (t.has_spawn || t.indicator_type != Core::TileIndicatorType::None ||
        t.preview_flags != Domain::TileFlag::None || t.is_floor_below_punch) {
      cached_special_overlay_indices_.push_back(i);
    }
  }
  if (!cached_special_overlay_indices_.empty()) {
    std::sort(cached_special_overlay_indices_.begin(),
              cached_special_overlay_indices_.end(),
              [&tiles](size_t a, size_t b) {
                const auto &pa = tiles[a].relativePosition;
                const auto &pb = tiles[b].relativePosition;
                if (pa.z != pb.z) {
                  return pa.z > pb.z;
                }
                const int32_t da = pa.x + pa.y;
                const int32_t db = pb.x + pb.y;
                return (da != db) ? (da < db) : (pa.x < pb.x);
              });
  }
}

void PreviewOverlay::mergeCollinearEdges(
    std::vector<CachedEdgeSegment> &edges) {
  std::sort(edges.begin(), edges.end(),
            [](const CachedEdgeSegment &a, const CachedEdgeSegment &b) {
              const bool ah = (a.y0 == a.y1);
              const bool bh = (b.y0 == b.y1);
              if (ah != bh) return ah > bh;
              if (a.z != b.z) return a.z < b.z;
              if (a.zone_color != b.zone_color) return a.zone_color < b.zone_color;
              if (a.is_invalid != b.is_invalid) return a.is_invalid < b.is_invalid;
              return ah ? ((a.y0 != b.y0) ? (a.y0 < b.y0) : (a.x0 < b.x0))
                        : ((a.x0 != b.x0) ? (a.x0 < b.x0) : (a.y0 < b.y0));
            });
  size_t w = 0;
  for (const auto &cur : edges) {
    if (w > 0) {
      auto &prev = edges[w - 1];
      const bool ph = (prev.y0 == prev.y1);
      const bool ch = (cur.y0 == cur.y1);
      if (ph == ch && prev.z == cur.z && prev.zone_color == cur.zone_color &&
          prev.is_invalid == cur.is_invalid) {
        if (ph && prev.y0 == cur.y0 && prev.x1 == cur.x0) {
          prev.x1 = cur.x1;
          continue;
        }
        if (!ph && prev.x0 == cur.x0 && prev.y1 == cur.y0) {
          prev.y1 = cur.y1;
          continue;
        }
      }
    }
    edges[w++] = cur;
  }
  edges.resize(w);
}

void PreviewOverlay::drawEdgeSegments(
    ImDrawList *drawList, const std::vector<CachedEdgeSegment> &edges,
    const Domain::Position &anchorWorldPos, int viewFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, bool useZoneColor,
    ImU32 fallbackColor, float thickness) const {
  const float vpMaxX = viewportPos.x + viewportSize.x;
  const float vpMaxY = viewportPos.y + viewportSize.y;
  for (const auto &e : edges) {
    const int16_t wz = static_cast<int16_t>(anchorWorldPos.z + e.z);
    if (wz < 0 || wz > 15) {
      continue;
    }
    const glm::vec2 p0 = tileToScreen(
        {anchorWorldPos.x + e.x0, anchorWorldPos.y + e.y0, wz}, viewFloor,
        cameraPos, viewportPos, viewportSize, zoom);
    const glm::vec2 p1 = tileToScreen(
        {anchorWorldPos.x + e.x1, anchorWorldPos.y + e.y1, wz}, viewFloor,
        cameraPos, viewportPos, viewportSize, zoom);
    if (std::max(p0.x, p1.x) < viewportPos.x ||
        std::min(p0.x, p1.x) > vpMaxX ||
        std::max(p0.y, p1.y) < viewportPos.y ||
        std::min(p0.y, p1.y) > vpMaxY) {
      continue;
    }
    ImU32 lineCol = fallbackColor;
    if (useZoneColor) {
      lineCol = e.is_invalid
                    ? IM_COL32(255, 64, 64, 220)
                    : IM_COL32((e.zone_color >> 16) & 0xFFu,
                               (e.zone_color >> 8) & 0xFFu,
                               e.zone_color & 0xFFu, 220);
    } else if (e.is_invalid) {
      lineCol = IM_COL32(255, 64, 64, 160);
    }
    drawList->AddLine(ImVec2(p0.x, p0.y), ImVec2(p1.x, p1.y), lineCol,
                      thickness);
  }
}

void PreviewOverlay::ensurePass2ZoneGeometryBuilt(
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    bool drawOutlineBorder) {
  if (pass2_spans_built_ && (!drawOutlineBorder || pass2_outline_built_)) return;
  rebuildPass2Caches(tiles, drawOutlineBorder);
}

void PreviewOverlay::rebuildPass2Caches(
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    bool drawOutlineBorder) {
  cached_zone_spans_.clear();
  cached_zone_edges_.clear();
  cached_outline_edges_.clear();
  span_sort_scratch_.clear();
  pass2_spans_built_ = true;
  pass2_outline_built_ = drawOutlineBorder;

  bool anyZone = false;
  for (const auto &t : tiles) {
    if (t.zone_color != 0) {
      anyZone = true;
      const auto &r = t.relativePosition;
      span_sort_scratch_.push_back({r.z, r.y, r.x, r.x, t.zone_color, t.is_invalid});
    }
  }
  if (!anyZone && !drawOutlineBorder) {
    return;
  }
  rebuildTileLookup(tiles);

  if (anyZone) {
    std::sort(span_sort_scratch_.begin(), span_sort_scratch_.end(),
              [](const CachedZoneSpan &a, const CachedZoneSpan &b) {
                if (a.z != b.z) return a.z < b.z;
                if (a.y != b.y) return a.y < b.y;
                if (a.x0 != b.x0) return a.x0 < b.x0;
                if (a.zone_color != b.zone_color) return a.zone_color < b.zone_color;
                return a.is_invalid < b.is_invalid;
              });
    for (const auto &cell : span_sort_scratch_) {
      if (!cached_zone_spans_.empty()) {
        auto &back = cached_zone_spans_.back();
        if (back.z == cell.z && back.y == cell.y &&
            back.zone_color == cell.zone_color &&
            back.is_invalid == cell.is_invalid) {
          if (cell.x0 == back.x1) {
            continue;
          }
          if (cell.x0 == back.x1 + 1) {
            back.x1 = cell.x1;
            continue;
          }
        }
      }
      cached_zone_spans_.push_back(cell);
    }

    for (const auto &t : tiles) {
      if (t.zone_color == 0) {
        continue;
      }
      const auto &r = t.relativePosition;
      auto sameZone = [this, &t](int32_t x, int32_t y, int32_t z) noexcept {
        const auto *slot = findRelativeTile(x, y, z);
        return slot != nullptr && slot->zone_color == t.zone_color &&
               slot->is_invalid == t.is_invalid;
      };
      if (!sameZone(r.x, r.y - 1, r.z))
        cached_zone_edges_.push_back({r.z, r.x, r.y, r.x + 1, r.y, t.zone_color, t.is_invalid});
      if (!sameZone(r.x + 1, r.y, r.z))
        cached_zone_edges_.push_back({r.z, r.x + 1, r.y, r.x + 1, r.y + 1, t.zone_color, t.is_invalid});
      if (!sameZone(r.x, r.y + 1, r.z))
        cached_zone_edges_.push_back({r.z, r.x, r.y + 1, r.x + 1, r.y + 1, t.zone_color, t.is_invalid});
      if (!sameZone(r.x - 1, r.y, r.z))
        cached_zone_edges_.push_back({r.z, r.x, r.y, r.x, r.y + 1, t.zone_color, t.is_invalid});
    }
    mergeCollinearEdges(cached_zone_edges_);
  }

  if (drawOutlineBorder) {
    for (const auto &t : tiles) {
      const auto &r = t.relativePosition;
      if (findRelativeTile(r.x, r.y - 1, r.z) == nullptr)
        cached_outline_edges_.push_back({r.z, r.x, r.y, r.x + 1, r.y, 0u, t.is_invalid});
      if (findRelativeTile(r.x + 1, r.y, r.z) == nullptr)
        cached_outline_edges_.push_back({r.z, r.x + 1, r.y, r.x + 1, r.y + 1, 0u, t.is_invalid});
      if (findRelativeTile(r.x, r.y + 1, r.z) == nullptr)
        cached_outline_edges_.push_back({r.z, r.x, r.y + 1, r.x + 1, r.y + 1, 0u, t.is_invalid});
      if (findRelativeTile(r.x - 1, r.y, r.z) == nullptr)
        cached_outline_edges_.push_back({r.z, r.x, r.y, r.x, r.y + 1, 0u, t.is_invalid});
    }
    mergeCollinearEdges(cached_outline_edges_);
  }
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
    atlas_cache_valid_ = false;
    pass2_spans_built_ = false;
    pass2_outline_built_ = false;
    has_any_zone_ = false;
    occlusion_scratch_.occluders.clear();
    cached_zone_spans_.clear();
    cached_zone_edges_.clear();
    cached_outline_edges_.clear();
    cached_special_overlay_indices_.clear();
    return;
  }

  const int viewFloor =
      (currentFloor >= 0) ? currentFloor : static_cast<int>(anchorWorldPos.z);
  const ImU32 tintColor = getStyleColor(style);
  const float tileSizePx = Config::Rendering::TILE_SIZE * zoom;
  const bool drawOutlineBorder = style == Services::Preview::PreviewStyle::Outline;
  const float outlineThickness = std::max(1.0f, zoom * 1.5f);

  const uint32_t mapRev = map ? map->getRevision() : 0u;
  const bool cacheHit =
      previewRevision != 0 && has_cached_frame_ &&
      cached_preview_revision_ == previewRevision &&
      cached_tiles_ptr_ == tiles.data() && cached_tiles_size_ == tiles.size() &&
      cached_anchor_ == anchorWorldPos && cached_map_ == map &&
      cached_map_revision_ == mapRev && cached_client_data_ == clientData &&
      cached_tech_items_ == technical_items_;
  if (!cacheHit) {
    rebuildSpecialOverlays(tiles);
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
                if (a.worldPos.z != b.worldPos.z) return a.worldPos.z > b.worldPos.z;
                const int32_t da = a.worldPos.x + a.worldPos.y;
                const int32_t db = b.worldPos.x + b.worldPos.y;
                if (da != db) return da < db;
                if (a.worldPos.x != b.worldPos.x) return a.worldPos.x < b.worldPos.x;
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
  // Zoomed-out large tinted fills render merged spans instead of thousands of draw calls.
  const bool skipSpritesForLod =
      has_any_zone_ && tileSizePx < 12.0f && render_entries_.size() > 512u;
  if (!skipSpritesForLod && !render_entries_.empty()) {
    if (!tryRenderSpritesAtlasBatch(drawList, clientData, spriteManager, spriteCache, tiles,
            anchorWorldPos, viewFloor, cameraPos, viewportPos, viewportSize,
            zoom, style, map, animTicks, animateItems, animateCreatures, previewRevision, !cacheHit)) {
      for (const auto &entry : render_entries_) {
        const glm::vec2 screenPos = tileToScreen(entry.worldPos, viewFloor, cameraPos, viewportPos, viewportSize, zoom);
        if (!isInViewport(screenPos, viewportPos, viewportSize, tileSizePx * 3.0f)) continue;
        if (entry.isOccluder) {
          const auto &occ = occlusion_scratch_.occluders[entry.index];
          renderOccluderTile(drawList, clientData, spriteCache, *occ.tile, occ.worldPos, viewFloor, cameraPos, viewportPos, viewportSize, zoom, map, animTicks, animateItems);
        } else {
          const auto &tile = tiles[entry.index];
          const ImU32 tileTint = tile.is_invalid ? IM_COL32(255, 64, 64, 160) : tintColor;
          renderTileSprites(drawList, clientData, spriteManager, spriteCache, tile, entry.worldPos, viewFloor, cameraPos, viewportPos, viewportSize, zoom, tileTint, map, animTicks, animateItems, animateCreatures);
        }
      }
    }
  }

  const float vpMaxX = viewportPos.x + viewportSize.x;
  const float vpMaxY = viewportPos.y + viewportSize.y;
  ensurePass2ZoneGeometryBuilt(tiles, drawOutlineBorder);

  // Pass 2a: Precomputed merged horizontal zone wash spans.
  for (const auto &span : cached_zone_spans_) {
    const int16_t wz = static_cast<int16_t>(anchorWorldPos.z + span.z);
    if (wz < 0 || wz > 15) continue;
    const glm::vec2 p0 = tileToScreen(
        {anchorWorldPos.x + span.x0, anchorWorldPos.y + span.y, wz}, viewFloor,
        cameraPos, viewportPos, viewportSize, zoom);
    const float spanW = static_cast<float>(span.x1 - span.x0 + 1) * tileSizePx;
    const float vx0 = std::max(p0.x, viewportPos.x);
    const float vy0 = std::max(p0.y, viewportPos.y);
    const float vx1 = std::min(p0.x + spanW, vpMaxX);
    const float vy1 = std::min(p0.y + tileSizePx, vpMaxY);
    if (vx1 <= vx0 || vy1 <= vy0) continue;
    ImU32 fillCol = IM_COL32(255, 48, 48, 110);
    if (!span.is_invalid) {
      const uint32_t rawA = (span.zone_color >> 24) & 0xFFu;
      const uint32_t a = skipSpritesForLod ? std::max<uint32_t>(rawA, 0x4Cu) : rawA;
      fillCol = IM_COL32((span.zone_color >> 16) & 0xFFu,
                         (span.zone_color >> 8) & 0xFFu,
                         span.zone_color & 0xFFu, a);
    }
    drawList->AddRectFilled(ImVec2(vx0, vy0), ImVec2(vx1, vy1), fillCol);
  }

  // Pass 2b: Special tile overlays only (spawns, indicators, flags, punch holes).
  for (const size_t tileIdx : cached_special_overlay_indices_) {
    const auto &tile = tiles[tileIdx];
    const Domain::Position worldPos{
        anchorWorldPos.x + tile.relativePosition.x,
        anchorWorldPos.y + tile.relativePosition.y,
        static_cast<int16_t>(anchorWorldPos.z + tile.relativePosition.z)};
    if (worldPos.z < 0 || worldPos.z > 15) continue;
    const glm::vec2 screenPos = tileToScreen(worldPos, viewFloor, cameraPos,
                                             viewportPos, viewportSize, zoom);
    const float cullMargin =
        tile.has_spawn
            ? tileSizePx * static_cast<float>(std::max(tile.spawn_radius, 0) + 1)
            : tileSizePx * 3.0f;
    if (!isInViewport(screenPos, viewportPos, viewportSize, cullMargin)) continue;
    renderTileOverlays(drawList, tile, worldPos, viewFloor, cameraPos,
                       viewportPos, viewportSize, zoom);
  }

  // Pass 2c: Precomputed zone & footprint perimeter edge segments.
  drawEdgeSegments(drawList, cached_zone_edges_, anchorWorldPos, viewFloor,
                   cameraPos, viewportPos, viewportSize, zoom, true, 0u, 1.5f);
  drawEdgeSegments(drawList, cached_outline_edges_, anchorWorldPos, viewFloor,
                   cameraPos, viewportPos, viewportSize, zoom, false, tintColor,
                   outlineThickness);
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
