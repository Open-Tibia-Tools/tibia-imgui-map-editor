#include "PreviewOverlay.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Rendering/Visibility/FloorIterator.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace MapEditor::Presentation {

namespace {

[[nodiscard]] bool hasVisibleLowerFloor(const Domain::ChunkedMap &map,
                                        const Domain::Position &worldPos,
                                        int viewFloor, int startZ) noexcept {
  const float tileOffset =
      Rendering::FloorIterator::getFloorOffset(viewFloor, worldPos.z);
  for (int lz = worldPos.z + 1; lz <= startZ; ++lz) {
    const float lowerOffset =
        Rendering::FloorIterator::getFloorOffset(viewFloor, lz);
    const int32_t shift = static_cast<int32_t>(
        std::lround((lowerOffset - tileOffset) / Config::Rendering::TILE_SIZE));
    const Domain::Tile *below = map.getTile(
        worldPos.x + shift, worldPos.y + shift, static_cast<int16_t>(lz));
    if (below && !below->isEmpty()) {
      return true;
    }
  }
  return false;
}

} // namespace

void PreviewOverlay::setShaderDirectory(
    std::filesystem::path shader_directory) {
  atlas_renderer_.setShaderDirectory(std::move(shader_directory));
}

void PreviewOverlay::rebuildSpecialOverlays(
    const std::vector<Services::Preview::PreviewTileData> &tiles) {
  frame_cache_.specialOverlayIndices.clear();
  frame_cache_.zoneSpans.clear();
  frame_cache_.zoneEdges.clear();
  frame_cache_.outlineEdges.clear();
  frame_cache_.pass2SpansBuilt = false;
  frame_cache_.pass2OutlineBuilt = false;
  frame_cache_.hasAnyZone = false;
  for (size_t i = 0; i < tiles.size(); ++i) {
    const auto &t = tiles[i];
    if (t.zone_color != 0) {
      frame_cache_.hasAnyZone = true;
    }
    if (t.has_spawn || t.indicator_type != Core::TileIndicatorType::None ||
        t.preview_flags != Domain::TileFlag::None || t.is_floor_below_punch) {
      frame_cache_.specialOverlayIndices.push_back(i);
    }
  }
  if (!frame_cache_.specialOverlayIndices.empty()) {
    std::sort(frame_cache_.specialOverlayIndices.begin(),
              frame_cache_.specialOverlayIndices.end(),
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

void PreviewOverlay::rebuildEraseMaskSpans(
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos, int viewFloor,
    const Domain::ChunkedMap *map) {
  frame_cache_.eraseSpans.clear();
  frame_cache_.eraseSpanScratch.clear();
  frame_cache_.eraseTileCount = 0;

  const Rendering::FloorRange floorRange =
      Rendering::FloorIterator::calculateRangeWithToggle(
          viewFloor, show_all_floors_, floor_visibility_mode_);
  for (const auto &tile : tiles) {
    if (!tile.is_erase_preview) {
      continue;
    }
    const auto &r = tile.relativePosition;
    const Domain::Position worldPos{
        anchorWorldPos.x + r.x, anchorWorldPos.y + r.y,
        static_cast<int16_t>(anchorWorldPos.z + r.z)};
    if (worldPos.z < Config::Map::MIN_FLOOR ||
        worldPos.z > Config::Map::MAX_FLOOR) {
      continue;
    }
    ++frame_cache_.eraseTileCount;
    if (show_all_floors_ && map && worldPos.z < floorRange.start_z &&
        hasVisibleLowerFloor(*map, worldPos, viewFloor, floorRange.start_z)) {
      continue;
    }
    frame_cache_.eraseSpanScratch.push_back({r.z, r.y, r.x, r.x});
  }
  if (frame_cache_.eraseSpanScratch.empty()) {
    return;
  }

  std::sort(frame_cache_.eraseSpanScratch.begin(),
            frame_cache_.eraseSpanScratch.end(),
            [](const PreviewEraseSpan &a, const PreviewEraseSpan &b) {
              if (a.z != b.z) return a.z < b.z;
              if (a.y != b.y) return a.y < b.y;
              return a.x0 < b.x0;
            });
  for (const auto &cell : frame_cache_.eraseSpanScratch) {
    if (!frame_cache_.eraseSpans.empty()) {
      auto &back = frame_cache_.eraseSpans.back();
      if (back.z == cell.z && back.y == cell.y) {
        if (cell.x0 == back.x1) {
          continue;
        }
        if (cell.x0 == back.x1 + 1) {
          back.x1 = cell.x1;
          continue;
        }
      }
    }
    frame_cache_.eraseSpans.push_back(cell);
  }
}

void PreviewOverlay::mergeCollinearEdges(
    std::vector<PreviewEdgeSegment> &edges) {
  std::sort(edges.begin(), edges.end(),
            [](const PreviewEdgeSegment &a, const PreviewEdgeSegment &b) {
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

void PreviewOverlay::ensurePass2ZoneGeometryBuilt(
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    bool drawOutlineBorder) {
  if (frame_cache_.pass2SpansBuilt &&
      (!drawOutlineBorder || frame_cache_.pass2OutlineBuilt)) {
    return;
  }
  rebuildPass2Caches(tiles, drawOutlineBorder);
}

void PreviewOverlay::rebuildPass2Caches(
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    bool drawOutlineBorder) {
  frame_cache_.zoneSpans.clear();
  frame_cache_.zoneEdges.clear();
  frame_cache_.outlineEdges.clear();
  frame_cache_.spanSortScratch.clear();
  frame_cache_.pass2SpansBuilt = true;
  frame_cache_.pass2OutlineBuilt = drawOutlineBorder;

  bool anyZone = false;
  for (const auto &t : tiles) {
    if (t.zone_color != 0) {
      anyZone = true;
      const auto &r = t.relativePosition;
      frame_cache_.spanSortScratch.push_back(
          {r.z, r.y, r.x, r.x, t.zone_color, t.is_invalid});
    }
  }
  if (!anyZone && !drawOutlineBorder) {
    return;
  }
  frame_cache_.tileLookup.rebuild(tiles);

  if (anyZone) {
    std::sort(frame_cache_.spanSortScratch.begin(),
              frame_cache_.spanSortScratch.end(),
              [](const PreviewZoneSpan &a, const PreviewZoneSpan &b) {
                if (a.z != b.z) return a.z < b.z;
                if (a.y != b.y) return a.y < b.y;
                if (a.x0 != b.x0) return a.x0 < b.x0;
                if (a.zone_color != b.zone_color) return a.zone_color < b.zone_color;
                return a.is_invalid < b.is_invalid;
              });
    for (const auto &cell : frame_cache_.spanSortScratch) {
      if (!frame_cache_.zoneSpans.empty()) {
        auto &back = frame_cache_.zoneSpans.back();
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
      frame_cache_.zoneSpans.push_back(cell);
    }

    for (const auto &t : tiles) {
      if (t.zone_color == 0) {
        continue;
      }
      const auto &r = t.relativePosition;
      auto sameZone = [this, &t](int32_t x, int32_t y, int32_t z) noexcept {
        const auto *slot = frame_cache_.tileLookup.find(x, y, z);
        return slot != nullptr && slot->zone_color == t.zone_color &&
               slot->is_invalid == t.is_invalid;
      };
      if (!sameZone(r.x, r.y - 1, r.z))
        frame_cache_.zoneEdges.push_back(
            {r.z, r.x, r.y, r.x + 1, r.y, t.zone_color, t.is_invalid});
      if (!sameZone(r.x + 1, r.y, r.z))
        frame_cache_.zoneEdges.push_back(
            {r.z, r.x + 1, r.y, r.x + 1, r.y + 1, t.zone_color, t.is_invalid});
      if (!sameZone(r.x, r.y + 1, r.z))
        frame_cache_.zoneEdges.push_back(
            {r.z, r.x, r.y + 1, r.x + 1, r.y + 1, t.zone_color, t.is_invalid});
      if (!sameZone(r.x - 1, r.y, r.z))
        frame_cache_.zoneEdges.push_back(
            {r.z, r.x, r.y, r.x, r.y + 1, t.zone_color, t.is_invalid});
    }
    mergeCollinearEdges(frame_cache_.zoneEdges);
  }

  if (drawOutlineBorder) {
    for (const auto &t : tiles) {
      const auto &r = t.relativePosition;
      if (frame_cache_.tileLookup.find(r.x, r.y - 1, r.z) == nullptr)
        frame_cache_.outlineEdges.push_back(
            {r.z, r.x, r.y, r.x + 1, r.y, 0u, t.is_invalid});
      if (frame_cache_.tileLookup.find(r.x + 1, r.y, r.z) == nullptr)
        frame_cache_.outlineEdges.push_back(
            {r.z, r.x + 1, r.y, r.x + 1, r.y + 1, 0u, t.is_invalid});
      if (frame_cache_.tileLookup.find(r.x, r.y + 1, r.z) == nullptr)
        frame_cache_.outlineEdges.push_back(
            {r.z, r.x, r.y + 1, r.x + 1, r.y + 1, 0u, t.is_invalid});
      if (frame_cache_.tileLookup.find(r.x - 1, r.y, r.z) == nullptr)
        frame_cache_.outlineEdges.push_back(
            {r.z, r.x, r.y, r.x, r.y + 1, 0u, t.is_invalid});
    }
    mergeCollinearEdges(frame_cache_.outlineEdges);
  }
}

void PreviewOverlay::resetFrameCaches() {
  frame_cache_.reset();
  atlas_renderer_.invalidateCache();
}

void PreviewOverlay::rebuildFrameCache(
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const PreviewFrameCacheKey &key) {
  rebuildSpecialOverlays(tiles);
  rebuildEraseMaskSpans(tiles, key.anchor, key.viewFloor, key.map);
  Services::Preview::collectPreviewSeOccluders(
      tiles, key.anchor, key.map, key.clientData,
      frame_cache_.occlusionScratch, technical_items_);

  auto &entries = frame_cache_.renderEntries;
  entries.clear();
  entries.reserve(tiles.size() + frame_cache_.occlusionScratch.occluders.size());
  for (size_t i = 0; i < tiles.size(); ++i) {
    const auto &tile = tiles[i];
    if (tile.items.empty() && !tile.creature_name.has_value()) {
      continue;
    }
    const Domain::Position worldPos{
        key.anchor.x + tile.relativePosition.x,
        key.anchor.y + tile.relativePosition.y,
        static_cast<int16_t>(key.anchor.z + tile.relativePosition.z)};
    if (worldPos.z < 0 || worldPos.z > 15) {
      continue;
    }
    entries.push_back(PreviewRenderEntry{false, i, worldPos});
  }
  const auto &occluders = frame_cache_.occlusionScratch.occluders;
  for (size_t i = 0; i < occluders.size(); ++i) {
    const auto &occ = occluders[i];
    if (occ.tile && occ.worldPos.z >= 0 && occ.worldPos.z <= 15) {
      entries.push_back(PreviewRenderEntry{true, i, occ.worldPos});
    }
  }
  std::sort(entries.begin(), entries.end(),
            [](const PreviewRenderEntry &a, const PreviewRenderEntry &b) {
              if (a.worldPos.z != b.worldPos.z) {
                return a.worldPos.z > b.worldPos.z;
              }
              const int32_t da = a.worldPos.x + a.worldPos.y;
              const int32_t db = b.worldPos.x + b.worldPos.y;
              if (da != db) return da < db;
              if (a.worldPos.x != b.worldPos.x) return a.worldPos.x < b.worldPos.x;
              return a.isOccluder < b.isOccluder;
            });

  frame_cache_.valid = (key.previewRevision != 0);
  frame_cache_.key = key;
}

void PreviewOverlay::render(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager,
    Rendering::OverlaySpriteCache *spriteCache,
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos, const glm::vec2 &cameraPos,
    const glm::vec2 &viewportPos, const glm::vec2 &viewportSize, float zoom,
    Services::Preview::PreviewStyle style, const Domain::ChunkedMap *map,
    const Rendering::AnimationTicks *animTicks, bool animateItems,
    bool animateCreatures, int currentFloor, uint64_t previewRevision) {
  if (!drawList || !clientData || !spriteCache || !(zoom > 0.0f) ||
      !std::isfinite(zoom)) {
    return;
  }
  if (tiles.empty()) {
    resetFrameCaches();
    return;
  }

  const int viewFloor =
      (currentFloor >= 0) ? currentFloor : static_cast<int>(anchorWorldPos.z);
  const ImU32 tintColor = getPreviewStyleColor(style);
  const float tileSizePx = Config::Rendering::TILE_SIZE * zoom;
  const bool drawOutlineBorder =
      (style == Services::Preview::PreviewStyle::Outline);

  const PreviewFrameCacheKey frameKey{
      .previewRevision = previewRevision,
      .tilesPtr = tiles.data(),
      .tilesSize = tiles.size(),
      .anchor = anchorWorldPos,
      .map = map,
      .mapRevision = map ? map->getRevision() : 0u,
      .clientData = clientData,
      .techItems = technical_items_,
      .viewFloor = viewFloor,
      .showAllFloors = show_all_floors_,
      .floorVisibilityMode = floor_visibility_mode_,
  };
  const bool cacheHit =
      previewRevision != 0 && frame_cache_.valid &&
      frame_cache_.key == frameKey;
  if (!cacheHit) {
    rebuildFrameCache(tiles, frameKey);
  }

  // Zoomed-out large tinted fills render merged spans instead of thousands of draw calls.
  const bool skipSpritesForLod =
      frame_cache_.hasAnyZone && tileSizePx < 12.0f &&
      (frame_cache_.renderEntries.size() > 512u ||
       frame_cache_.eraseTileCount > 512u);

  // Pass 0: Cached merged horizontal erase masks (skipping visible lower floors).
  if (!skipSpritesForLod) {
    tile_renderer_.renderEraseMaskPass(drawList, frame_cache_.eraseSpans,
                                       anchorWorldPos, viewFloor, cameraPos,
                                       viewportPos, viewportSize, zoom,
                                       tileSizePx);
  }

  // Pass 1: World-space sprites interleaved with untouched SE 2.5D occluders.
  if (!skipSpritesForLod && !frame_cache_.renderEntries.empty()) {
    const PreviewOverlayAtlasRenderer::RenderContext atlasCtx{
        .drawList = drawList,
        .clientData = clientData,
        .spriteManager = spriteManager,
        .spriteCache = spriteCache,
        .technicalItems = technical_items_,
        .tiles = tiles,
        .renderEntries = frame_cache_.renderEntries,
        .occlusionScratch = &frame_cache_.occlusionScratch,
        .anchorWorldPos = anchorWorldPos,
        .viewFloor = viewFloor,
        .cameraPos = cameraPos,
        .viewportPos = viewportPos,
        .viewportSize = viewportSize,
        .zoom = zoom,
        .style = style,
        .map = map,
        .animTicks = animTicks,
        .animateItems = animateItems,
        .animateCreatures = animateCreatures,
        .previewRevision = previewRevision,
        .entriesRebuilt = !cacheHit,
    };
    if (!atlas_renderer_.tryRender(atlasCtx)) {
      const PreviewOverlayTileRenderer::EntryRenderContext tileCtx{
          .drawList = drawList,
          .clientData = clientData,
          .spriteManager = spriteManager,
          .spriteCache = spriteCache,
          .technicalItems = technical_items_,
          .tiles = tiles,
          .renderEntries = frame_cache_.renderEntries,
          .occlusionScratch = &frame_cache_.occlusionScratch,
          .viewFloor = viewFloor,
          .cameraPos = cameraPos,
          .viewportPos = viewportPos,
          .viewportSize = viewportSize,
          .zoom = zoom,
          .tileSizePx = tileSizePx,
          .baseTint = tintColor,
          .map = map,
          .animTicks = animTicks,
          .animateItems = animateItems,
          .animateCreatures = animateCreatures,
      };
      tile_renderer_.renderEntries(tileCtx);
    }
  }

  ensurePass2ZoneGeometryBuilt(tiles, drawOutlineBorder);
  const PreviewOverlayTileRenderer::ZoneOverlayContext zoneCtx{
      .drawList = drawList,
      .tiles = tiles,
      .zoneSpans = frame_cache_.zoneSpans,
      .specialOverlayIndices = frame_cache_.specialOverlayIndices,
      .zoneEdges = frame_cache_.zoneEdges,
      .outlineEdges = frame_cache_.outlineEdges,
      .anchorWorldPos = anchorWorldPos,
      .viewFloor = viewFloor,
      .cameraPos = cameraPos,
      .viewportPos = viewportPos,
      .viewportSize = viewportSize,
      .zoom = zoom,
      .tileSizePx = tileSizePx,
      .tintColor = tintColor,
      .showSpecialTiles = show_special_tiles_,
      .skipSpritesForLod = skipSpritesForLod,
  };
  tile_renderer_.renderZoneAndOverlayPasses(zoneCtx);
}

} // namespace MapEditor::Presentation
