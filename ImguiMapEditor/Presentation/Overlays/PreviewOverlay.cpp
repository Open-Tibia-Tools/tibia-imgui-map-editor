#include "PreviewOverlay.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/GridSpanEdgeUtils.h"
#include "Presentation/Overlays/PreviewRenderTraversal.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/Preview/ActiveStrokeDiffTracker.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace MapEditor::Presentation {

namespace {

[[nodiscard]] constexpr bool isValidFloor(int wz) noexcept {
  return wz >= Config::Map::MIN_FLOOR && wz <= Config::Map::MAX_FLOOR;
}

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

[[nodiscard]] const Services::ViewSettings *resolveEffectiveViewSettings(
    const PreviewRenderRequest &req, bool showAllFloors,
    Core::FloorVisibilityMode visMode,
    Services::ViewSettings &fallbackVs) noexcept {
  if (req.viewSettings) return req.viewSettings;
  fallbackVs.show_all_floors = showAllFloors;
  fallbackVs.floor_visibility_mode = visMode;
  fallbackVs.animate_items = req.animateItems;
  fallbackVs.animate_creatures = req.animateCreatures;
  return &fallbackVs;
}

} // namespace

void PreviewOverlay::setShaderDirectory(
    std::filesystem::path shader_directory) {
  atlas_renderer_.setShaderDirectory(std::move(shader_directory));
}

bool PreviewOverlay::initializeGpu(Rendering::GpuDevice &device,
                                   Rendering::GpuPipelineCache &pipelines,
                                   Rendering::GpuStagingRing *staging_ring) {
  return atlas_renderer_.initialize(device, pipelines, staging_ring);
}

void PreviewOverlay::shutdownGpu() noexcept {
  atlas_renderer_.shutdown();
  silhouette_renderer_.clearCache();
  resetFrameCaches();
}

void PreviewOverlay::setSilhouettePipeline(
    Rendering::SilhouetteOverlayRenderer *pipeline,
    SilhouetteSubmissionQueue *queue) noexcept {
  silhouette_renderer_.setSilhouettePipeline(pipeline, queue);
}

void PreviewOverlay::clearCache() noexcept { resetFrameCaches(); }

void PreviewOverlay::rebuildSpecialOverlays(
    const std::vector<Services::Preview::PreviewTileData> &tiles) {
  frame_cache_.specialOverlayIndices.clear();
  frame_cache_.zoneSpans.clear();
  frame_cache_.zoneEdges.clear();
  frame_cache_.outlineEdges.clear();
  frame_cache_.pass2SpansBuilt = frame_cache_.pass2OutlineBuilt = false;
  frame_cache_.hasAnyZone = frame_cache_.hasAnyEraseFootprint =
      frame_cache_.hasAnyErasePreview = false;
  for (size_t i = 0; i < tiles.size(); ++i) {
    const auto &t = tiles[i];
    if (t.zone_color != 0) frame_cache_.hasAnyZone = true;
    if (t.is_erase_footprint) frame_cache_.hasAnyEraseFootprint = true;
    if (t.is_erase_preview) frame_cache_.hasAnyErasePreview = true;
    if (t.has_spawn || t.indicator_type != Core::TileIndicatorType::None ||
        t.preview_flags != Domain::TileFlag::None || t.is_floor_below_punch) {
      frame_cache_.specialOverlayIndices.push_back(i);
    }
  }
  std::sort(frame_cache_.specialOverlayIndices.begin(),
            frame_cache_.specialOverlayIndices.end(),
            [&tiles](size_t a, size_t b) {
              const auto &pa = tiles[a].relativePosition;
              const auto &pb = tiles[b].relativePosition;
              const int32_t da = pa.x + pa.y, db = pb.x + pb.y;
              return std::tie(pb.z, da, pa.x) < std::tie(pa.z, db, pb.x);
            });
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
    if (!tile.is_erase_preview) continue;
    const auto &r = tile.relativePosition;
    const int wz = static_cast<int>(anchorWorldPos.z) + static_cast<int>(r.z);
    if (!isValidFloor(wz)) continue;
    const Domain::Position worldPos{anchorWorldPos.x + r.x,
                                    anchorWorldPos.y + r.y,
                                    static_cast<int16_t>(wz)};
    ++frame_cache_.eraseTileCount;
    if (show_all_floors_ && map && worldPos.z < floorRange.start_z &&
        hasVisibleLowerFloor(*map, worldPos, viewFloor, floorRange.start_z)) {
      continue;
    }
    frame_cache_.eraseSpanScratch.push_back({r.z, r.y, r.x, r.x});
  }
  if (frame_cache_.eraseSpanScratch.empty()) return;

  std::sort(frame_cache_.eraseSpanScratch.begin(),
            frame_cache_.eraseSpanScratch.end(),
            [](const PreviewEraseSpan &a, const PreviewEraseSpan &b) {
              return std::tie(a.z, a.y, a.x0) < std::tie(b.z, b.y, b.x0);
            });
  coalesceHorizontalSpans(
      frame_cache_.eraseSpanScratch, frame_cache_.eraseSpans,
      [](const PreviewEraseSpan &a, const PreviewEraseSpan &b) noexcept {
        return a.z == b.z && a.y == b.y;
      });
}

