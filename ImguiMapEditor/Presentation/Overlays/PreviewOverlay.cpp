#include "PreviewOverlay.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/GridSpanEdgeUtils.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/Preview/ActiveStrokeDiffTracker.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <tuple>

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

bool PreviewOverlay::initializeGpu(Rendering::GpuDevice &device,
                                   Rendering::GpuPipelineCache &pipelines,
                                   Rendering::GpuStagingRing *staging_ring) {
  return atlas_renderer_.initialize(device, pipelines, staging_ring);
}

void PreviewOverlay::shutdownGpu() noexcept {
  atlas_renderer_.shutdown();
  tile_mask_renderer_.shutdownGpu();
  silhouette_renderer_.clearCache();
  resetFrameCaches();
}

void PreviewOverlay::setSilhouettePipeline(
    Rendering::SilhouetteOverlayRenderer *pipeline,
    SilhouetteSubmissionQueue *queue) noexcept {
  silhouette_renderer_.setSilhouettePipeline(pipeline, queue);
}

void PreviewOverlay::setTileMaskPipeline(
    Rendering::TileMaskOverlayRenderer *pipeline,
    TileMaskSubmissionQueue *queue) noexcept {
  tile_mask_renderer_.setPipeline(pipeline, queue);
}

void PreviewOverlay::clearCache() noexcept { resetFrameCaches(); }