void PreviewOverlay::rebuildPass2Caches(
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    bool drawOutlineBorder) {
  if (frame_cache_.pass2SpansBuilt &&
      (!drawOutlineBorder || frame_cache_.pass2OutlineBuilt)) {
    return;
  }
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
          {r.z, r.y, r.x, r.x, t.zone_color, t.is_invalid, t.is_erase_footprint});
    }
  }
  if (!anyZone && !drawOutlineBorder) return;
  frame_cache_.tileLookup.rebuild(tiles);

  auto emitCardinals = [&](const auto &t, uint32_t zoneCol, auto &&samePred,
                           std::vector<PreviewEdgeSegment> &out) {
    const auto &r = t.relativePosition;
    for (const auto &d : kCardinalEdgeDirs) {
      if (!samePred(r.x + d[0], r.y + d[1], r.z)) {
        out.push_back({r.z, r.x + d[2], r.y + d[3], r.x + d[4], r.y + d[5],
                       zoneCol, t.is_invalid});
      }
    }
  };

  if (anyZone) {
    std::sort(frame_cache_.spanSortScratch.begin(),
              frame_cache_.spanSortScratch.end(),
              [](const PreviewZoneSpan &a, const PreviewZoneSpan &b) {
                return std::tie(a.z, a.y, a.x0, a.zone_color, a.is_invalid,
                                a.is_erase_footprint) <
                       std::tie(b.z, b.y, b.x0, b.zone_color, b.is_invalid,
                                b.is_erase_footprint);
              });
    coalesceHorizontalSpans(
        frame_cache_.spanSortScratch, frame_cache_.zoneSpans,
        [](const PreviewZoneSpan &a, const PreviewZoneSpan &b) noexcept {
          return a.z == b.z && a.y == b.y && a.zone_color == b.zone_color &&
                 a.is_invalid == b.is_invalid &&
                 a.is_erase_footprint == b.is_erase_footprint;
        });

    for (const auto &t : tiles) {
      if (t.zone_color == 0) continue;
      emitCardinals(
          t, t.zone_color,
          [this, &t](int32_t x, int32_t y, int32_t z) noexcept {
            const auto *slot = frame_cache_.tileLookup.find(x, y, z);
            return slot != nullptr && slot->zone_color == t.zone_color &&
                   slot->is_invalid == t.is_invalid;
          },
          frame_cache_.zoneEdges);
    }
    mergeCollinearEdges(frame_cache_.zoneEdges);
  }

  if (drawOutlineBorder) {
    for (const auto &t : tiles) {
      emitCardinals(
          t, 0u,
          [this](int32_t x, int32_t y, int32_t z) noexcept {
            return frame_cache_.tileLookup.find(x, y, z) != nullptr;
          },
          frame_cache_.outlineEdges);
    }
    mergeCollinearEdges(frame_cache_.outlineEdges);
  }
}

void PreviewOverlay::resetFrameCaches() {
  frame_cache_.reset();
  frame_cache_wysiwyg_only_ = false;
  atlas_renderer_.invalidateCache();
  silhouette_renderer_.clearCache();
  modern_perimeter_cache_.clear();
  cpu_resolved_parts_.clear();
  cpu_parts_valid_ = false;
}

void PreviewOverlay::ensureCpuResolvedParts(const PreviewRenderRequest &req,
                                            int viewFloor, bool cacheHit) {
  const bool allowAnim =
      req.animTicks && !Rendering::LODPolicy::isLodActive(req.zoom) &&
      req.zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const int64_t itemBucket =
      (allowAnim && req.animateItems) ? (req.animTicks->global_ms / 100) : 0;
  const int64_t creatureBucket =
      (allowAnim && req.animateCreatures) ? (req.animTicks->creature_ms / 100)
                                          : 0;
  if (cacheHit && cpu_parts_valid_ &&
      (!cpu_resolved_parts_.hasAnimatedItems ||
       cpu_parts_item_anim_bucket_ == itemBucket) &&
      (!cpu_resolved_parts_.hasAnimatedCreatures ||
       cpu_parts_creature_anim_bucket_ == creatureBucket)) {
    return;
  }

  const auto dims = makePreviewDimsResolver(req.spriteManager, req.clientData);
  collectPreviewResolvedParts(
      *req.tiles, frame_cache_.renderEntries, &frame_cache_.occlusionScratch,
      req.anchorWorldPos, viewFloor, req.zoom, req.map, req.clientData,
      technical_items_, req.animTicks, req.animateItems, req.animateCreatures,
      dims, cpu_type_scratch_, cpu_part_scratch_, cpu_resolved_parts_);
  cpu_parts_item_anim_bucket_ = itemBucket;
  cpu_parts_creature_anim_bucket_ = creatureBucket;
  cpu_parts_valid_ = true;
  ++cpu_parts_revision_;
}

void PreviewOverlay::rebuildFrameCache(
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const PreviewFrameCacheKey &key, bool wysiwygOnly) {
  modern_perimeter_cache_.clear();
  cpu_parts_valid_ = false;
  rebuildSpecialOverlays(tiles);
  frame_cache_wysiwyg_only_ = wysiwygOnly;
  if (wysiwygOnly) {
    frame_cache_.renderEntries.clear();
    frame_cache_.eraseSpans.clear();
    frame_cache_.eraseTileCount = 0;
    frame_cache_.occlusionScratch.occluders.clear();
    frame_cache_.valid = (key.previewRevision != 0);
    frame_cache_.key = key;
    return;
  }

  const int viewFloor =
      key.viewFloor.value_or(static_cast<int>(key.anchor.z));
  rebuildEraseMaskSpans(tiles, key.anchor, viewFloor, key.map);
  Services::Preview::collectPreviewSeOccluders(
      tiles, key.anchor, key.map, key.clientData,
      frame_cache_.occlusionScratch, technical_items_);

  auto &entries = frame_cache_.renderEntries;
  entries.clear();
  entries.reserve(tiles.size() + frame_cache_.occlusionScratch.occluders.size());
  for (size_t i = 0; i < tiles.size(); ++i) {
    const auto &tile = tiles[i];
    if (tile.items.empty() && !tile.creature_name.has_value()) continue;
    const int wz =
        static_cast<int>(key.anchor.z) + static_cast<int>(tile.relativePosition.z);
    if (!isValidFloor(wz)) continue;
    entries.push_back(PreviewRenderEntry{
        false, i,
        Domain::Position{key.anchor.x + tile.relativePosition.x,
                         key.anchor.y + tile.relativePosition.y,
                         static_cast<int16_t>(wz)}});
  }
  const auto &occluders = frame_cache_.occlusionScratch.occluders;
  for (size_t i = 0; i < occluders.size(); ++i) {
    if (occluders[i].tile && isValidFloor(occluders[i].worldPos.z)) {
      entries.push_back(PreviewRenderEntry{true, i, occluders[i].worldPos});
    }
  }
  std::sort(entries.begin(), entries.end(),
            [](const PreviewRenderEntry &a, const PreviewRenderEntry &b) {
              const int32_t da = a.worldPos.x + a.worldPos.y;
              const int32_t db = b.worldPos.x + b.worldPos.y;
              return std::tie(b.worldPos.z, da, a.worldPos.x, a.isOccluder) <
                     std::tie(a.worldPos.z, db, b.worldPos.x, b.isOccluder);
            });

  frame_cache_.valid = (key.previewRevision != 0);
  frame_cache_.key = key;
}