void PreviewOverlay::rebuildSpecialOverlays(
    const std::vector<Services::Preview::PreviewTileData> &tiles) {
  frame_cache_.specialOverlayIndices.clear();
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

void PreviewOverlay::resetFrameCaches() {
  frame_cache_.reset();
  frame_cache_wysiwyg_only_ = false;
  atlas_renderer_.invalidateCache();
  silhouette_renderer_.clearCache();
}

void PreviewOverlay::rebuildFrameCache(
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const PreviewFrameCacheKey &key, bool wysiwygOnly) {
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

  const int viewFloor = key.viewFloor.value_or(static_cast<int>(key.anchor.z));
  rebuildEraseMaskSpans(tiles, key.anchor, viewFloor, key.map);
  Services::Preview::collectPreviewSeOccluders(
      tiles, key.anchor, key.map, key.clientData, frame_cache_.occlusionScratch,
      technical_items_);

  auto &entries = frame_cache_.renderEntries;
  entries.clear();
  entries.reserve(tiles.size() +
                  frame_cache_.occlusionScratch.occluders.size());
  for (size_t i = 0; i < tiles.size(); ++i) {
    const auto &tile = tiles[i];
    if (tile.items.empty() && !tile.creature_name.has_value()) continue;
    const int wz = static_cast<int>(key.anchor.z) +
                   static_cast<int>(tile.relativePosition.z);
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
                                 bool isModern, bool needResolvedParts,
                                 bool cacheHit) {
  SpritePassOutput out{};
  const auto &tiles = *req.tiles;
  const PreviewOverlayAtlasRenderer::RenderContext atlasCtx{
      .drawList = req.drawList, .clientData = req.clientData,
      .spriteManager = req.spriteManager, .spriteCache = req.spriteCache,
      .technicalItems = technical_items_, .tiles = tiles,
      .renderEntries = frame_cache_.renderEntries,
      .occlusionScratch = &frame_cache_.occlusionScratch,
      .anchorWorldPos = req.anchorWorldPos, .viewFloor = viewFloor,
      .cameraPos = req.cameraPos, .viewportPos = req.viewportPos,
      .viewportSize = req.viewportSize, .zoom = req.zoom, .style = req.style,
      .map = req.map, .animTicks = req.animTicks,
      .animateItems = req.animateItems, .animateCreatures = req.animateCreatures,
      .modernHighlight = isModern, .recordResolvedParts = needResolvedParts,
      .previewRevision = req.previewRevision, .providerId = req.providerId,
      .entriesRebuilt = !cacheHit, .gpuFrameContext = req.gpuFrameContext,
  };
  if (atlas_renderer_.tryRender(atlasCtx)) {
    if (needResolvedParts) {
      out.resolvedParts = &atlas_renderer_.getResolvedParts();
      out.partsRevision = atlas_renderer_.getResolvedPartsRevision();
    }
    return out;
  }

  tile_renderer_.renderEntries(PreviewOverlayTileRenderer::EntryRenderContext{
      .drawList = req.drawList, .clientData = req.clientData,
      .spriteManager = req.spriteManager, .spriteCache = req.spriteCache,
      .technicalItems = technical_items_, .tiles = tiles,
      .renderEntries = frame_cache_.renderEntries,
      .occlusionScratch = &frame_cache_.occlusionScratch,
      .viewFloor = viewFloor, .cameraPos = req.cameraPos,
      .viewportPos = req.viewportPos, .viewportSize = req.viewportSize,
      .zoom = req.zoom, .tileSizePx = tileSizePx, .baseTint = tintColor,
      .map = req.map, .animTicks = req.animTicks,
      .animateItems = req.animateItems, .animateCreatures = req.animateCreatures,
      .modernHighlight = isModern,
  });
  return out;
}

void PreviewOverlay::renderFootprintMaskOverlay(
    const PreviewRenderRequest &req, int viewFloor, ImU32 tintColor,
    bool showAllFloors, Core::FloorVisibilityMode visMode, bool isPasteOrDrag,
    bool suppressWash, bool subtleEraseCursor) {
  (void)tile_mask_renderer_.renderFootprintMask(
      PreviewTileMaskRenderer::FootprintMaskRenderContext{
          .drawList = req.drawList, .footprint = &(*req.footprintMask),
          .highlightSettings = req.highlightSettings, .map = req.map,
          .gpuFrameContext = req.gpuFrameContext, .viewFloor = viewFloor,
          .cameraPos = req.cameraPos, .viewportPos = req.viewportPos,
          .viewportSize = req.viewportSize, .zoom = req.zoom,
          .classicTintColor = tintColor, .isPasteOrDrag = isPasteOrDrag,
          .showAllFloors = showAllFloors, .floorVisibilityMode = visMode,
          .suppressWash = suppressWash, .subtleEraseCursor = subtleEraseCursor,
      });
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

void PreviewOverlay::renderSpecialOverlaysPass(const PreviewRenderRequest &req,
                                               int viewFloor, float tileSizePx,
                                               bool silhouettePrimaryActive,
                                               bool renderTileZoneWash) {
  if (frame_cache_.specialOverlayIndices.empty() && !renderTileZoneWash) {
    return;
  }
  tile_renderer_.renderZoneAndOverlayPasses(
      PreviewOverlayTileRenderer::ZoneOverlayContext{
          .drawList = req.drawList,
          .tiles = *req.tiles,
          .specialOverlayIndices = frame_cache_.specialOverlayIndices,
          .anchorWorldPos = req.anchorWorldPos,
          .viewFloor = viewFloor,
          .cameraPos = req.cameraPos,
          .viewportPos = req.viewportPos,
          .viewportSize = req.viewportSize,
          .zoom = req.zoom,
          .tileSizePx = tileSizePx,
          .showSpecialTiles = show_special_tiles_,
          .highlightSettings = req.highlightSettings,
          .silhouettePrimaryActive = silhouettePrimaryActive,
          .renderTileZoneWash = renderTileZoneWash,
      });
}

void PreviewOverlay::renderActiveStrokePass(const PreviewRenderRequest &req,
                                            int viewFloor, ImU32 tintColor) {
  Services::ViewSettings fallbackVs{};
  const Services::ViewSettings *effectiveVs = resolveEffectiveViewSettings(
      req, show_all_floors_, floor_visibility_mode_, fallbackVs);
  auto *tracker = req.activeStrokeTracker;
  const Domain::ITileOverrideProvider *replaceOv =
      (req.effectiveTileOverrides !=
       static_cast<const Domain::ITileOverrideProvider *>(
           req.previewTileOverrides))
          ? req.effectiveTileOverrides
          : nullptr;
  const auto silOutcome = silhouette_renderer_.renderActiveStroke(
      PreviewOverlaySilhouetteRenderer::ActiveStrokeRenderContext{
          .drawList = req.drawList,
          .camera = nullptr,
          .map = req.map,
          .strokeTracker = tracker,
          .replaceOverrides = replaceOv,
          .clientData = req.clientData,
          .spriteManager = req.spriteManager,
          .viewSettings = effectiveVs,
          .technicalItems = technical_items_,
          .animTicks = req.animTicks,
          .highlightSettings = req.highlightSettings,
          .viewFloor = viewFloor,
          .cameraPos = req.cameraPos,
          .viewportPos = req.viewportPos,
          .viewportSize = req.viewportSize,
          .zoom = req.zoom,
          .mapMutationEpoch = req.mapMutationEpoch,
      });

  if (!tile_mask_renderer_.isReady() || req.gpuFrameContext == nullptr) {
    return;
  }
  if (silOutcome.perimeter_lod_active) {
    (void)tile_mask_renderer_.renderActiveStrokeTileMask(
        PreviewTileMaskRenderer::ActiveStrokeTileMaskContext{
            .drawList = req.drawList,
            .strokeTracker = tracker,
            .highlightSettings = req.highlightSettings,
            .map = req.map,
            .gpuFrameContext = req.gpuFrameContext,
            .viewFloor = viewFloor,
            .cameraPos = req.cameraPos,
            .viewportPos = req.viewportPos,
            .viewportSize = req.viewportSize,
            .zoom = req.zoom,
            .showAllFloors = effectiveVs->show_all_floors,
            .floorVisibilityMode = effectiveVs->floor_visibility_mode,
        });
  }
  if (tracker->isEraseStroke() && req.footprintMask.has_value()) {
    renderFootprintMaskOverlay(req, viewFloor, tintColor,
                               effectiveVs->show_all_floors,
                               effectiveVs->floor_visibility_mode, false, true,
                               true);
  }
}

void PreviewOverlay::render(const PreviewRenderRequest &req) {
  const bool isModern =
      req.highlightSettings != nullptr &&
      req.highlightSettings->mode == Core::HighlightMode::Modern;
  const bool activeStrokeMode =
      isModern && req.activeStrokeTracker != nullptr &&
      req.activeStrokeTracker->isActive() &&
      req.activeStrokeTracker->hasChanges();
  const bool wysiwygActive = !activeStrokeMode && isModern &&
                             req.previewTileOverrides != nullptr &&
                             req.previewTileOverrides->isActive();
  const bool gpuTileMaskReady =
      tile_mask_renderer_.isReady() && req.gpuFrameContext != nullptr;
  const bool useFootprintMaskLod =
      !activeStrokeMode &&
      req.detailTier == Core::PreviewDetailTier::FootprintMaskLod &&
      req.footprintMask.has_value() && gpuTileMaskReady;
  if (!isModern && req.activeStrokeTracker &&
      req.activeStrokeTracker->isActive()) {
    silhouette_renderer_.clearCache();
  }
  if (!req.drawList || !req.clientData ||
      (!req.spriteCache && !wysiwygActive && !activeStrokeMode &&
       !useFootprintMaskLod) ||
      !(req.zoom > 0.0f) || !std::isfinite(req.zoom)) {
    return;
  }

  if (activeStrokeMode) {
    const int viewFloor = req.currentFloor.value_or(
        static_cast<int>(req.activeStrokeTracker->getFirstTouchedTile().z));
    renderActiveStrokePass(req, viewFloor, getPreviewStyleColor(req.style));
    return;
  }

  if (useFootprintMaskLod) {
    const int viewFloor =
        req.currentFloor.value_or(static_cast<int>(req.anchorWorldPos.z));
    renderFootprintMaskOverlay(req, viewFloor, getPreviewStyleColor(req.style),
                               show_all_floors_, floor_visibility_mode_,
                               req.isPasteOrDrag, false, false);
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
    bool gpuMaskSubmitted = false;
    if (gpuTileMaskReady && req.footprintMask.has_value() &&
        (frame_cache_.hasAnyZone || frame_cache_.hasAnyEraseFootprint)) {
      const bool subtleErase =
          frame_cache_.hasAnyEraseFootprint && !frame_cache_.hasAnyZone;
      renderFootprintMaskOverlay(req, viewFloor, tintColor, show_all_floors_,
                                 floor_visibility_mode_, req.isPasteOrDrag,
                                 subtleErase, subtleErase);
      gpuMaskSubmitted = true;
    }
    renderSpecialOverlaysPass(req, viewFloor, tileSizePx,
                              silOutcome.rendered_primary,
                              !gpuMaskSubmitted && frame_cache_.hasAnyZone);
    return;
  }

  const bool fullCacheHit = cacheHit && !frame_cache_wysiwyg_only_;
  if (!fullCacheHit) rebuildFrameCache(tiles, frameKey, false);

  const bool skipSpritesForLod =
      tileSizePx < Core::RenderLodPolicy::kSpriteLodMinTilePx;
  if (!skipSpritesForLod) {
    tile_renderer_.renderEraseMaskPass(req.drawList, frame_cache_.eraseSpans,
                                       req.anchorWorldPos, viewFloor,
                                       req.cameraPos, req.viewportPos,
                                       req.viewportSize, req.zoom, tileSizePx);
  }

  const bool wantSpriteSilhouette =
      isModern && req.detailTier == Core::PreviewDetailTier::FullWysiwyg &&
      Core::RenderLodPolicy::isSpriteSilhouetteAllowed(req.zoom);
  SpritePassOutput spriteOut{};
  if (!skipSpritesForLod && !frame_cache_.renderEntries.empty()) {
    spriteOut = renderSpritePass(req, viewFloor, tileSizePx, tintColor,
                                 isModern, wantSpriteSilhouette, fullCacheHit);
  }

  PreviewSilhouetteRenderOutcome silOutcome{};
  if (wantSpriteSilhouette) {
    silOutcome = renderSilhouettePass(req, viewFloor, isModern,
                                      skipSpritesForLod, spriteOut);
  }

  bool gpuMaskSubmitted = false;
  if (gpuTileMaskReady && req.footprintMask.has_value()) {
    const bool wantMaskOverlay =
        isModern
            ? (req.detailTier == Core::PreviewDetailTier::ViewportSpriteLod ||
               silOutcome.perimeter_lod_active || frame_cache_.hasAnyZone ||
               frame_cache_.hasAnyEraseFootprint ||
               (drawOutlineBorder && !silOutcome.rendered_primary &&
                !silOutcome.rendered_alert &&
                frame_cache_.specialOverlayIndices.empty()))
            : (frame_cache_.hasAnyZone || frame_cache_.hasAnyEraseFootprint ||
               drawOutlineBorder);
    if (wantMaskOverlay) {
      const bool subtleErase =
          isModern && frame_cache_.hasAnyEraseFootprint &&
          !frame_cache_.hasAnyZone;
      const bool suppressWash =
          subtleErase ||
          (!skipSpritesForLod && req.footprintMask->zone_color == 0u);
      renderFootprintMaskOverlay(req, viewFloor, tintColor, show_all_floors_,
                                 floor_visibility_mode_, req.isPasteOrDrag,
                                 suppressWash, subtleErase);
      gpuMaskSubmitted = true;
    }
  }

  renderSpecialOverlaysPass(req, viewFloor, tileSizePx,
                            silOutcome.rendered_primary,
                            !gpuMaskSubmitted && frame_cache_.hasAnyZone);
}

} // namespace MapEditor::Presentation