PreviewOverlay::SpritePassOutput
PreviewOverlay::renderSpritePass(const PreviewRenderRequest &req, int viewFloor,
                                 float tileSizePx, ImU32 tintColor,
                                 bool isModern, bool cacheHit) {
  SpritePassOutput out{};
  const auto &tiles = *req.tiles;
  const PreviewOverlayAtlasRenderer::RenderContext atlasCtx{
      .drawList = req.drawList,
      .clientData = req.clientData,
      .spriteManager = req.spriteManager,
      .spriteCache = req.spriteCache,
      .technicalItems = technical_items_,
      .tiles = tiles,
      .renderEntries = frame_cache_.renderEntries,
      .occlusionScratch = &frame_cache_.occlusionScratch,
      .anchorWorldPos = req.anchorWorldPos,
      .viewFloor = viewFloor,
      .cameraPos = req.cameraPos,
      .viewportPos = req.viewportPos,
      .viewportSize = req.viewportSize,
      .zoom = req.zoom,
      .style = req.style,
      .map = req.map,
      .animTicks = req.animTicks,
      .animateItems = req.animateItems,
      .animateCreatures = req.animateCreatures,
      .modernHighlight = isModern,
      .recordResolvedParts = isModern,
      .previewRevision = req.previewRevision,
      .providerId = req.providerId,
      .entriesRebuilt = !cacheHit,
      .gpuFrameContext = req.gpuFrameContext,
  };
  if (atlas_renderer_.tryRender(atlasCtx)) {
    if (isModern) {
      out.resolvedParts = &atlas_renderer_.getResolvedParts();
      out.partsRevision = atlas_renderer_.getResolvedPartsRevision();
    }
    return out;
  }

  const PreviewOverlayTileRenderer::EntryRenderContext tileCtx{
      .drawList = req.drawList,
      .clientData = req.clientData,
      .spriteManager = req.spriteManager,
      .spriteCache = req.spriteCache,
      .technicalItems = technical_items_,
      .tiles = tiles,
      .renderEntries = frame_cache_.renderEntries,
      .occlusionScratch = &frame_cache_.occlusionScratch,
      .viewFloor = viewFloor,
      .cameraPos = req.cameraPos,
      .viewportPos = req.viewportPos,
      .viewportSize = req.viewportSize,
      .zoom = req.zoom,
      .tileSizePx = tileSizePx,
      .baseTint = tintColor,
      .map = req.map,
      .animTicks = req.animTicks,
      .animateItems = req.animateItems,
      .animateCreatures = req.animateCreatures,
      .modernHighlight = isModern,
  };
  tile_renderer_.renderEntries(tileCtx);
  if (isModern) {
    ensureCpuResolvedParts(req, viewFloor, cacheHit);
    out.resolvedParts = &cpu_resolved_parts_;
    out.partsRevision = cpu_parts_revision_;
  }
  return out;
}

PreviewSilhouetteRenderOutcome
PreviewOverlay::renderWysiwygSilhouettePass(const PreviewRenderRequest &req,
                                            int viewFloor) {
  Services::ViewSettings fallbackVs{};
  const Services::ViewSettings *effectiveVs = resolveEffectiveViewSettings(
      req, show_all_floors_, floor_visibility_mode_, fallbackVs);
  return silhouette_renderer_.renderWysiwyg(
      PreviewOverlaySilhouetteRenderer::WysiwygRenderContext{
          .drawList = req.drawList, .camera = nullptr, .map = req.map,
          .previewOverrides = req.previewTileOverrides,
          .effectiveOverrides = req.effectiveTileOverrides,
          .clientData = req.clientData, .spriteManager = req.spriteManager,
          .viewSettings = effectiveVs, .technicalItems = technical_items_,
          .animTicks = req.animTicks, .highlightSettings = req.highlightSettings,
          .viewFloor = viewFloor, .cameraPos = req.cameraPos,
          .viewportPos = req.viewportPos, .viewportSize = req.viewportSize,
          .zoom = req.zoom, .mapMutationEpoch = req.mapMutationEpoch,
          .isPasteOrDrag = req.isPasteOrDrag,
      });
}

PreviewSilhouetteRenderOutcome PreviewOverlay::renderSilhouettePass(
    const PreviewRenderRequest &req, int viewFloor, bool isModern,
    bool skipSpritesForLod, const SpritePassOutput &spriteOut) {
  if (!isModern) {
    silhouette_renderer_.clearCache();
    return {};
  }
  return silhouette_renderer_.render(
      PreviewOverlaySilhouetteRenderer::RenderContext{
          .drawList = req.drawList, .camera = nullptr,
          .highlightSettings = req.highlightSettings,
          .resolvedParts = spriteOut.resolvedParts, .tiles = *req.tiles,
          .anchorWorldPos = req.anchorWorldPos, .viewFloor = viewFloor,
          .cameraPos = req.cameraPos, .viewportPos = req.viewportPos,
          .viewportSize = req.viewportSize, .zoom = req.zoom,
          .spriteManager = req.spriteManager,
          .previewRevision = req.previewRevision, .providerId = req.providerId,
          .partsRevision = spriteOut.partsRevision,
          .mapRevision = req.map ? req.map->getRevision() : 0u,
          .isPasteOrDrag = req.isPasteOrDrag,
          .anchorInvariantRigid = req.anchorInvariantRigid,
          .hasOccluders = !frame_cache_.occlusionScratch.occluders.empty(),
          .forcePerimeterLod = skipSpritesForLod,
      });
}

void PreviewOverlay::renderZoneAndPerimeterPass(
    const PreviewRenderRequest &req, int viewFloor, float tileSizePx,
    ImU32 tintColor, bool isModern, bool drawOutlineBorder,
    bool skipSpritesForLod, const PreviewSilhouetteRenderOutcome &silOutcome) {
  const auto &tiles = *req.tiles;
  rebuildPass2Caches(tiles, !isModern && drawOutlineBorder);
  const bool needLod = isModern && silOutcome.perimeter_lod_active;
  // In Modern mode, the GPU sprite silhouette IS the preview border. Only emit
  // tile-grid outline fallbacks when no silhouette, zone, or special overlay
  // is already representing the preview.
  const bool wantModernFallbackOutline =
      isModern && drawOutlineBorder && !needLod &&
      !silOutcome.rendered_primary && !silOutcome.rendered_alert &&
      !frame_cache_.hasAnyZone && !frame_cache_.hasAnyEraseFootprint &&
      frame_cache_.specialOverlayIndices.empty();
  const bool hasEraseTile =
      frame_cache_.hasAnyEraseFootprint || frame_cache_.hasAnyErasePreview;
  const bool destructiveAlert =
      (hasEraseTile || !silOutcome.rendered_primary) &&
      (silOutcome.alert_kind == AppLogic::PreviewAlertKind::DoomedEntities ||
       silOutcome.alert_kind == AppLogic::PreviewAlertKind::LiveEraseAftermath);
  if (isModern && (frame_cache_.hasAnyZone ||
                   frame_cache_.hasAnyEraseFootprint ||
                   wantModernFallbackOutline || needLod)) {
    modern_perimeter_cache_.ensureHoverBuilt(
        tiles, req.anchorWorldPos, frame_cache_.hasAnyZone,
        frame_cache_.hasAnyEraseFootprint, wantModernFallbackOutline, needLod);
  }
  const auto &pc = modern_perimeter_cache_;
  PreviewOverlayTileRenderer::ZoneOverlayContext zoneCtx{
      .drawList = req.drawList, .tiles = tiles, .zoneSpans = frame_cache_.zoneSpans,
      .specialOverlayIndices = frame_cache_.specialOverlayIndices,
      .zoneEdges = frame_cache_.zoneEdges, .outlineEdges = frame_cache_.outlineEdges,
      .anchorWorldPos = req.anchorWorldPos, .viewFloor = viewFloor,
      .cameraPos = req.cameraPos, .viewportPos = req.viewportPos,
      .viewportSize = req.viewportSize, .zoom = req.zoom,
      .tileSizePx = tileSizePx, .tintColor = tintColor,
      .showSpecialTiles = show_special_tiles_, .skipSpritesForLod = skipSpritesForLod,
      .highlightSettings = req.highlightSettings,
      .silhouetteAlertActive = silOutcome.rendered_alert,
      .silhouettePrimaryActive = silOutcome.rendered_primary,
      .modernDestructiveAlert = destructiveAlert, .modernPerimeterLod = needLod,
  };
  if (isModern) {
    zoneCtx.modernZoneGroups = pc.zoneGroups();
    zoneCtx.modernEraseFootprint = pc.eraseFootprintSegments();
    if (wantModernFallbackOutline) {
      zoneCtx.modernValidOutline = pc.validOutlineSegments();
      zoneCtx.modernInvalidOutline = pc.invalidOutlineSegments();
    }
    if (needLod) {
      zoneCtx.modernLodPerimeter = pc.lodPerimeterSegments();
      zoneCtx.modernLodSpans = pc.lodAreaSpans();
    }
  }
  tile_renderer_.renderZoneAndOverlayPasses(zoneCtx);
}

void PreviewOverlay::renderActiveStrokePass(const PreviewRenderRequest &req,
                                            int viewFloor, float tileSizePx,
                                            ImU32 tintColor) {
  Services::ViewSettings fallbackVs{};
  const Services::ViewSettings *effectiveVs = resolveEffectiveViewSettings(
      req, show_all_floors_, floor_visibility_mode_, fallbackVs);
  const auto *tracker = req.activeStrokeTracker;
  // MapPanel clears preview_tile_overrides_ during modern_active_stroke, so
  // effectiveTileOverrides only carries Find/Replace overrides if active.
  const Domain::ITileOverrideProvider *replaceOv =
      (req.effectiveTileOverrides !=
       static_cast<const Domain::ITileOverrideProvider *>(
           req.previewTileOverrides))
          ? req.effectiveTileOverrides
          : nullptr;
  const auto silOutcome = silhouette_renderer_.renderActiveStroke(
      PreviewOverlaySilhouetteRenderer::ActiveStrokeRenderContext{
          .drawList = req.drawList, .camera = nullptr, .map = req.map,
          .strokeTracker = tracker, .replaceOverrides = replaceOv,
          .clientData = req.clientData, .spriteManager = req.spriteManager,
          .viewSettings = effectiveVs, .technicalItems = technical_items_,
          .animTicks = req.animTicks, .highlightSettings = req.highlightSettings,
          .viewFloor = viewFloor, .cameraPos = req.cameraPos,
          .viewportPos = req.viewportPos, .viewportSize = req.viewportSize,
          .zoom = req.zoom, .mapMutationEpoch = req.mapMutationEpoch,
      });

  const bool needLod = silOutcome.perimeter_lod_active;
  const bool needEraseFrame =
      tracker->isEraseStroke() && req.tiles != nullptr && !req.tiles->empty();
  if (!needLod && !needEraseFrame) return;

  if (needLod) modern_perimeter_cache_.ensureStrokeLodBuilt(*tracker);
  if (needEraseFrame) {
    modern_perimeter_cache_.ensureStrokeEraseFrameBuilt(
        *req.tiles, req.anchorWorldPos, req.previewRevision);
  }
  const bool drawEraseFrame =
      needEraseFrame && !modern_perimeter_cache_.eraseFootprintSegments().empty();
  if (!needLod && !drawEraseFrame) return;

  PreviewOverlayTileRenderer::ZoneOverlayContext zoneCtx{
      .drawList = req.drawList, .anchorWorldPos = req.anchorWorldPos,
      .viewFloor = viewFloor, .cameraPos = req.cameraPos,
      .viewportPos = req.viewportPos, .viewportSize = req.viewportSize,
      .zoom = req.zoom, .tileSizePx = tileSizePx, .tintColor = tintColor,
      .showSpecialTiles = false, .highlightSettings = req.highlightSettings,
      .silhouetteAlertActive = silOutcome.rendered_alert,
      .silhouettePrimaryActive = silOutcome.rendered_primary,
      .modernDestructiveAlert =
          tracker->isEraseStroke() ||
          (!tracker->hasAnyPrimary() && tracker->hasAnyAlert()),
      .modernPerimeterLod = needLod,
  };
  if (drawEraseFrame) {
    zoneCtx.modernEraseFootprint =
        modern_perimeter_cache_.eraseFootprintSegments();
  }
  if (needLod) {
    zoneCtx.modernLodPerimeter = modern_perimeter_cache_.lodPerimeterSegments();
    zoneCtx.modernLodSpans = modern_perimeter_cache_.lodAreaSpans();
  }
  tile_renderer_.renderZoneAndOverlayPasses(zoneCtx);
}

void PreviewOverlay::render(const PreviewRenderRequest &req) {
  const bool isModern =
      req.highlightSettings != nullptr &&
      req.highlightSettings->mode == Core::HighlightMode::Modern;
  const bool activeStrokeMode =
      isModern && req.activeStrokeTracker != nullptr &&
      req.activeStrokeTracker->isActive() &&
      req.activeStrokeTracker->hasChanges();
  const bool wysiwygActive =
      !activeStrokeMode && isModern && req.previewTileOverrides != nullptr &&
      req.previewTileOverrides->isActive();
  if (!isModern && req.activeStrokeTracker != nullptr &&
      req.activeStrokeTracker->isActive()) {
    silhouette_renderer_.clearCache();
  }
  if (!req.drawList || !req.clientData ||
      (!req.spriteCache && !wysiwygActive && !activeStrokeMode) ||
      !(req.zoom > 0.0f) || !std::isfinite(req.zoom)) {
    return;
  }

  if (activeStrokeMode) {
    const int viewFloor = req.currentFloor.value_or(
        static_cast<int>(req.activeStrokeTracker->getFirstTouchedTile().z));
    const ImU32 tintColor = getPreviewStyleColor(req.style);
    const float tileSizePx = Config::Rendering::TILE_SIZE * req.zoom;
    renderActiveStrokePass(req, viewFloor, tileSizePx, tintColor);
    return;
  }

  if (!req.tiles || req.tiles->empty()) {
    resetFrameCaches();
    return;
  }
  const auto &tiles = *req.tiles;

  const int viewFloor =
      req.currentFloor.value_or(static_cast<int>(req.anchorWorldPos.z));
  const ImU32 tintColor = getPreviewStyleColor(req.style);
  const float tileSizePx = Config::Rendering::TILE_SIZE * req.zoom;
  const bool drawOutlineBorder =
      (req.style == Services::Preview::PreviewStyle::Outline);

  const PreviewFrameCacheKey frameKey{
      .previewRevision = req.previewRevision,
      .providerId = req.providerId,
      .tilesSize = tiles.size(),
      .anchor = req.anchorWorldPos,
      .map = req.map,
      .mapRevision = req.map ? req.map->getRevision() : 0u,
      .clientData = req.clientData,
      .techItems = technical_items_,
      .viewFloor = viewFloor,
      .showAllFloors = show_all_floors_,
      .floorVisibilityMode = floor_visibility_mode_,
  };
  const bool cacheHit =
      req.previewRevision != 0 && frame_cache_.valid &&
      frame_cache_.key == frameKey;

  if (wysiwygActive) {
    if (!cacheHit) rebuildFrameCache(tiles, frameKey, true);
    const auto silOutcome = renderWysiwygSilhouettePass(req, viewFloor);
    renderZoneAndPerimeterPass(req, viewFloor, tileSizePx, tintColor, isModern,
                               drawOutlineBorder, false, silOutcome);
    return;
  }

  const bool fullCacheHit = cacheHit && !frame_cache_wysiwyg_only_;
  if (!fullCacheHit) rebuildFrameCache(tiles, frameKey, false);

  const bool skipSpritesForLod =
      frame_cache_.hasAnyZone && tileSizePx < 12.0f &&
      (frame_cache_.renderEntries.size() > 512u ||
       frame_cache_.eraseTileCount > 512u);

  if (!skipSpritesForLod) {
    tile_renderer_.renderEraseMaskPass(req.drawList, frame_cache_.eraseSpans,
                                       req.anchorWorldPos, viewFloor,
                                       req.cameraPos, req.viewportPos,
                                       req.viewportSize, req.zoom, tileSizePx);
  }

  SpritePassOutput spriteOut{};
  if (!skipSpritesForLod && !frame_cache_.renderEntries.empty()) {
    spriteOut = renderSpritePass(req, viewFloor, tileSizePx, tintColor,
                                 isModern, fullCacheHit);
  }

  const PreviewSilhouetteRenderOutcome silOutcome =
      renderSilhouettePass(req, viewFloor, isModern, skipSpritesForLod,
                           spriteOut);
  renderZoneAndPerimeterPass(req, viewFloor, tileSizePx, tintColor, isModern,
                             drawOutlineBorder, skipSpritesForLod, silOutcome);
}

} // namespace MapEditor::Presentation
