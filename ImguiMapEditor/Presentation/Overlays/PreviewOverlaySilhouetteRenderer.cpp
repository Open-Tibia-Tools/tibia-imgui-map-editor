#include "Presentation/Overlays/PreviewOverlaySilhouetteRenderer.h"

#include "Domain/ICoordinateTransformer.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/Preview/ActiveStrokeDiffTracker.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace MapEditor::Presentation {

namespace {

constexpr float kClipPadWorldPx = Config::Rendering::TILE_SIZE * 2.0f;
constexpr int kClipBucketWorldPx = 128;

[[nodiscard]] int floorClipBucket(int v) noexcept {
  const int r = v % kClipBucketWorldPx;
  if (r == 0) {
    return v;
  }
  return v - (r < 0 ? (r + kClipBucketWorldPx) : r);
}

[[nodiscard]] int ceilClipBucket(int v) noexcept {
  const int r = v % kClipBucketWorldPx;
  if (r == 0) {
    return v;
  }
  return v + (r > 0 ? (kClipBucketWorldPx - r) : -r);
}

[[nodiscard]] bool
computeClipBucketRect(const Domain::ICoordinateTransformer &camera,
                      const Domain::Position &ref_origin, float zoom,
                      int32_t &out_min_x, int32_t &out_min_y,
                      int32_t &out_max_x, int32_t &out_max_y) noexcept {
  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  if (!(vp_size.x > 0.0f && vp_size.y > 0.0f && zoom > 0.0f)) {
    return false;
  }
  const glm::vec2 ref_screen = camera.tileToScreen(ref_origin);
  const float inv_zoom = 1.0f / zoom;
  out_min_x = floorClipBucket(static_cast<int>(
      std::floor((vp_pos.x - ref_screen.x) * inv_zoom - kClipPadWorldPx)));
  out_min_y = floorClipBucket(static_cast<int>(
      std::floor((vp_pos.y - ref_screen.y) * inv_zoom - kClipPadWorldPx)));
  out_max_x = ceilClipBucket(static_cast<int>(std::ceil(
      (vp_pos.x + vp_size.x - ref_screen.x) * inv_zoom + kClipPadWorldPx)));
  out_max_y = ceilClipBucket(static_cast<int>(std::ceil(
      (vp_pos.y + vp_size.y - ref_screen.y) * inv_zoom + kClipPadWorldPx)));
  return out_min_x < out_max_x && out_min_y < out_max_y;
}

/**
 * True when a tile represents a live-erase aftermath cell on the primary
 * brush footprint (e.g., Eraser live preview, Ctrl+Ground, Ctrl+Raw) rather
 * than a normal draw replacing existing ground or a doomed-entity erase.
 */
[[nodiscard]] bool isLiveEraseAftermathTile(
    const Services::Preview::PreviewTileData &tile) noexcept {
  if (!tile.is_erase_preview || !tile.is_primary_footprint) {
    return false;
  }
  using Role = Services::Preview::PreviewItemRole;
  if (tile.creature_name.has_value() &&
      (isPreviewHighlightTargetRole(tile.creature_role) ||
       tile.creature_role == Role::Doomed)) {
    return false;
  }
  for (const auto &item : tile.items) {
    if (isPreviewHighlightTargetRole(item.role) || item.role == Role::Doomed) {
      return false;
    }
  }
  return true;
}

void populateEraseFootprintRects(
    std::span<const Services::Preview::PreviewTileData> tiles,
    const Domain::Position &anchor_world_pos, int view_floor,
    std::vector<Rendering::SpritePartRect> &out) {
  out.clear();
  if (tiles.empty()) {
    return;
  }
  constexpr float kTs = Config::Rendering::TILE_SIZE;
  constexpr uint16_t kDim = static_cast<uint16_t>(Config::Rendering::TILE_DIMENSION);
  const float view_floor_offset =
      Rendering::FloorIterator::getFloorOffset(view_floor, view_floor);

  for (const auto &tile : tiles) {
    if (!isLiveEraseAftermathTile(tile)) {
      continue;
    }
    const int world_z =
        static_cast<int>(anchor_world_pos.z) + static_cast<int>(tile.relativePosition.z);
    if (world_z < Config::Map::MIN_FLOOR || world_z > Config::Map::MAX_FLOOR) {
      continue;
    }
    const float floor_shift =
        Rendering::FloorIterator::getFloorOffset(view_floor, world_z) -
        view_floor_offset;
    out.push_back(Rendering::SpritePartRect{
        .spriteId = 0u,
        .left = static_cast<float>(tile.relativePosition.x) * kTs - floor_shift,
        .top = static_cast<float>(tile.relativePosition.y) * kTs - floor_shift,
        .width = kTs,
        .height = kTs,
        .texW = kDim,
        .texH = kDim,
    });
  }
}

void populatePartInputs(
    const PreviewResolvedPartsSnapshot *snapshot,
    std::vector<AppLogic::PreviewSilhouettePartInput> &out_parts,
    std::vector<AppLogic::PreviewSilhouetteSolidRectInput> &out_solid_rects) {
  out_parts.clear();
  out_solid_rects.clear();
  if (!snapshot) {
    return;
  }

  out_parts.reserve(snapshot->parts.size());
  for (const auto &p : snapshot->parts) {
    out_parts.push_back(AppLogic::PreviewSilhouettePartInput{
        .part = p.part,
        .role = p.role,
        .is_occluder = p.isOccluder,
        .is_invalid = p.isInvalid,
        .is_erase_preview = p.isErasePreview,
        .is_creature = p.isCreature,
        .is_primary_footprint = p.isPrimaryFootprint,
    });
  }

  out_solid_rects.reserve(snapshot->solidRects.size());
  for (const auto &sr : snapshot->solidRects) {
    const uint16_t tex_w = static_cast<uint16_t>(
        std::clamp<int>(static_cast<int>(std::lround(sr.width)), 1, 65535));
    const uint16_t tex_h = static_cast<uint16_t>(
        std::clamp<int>(static_cast<int>(std::lround(sr.height)), 1, 65535));
    out_solid_rects.push_back(AppLogic::PreviewSilhouetteSolidRectInput{
        .rect =
            Rendering::SpritePartRect{
                .spriteId = 0u,
                .left = sr.left,
                .top = sr.top,
                .width = sr.width,
                .height = sr.height,
                .texW = tex_w,
                .texH = tex_h,
            },
        .role = sr.role,
        .is_invalid = sr.isInvalid,
        .is_erase_preview = sr.isErasePreview,
        .is_primary_footprint = sr.isPrimaryFootprint,
    });
  }
}

[[nodiscard]] Core::HighlightContext
resolveAlertContext(AppLogic::PreviewAlertKind kind) noexcept {
  switch (kind) {
  case AppLogic::PreviewAlertKind::InvalidPlacement:
    return Core::HighlightContext::InvalidPreview;
  case AppLogic::PreviewAlertKind::DoomedEntities:
    return Core::HighlightContext::DestructivePreview;
  case AppLogic::PreviewAlertKind::LiveEraseAftermath:
    return Core::HighlightContext::DestructiveAftermath;
  case AppLogic::PreviewAlertKind::None:
    break;
  }
  return Core::HighlightContext::InvalidPreview;
}

[[nodiscard]] bool submitSilhouetteLayer(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const AppLogic::UnifiedSilhouetteResult &layer,
    const Domain::Position &fallback_origin, float zoom, bool gpu_ok,
    Rendering::SilhouetteOverlayRenderer *pipeline,
    Rendering::SilhouetteMaskTexture &texture,
    SilhouetteMaskUploadTracker &tracker, SilhouetteSubmissionQueue *queue,
    const Core::HighlightSettings *highlight_settings,
    Core::HighlightContext context, double now_sec, bool allow_hatch) {
  if (!layer.mask.isValid() && layer.contour_segments.empty()) {
    return false;
  }
  const HighlightOverlayVisuals visuals =
      resolveHighlightVisuals(highlight_settings, context, zoom, now_sec);
  return submitOrDrawSilhouetteLayer(SilhouetteLayerRenderInput{
      .draw_list = draw_list,
      .camera = &camera,
      .mask = &layer.mask,
      .contour_segments = layer.contour_segments,
      .hatch_segments = layer.hatch_segments,
      .fallback_origin = fallback_origin,
      .zoom = zoom,
      .gpu_ok = gpu_ok,
      .pipeline = pipeline,
      .mask_texture = &texture,
      .tracker = &tracker,
      .queue = queue,
      .style = makeSilhouetteOverlayStyle(visuals, allow_hatch),
  });
}

/**
 * Resolves the parts revision passed to PreviewSilhouetteBuilder::updateCached.
 *
 * Contract: rigid Paste/Drag providers (`anchorInvariantRigid == true`) must
 * expose a non-zero monotonic `content_revision` (`IPreviewProvider::getContentRevision`)
 * that bumps whenever copied/dragged contents change (replace, rotate, flip).
 * While `!hasOccluders && !hasAnimatedPrimary`, anchor-relative geometry is
 * invariant across cursor moves even when PreviewOverlayAtlasRenderer rebuilds
 * instances, so we fold `(solidRects.size(), parts.size())` here (capturing
 * pending->loaded sprite transitions) and rely on `provider_id`,
 * `content_revision`, `sprite_cache_generation`, and `alpha_mask_count` for
 * invalidation, preserving the 0 ms rigid-body translation fast path.
 */
[[nodiscard]] uint64_t resolveEffectivePartsRevision(
    const PreviewOverlaySilhouetteRenderer::RenderContext &ctx) noexcept {
  const bool has_animated_primary =
      ctx.resolvedParts != nullptr && ctx.resolvedParts->hasAnimatedPrimary;
  if (ctx.anchorInvariantRigid && !ctx.hasOccluders && !has_animated_primary) {
    const uint64_t part_count =
        ctx.resolvedParts ? static_cast<uint64_t>(ctx.resolvedParts->parts.size())
                          : 0u;
    const uint64_t solid_count =
        ctx.resolvedParts
            ? static_cast<uint64_t>(ctx.resolvedParts->solidRects.size())
            : 0u;
    return (solid_count << 32) ^ part_count;
  }
  return ctx.partsRevision;
}

} // namespace

void PreviewOverlaySilhouetteRenderer::setSilhouettePipeline(
    Rendering::SilhouetteOverlayRenderer *pipeline,
    SilhouetteSubmissionQueue *queue) noexcept {
  silhouette_pipeline_ = pipeline;
  submission_queue_ = queue;
}

void PreviewOverlaySilhouetteRenderer::clearCache() noexcept {
  cache_.clear();
  wysiwyg_cache_.clear();
  active_stroke_cache_.clear();
  primary_upload_tracker_.reset();
  alert_upload_tracker_.reset();
  primary_texture_.reset();
  alert_texture_.reset();
}

PreviewSilhouetteRenderOutcome
PreviewOverlaySilhouetteRenderer::renderActiveStroke(
    const ActiveStrokeRenderContext &ctx) {
  PreviewSilhouetteRenderOutcome outcome{};
  if (!ctx.drawList || !ctx.highlightSettings ||
      ctx.highlightSettings->mode != Core::HighlightMode::Modern || !ctx.map ||
      !ctx.strokeTracker || !ctx.strokeTracker->isActive() ||
      !ctx.strokeTracker->hasChanges() || !(ctx.zoom > 0.0f) ||
      !std::isfinite(ctx.zoom)) {
    if (active_stroke_cache_.has_key || active_stroke_cache_.result.active) {
      active_stroke_cache_.clear();
      primary_upload_tracker_.reset();
      alert_upload_tracker_.reset();
    }
    return outcome;
  }

  if (cache_.has_key || wysiwyg_cache_.has_key ||
      wysiwyg_cache_.result.active) {
    cache_.clear();
    wysiwyg_cache_.clear();
    primary_upload_tracker_.reset();
    alert_upload_tracker_.reset();
  }

  const PreviewCameraAdapter fallback_camera(
      ctx.viewFloor, ctx.cameraPos, ctx.viewportPos, ctx.viewportSize,
      ctx.zoom);
  const Domain::ICoordinateTransformer &camera =
      (ctx.camera != nullptr) ? *ctx.camera : fallback_camera;

  int32_t vp_clip_min_x = 0, vp_clip_min_y = 0;
  int32_t vp_clip_max_x = 0, vp_clip_max_y = 0;
  const bool has_clip = computeClipBucketRect(
      camera, Domain::Position{0, 0, static_cast<int16_t>(ctx.viewFloor)},
      ctx.zoom, vp_clip_min_x, vp_clip_min_y, vp_clip_max_x, vp_clip_max_y);

  const bool gpu_ok = silhouette_pipeline_ != nullptr &&
                      submission_queue_ != nullptr &&
                      silhouette_pipeline_->ensureInitialized();

  const AppLogic::ActiveStrokeSilhouetteRequest req{
      .map = ctx.map,
      .tracker = ctx.strokeTracker,
      .replace_overrides = ctx.replaceOverrides,
      .client_data = ctx.clientData,
      .sprite_manager = ctx.spriteManager,
      .view_settings = ctx.viewSettings,
      .technical_items = ctx.technicalItems,
      .active_floor = static_cast<int16_t>(ctx.viewFloor),
      .zoom = ctx.zoom,
      .has_viewport_clip_world_px = has_clip,
      .vp_clip_min_x = vp_clip_min_x,
      .vp_clip_min_y = vp_clip_min_y,
      .vp_clip_max_x = vp_clip_max_x,
      .vp_clip_max_y = vp_clip_max_y,
      .anim_item_ms = ctx.animTicks ? ctx.animTicks->global_ms : 0,
      .anim_creature_ms = ctx.animTicks ? ctx.animTicks->creature_ms : 0,
      .map_mutation_epoch = ctx.mapMutationEpoch,
      .extract_cpu_segments = !gpu_ok,
  };

  const auto &res = AppLogic::ActiveStrokeSilhouetteBuilder::updateCached(
      req, active_stroke_cache_);
  outcome.alert_kind = res.alert_kind;
  if (res.tier == AppLogic::ActiveStrokeSilhouetteTier::PerimeterAndWashLod) {
    outcome.perimeter_lod_active = true;
    return outcome;
  }
  if (!res.active) {
    return outcome;
  }

  const double now_sec =
      (ctx.nowSec >= 0.0)
          ? ctx.nowSec
          : (ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0);
  const Domain::Position fallback_origin{
      0, 0, static_cast<int16_t>(ctx.viewFloor)};

  if (res.has_primary) {
    outcome.rendered_primary = submitSilhouetteLayer(
        ctx.drawList, camera, res.primary, fallback_origin, ctx.zoom, gpu_ok,
        silhouette_pipeline_, primary_texture_, primary_upload_tracker_,
        submission_queue_, ctx.highlightSettings,
        Core::HighlightContext::BrushPreview, now_sec, false);
  }
  if (res.has_alert && res.alert_kind != AppLogic::PreviewAlertKind::None) {
    outcome.rendered_alert = submitSilhouetteLayer(
        ctx.drawList, camera, res.alert, fallback_origin, ctx.zoom, gpu_ok,
        silhouette_pipeline_, alert_texture_, alert_upload_tracker_,
        submission_queue_, ctx.highlightSettings,
        resolveAlertContext(res.alert_kind), now_sec, false);
  }
  return outcome;
}

PreviewSilhouetteRenderOutcome
PreviewOverlaySilhouetteRenderer::renderWysiwyg(
    const WysiwygRenderContext &ctx) {
  PreviewSilhouetteRenderOutcome outcome{};
  if (!ctx.drawList || !ctx.highlightSettings ||
      ctx.highlightSettings->mode != Core::HighlightMode::Modern || !ctx.map ||
      !ctx.previewOverrides || !ctx.previewOverrides->isActive() ||
      !(ctx.zoom > 0.0f) || !std::isfinite(ctx.zoom)) {
    if (wysiwyg_cache_.has_key || wysiwyg_cache_.result.active) {
      wysiwyg_cache_.clear();
      primary_upload_tracker_.reset();
      alert_upload_tracker_.reset();
    }
    return outcome;
  }

  if (cache_.has_key || active_stroke_cache_.has_key ||
      active_stroke_cache_.result.active) {
    cache_.clear();
    active_stroke_cache_.clear();
    primary_upload_tracker_.reset();
    alert_upload_tracker_.reset();
  }

  const PreviewCameraAdapter fallback_camera(
      ctx.viewFloor, ctx.cameraPos, ctx.viewportPos, ctx.viewportSize,
      ctx.zoom);
  const Domain::ICoordinateTransformer &camera =
      (ctx.camera != nullptr) ? *ctx.camera : fallback_camera;

  const bool gpu_ok = silhouette_pipeline_ != nullptr &&
                      submission_queue_ != nullptr &&
                      silhouette_pipeline_->ensureInitialized();

  const AppLogic::WysiwygPreviewSilhouetteRequest req{
      .map = ctx.map,
      .preview_overrides = ctx.previewOverrides,
      .effective_overrides =
          ctx.effectiveOverrides != nullptr
              ? ctx.effectiveOverrides
              : static_cast<const Domain::ITileOverrideProvider *>(
                    ctx.previewOverrides),
      .client_data = ctx.clientData,
      .sprite_manager = ctx.spriteManager,
      .view_settings = ctx.viewSettings,
      .technical_items = ctx.technicalItems,
      .active_floor = static_cast<int16_t>(ctx.viewFloor),
      .zoom = ctx.zoom,
      .anim_item_ms = ctx.animTicks ? ctx.animTicks->global_ms : 0,
      .anim_creature_ms = ctx.animTicks ? ctx.animTicks->creature_ms : 0,
      .map_mutation_epoch = ctx.mapMutationEpoch,
      .extract_cpu_segments = !gpu_ok,
  };

  const auto &res = AppLogic::WysiwygPreviewSilhouetteBuilder::updateCached(
      req, wysiwyg_cache_);
  outcome.alert_kind = res.alert_kind;
  if (!res.active) {
    return outcome;
  }

  const double now_sec =
      (ctx.nowSec >= 0.0)
          ? ctx.nowSec
          : (ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0);
  const Domain::Position fallback_origin{
      0, 0, static_cast<int16_t>(ctx.viewFloor)};

  // Pure 2.5D 2-pass order: unified Primary Gold (Slot 3a: Primary +
  // AutoBorderDelta) FIRST -> Alert Red (Slot 3c: Doomed / Erase / Invalid) LAST.
  if (res.has_primary) {
    const Core::HighlightContext primary_ctx =
        ctx.isPasteOrDrag ? Core::HighlightContext::PasteDragPreview
                          : Core::HighlightContext::BrushPreview;
    outcome.rendered_primary = submitSilhouetteLayer(
        ctx.drawList, camera, res.primary, fallback_origin, ctx.zoom, gpu_ok,
        silhouette_pipeline_, primary_texture_, primary_upload_tracker_,
        submission_queue_, ctx.highlightSettings, primary_ctx, now_sec, false);
  }

  if (res.has_alert && res.alert_kind != AppLogic::PreviewAlertKind::None) {
    outcome.rendered_alert = submitSilhouetteLayer(
        ctx.drawList, camera, res.alert, fallback_origin, ctx.zoom, gpu_ok,
        silhouette_pipeline_, alert_texture_, alert_upload_tracker_,
        submission_queue_, ctx.highlightSettings,
        resolveAlertContext(res.alert_kind), now_sec, false);
  }

  return outcome;
}

PreviewSilhouetteRenderOutcome
PreviewOverlaySilhouetteRenderer::render(const RenderContext &ctx) {
  PreviewSilhouetteRenderOutcome outcome{};
  if (!ctx.drawList || !ctx.highlightSettings ||
      ctx.highlightSettings->mode != Core::HighlightMode::Modern ||
      !(ctx.zoom > 0.0f) || !std::isfinite(ctx.zoom)) {
    if (cache_.has_key || wysiwyg_cache_.has_key ||
        active_stroke_cache_.has_key) {
      clearCache();
    }
    return outcome;
  }

  if (ctx.forcePerimeterLod) {
    if (cache_.has_key || wysiwyg_cache_.has_key ||
        active_stroke_cache_.has_key) {
      clearCache();
    }
    if (!ctx.tiles.empty() ||
        (ctx.resolvedParts != nullptr &&
         (ctx.resolvedParts->hasAnyPrimaryTarget ||
          ctx.resolvedParts->hasAnyAlertTarget))) {
      outcome.perimeter_lod_active = true;
    }
    return outcome;
  }

  if (wysiwyg_cache_.has_key || wysiwyg_cache_.result.active ||
      active_stroke_cache_.has_key || active_stroke_cache_.result.active) {
    wysiwyg_cache_.clear();
    active_stroke_cache_.clear();
    primary_upload_tracker_.reset();
    alert_upload_tracker_.reset();
  }

  populateEraseFootprintRects(ctx.tiles, ctx.anchorWorldPos, ctx.viewFloor,
                              erase_rects_scratch_);

  const bool has_resolved_targets =
      ctx.resolvedParts != nullptr &&
      (ctx.resolvedParts->hasAnyPrimaryTarget ||
       ctx.resolvedParts->hasAnyAlertTarget);
  if (!has_resolved_targets && erase_rects_scratch_.empty()) {
    if (cache_.has_key) {
      clearCache();
    }
    return outcome;
  }

  populatePartInputs(ctx.resolvedParts, parts_scratch_, solid_rects_scratch_);

  const PreviewCameraAdapter fallback_camera(
      ctx.viewFloor, ctx.cameraPos, ctx.viewportPos, ctx.viewportSize,
      ctx.zoom);
  const Domain::ICoordinateTransformer &camera =
      (ctx.camera != nullptr) ? *ctx.camera : fallback_camera;

  const Domain::Position origin{
      ctx.anchorWorldPos.x,
      ctx.anchorWorldPos.y,
      static_cast<int16_t>(ctx.viewFloor),
  };

  int32_t clip_min_x = 0, clip_min_y = 0;
  int32_t clip_max_x = 0, clip_max_y = 0;
  const bool has_clip = computeClipBucketRect(
      camera, origin, ctx.zoom, clip_min_x, clip_min_y, clip_max_x, clip_max_y);

  const bool gpu_ok = silhouette_pipeline_ != nullptr &&
                      submission_queue_ != nullptr &&
                      silhouette_pipeline_->ensureInitialized();

  const size_t primary_tile_count =
      ctx.resolvedParts ? ctx.resolvedParts->primaryTileCount : 0u;

  const AppLogic::PreviewSilhouetteRequest req{
      .origin = origin,
      .parts = parts_scratch_,
      .solid_rects = solid_rects_scratch_,
      .erase_footprint_rects = erase_rects_scratch_,
      .sprite_manager = ctx.spriteManager,
      .alpha_cache_override = nullptr,
      .zoom = ctx.zoom,
      .view_floor = ctx.viewFloor,
      .primary_tile_count = primary_tile_count,
      .provider_id = ctx.providerId,
      .content_revision = ctx.previewRevision,
      .parts_revision = resolveEffectivePartsRevision(ctx),
      .map_revision = ctx.mapRevision,
      .anchor_invariant_rigid = ctx.anchorInvariantRigid,
      .has_occluders = ctx.hasOccluders,
      .force_perimeter_lod = ctx.forcePerimeterLod,
      .has_viewport_clip_px = has_clip,
      .clip_min_x = clip_min_x,
      .clip_min_y = clip_min_y,
      .clip_max_x = clip_max_x,
      .clip_max_y = clip_max_y,
      .extract_cpu_segments = !gpu_ok,
      .build_hatch = false,
  };

  const auto &res = AppLogic::PreviewSilhouetteBuilder::updateCached(req, cache_);
  outcome.alert_kind = res.alert_kind;

  using Resolution = AppLogic::PreviewSilhouetteResult::Resolution;
  if (res.resolution == Resolution::PerimeterOnlyLod) {
    outcome.perimeter_lod_active = true;
    return outcome;
  }
  if (res.resolution != Resolution::SpriteSilhouette) {
    return outcome;
  }

  const double now_sec =
      (ctx.nowSec >= 0.0)
          ? ctx.nowSec
          : (ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0);

  // Layer 1 (Slot 3a): Primary Brush / Paste / Drag silhouette.
  {
    const Core::HighlightContext primary_ctx =
        ctx.isPasteOrDrag ? Core::HighlightContext::PasteDragPreview
                          : Core::HighlightContext::BrushPreview;
    outcome.rendered_primary = submitSilhouetteLayer(
        ctx.drawList, camera, res.primary, origin, ctx.zoom, gpu_ok,
        silhouette_pipeline_, primary_texture_, primary_upload_tracker_,
        submission_queue_, ctx.highlightSettings, primary_ctx, now_sec, false);
  }

  // Layer 2 (Slot 3c, lazy): Alert silhouette (Invalid / Doomed / Erase).
  if (res.alert_kind != AppLogic::PreviewAlertKind::None) {
    outcome.rendered_alert = submitSilhouetteLayer(
        ctx.drawList, camera, res.alert, origin, ctx.zoom, gpu_ok,
        silhouette_pipeline_, alert_texture_, alert_upload_tracker_,
        submission_queue_, ctx.highlightSettings,
        resolveAlertContext(res.alert_kind), now_sec, res.alert_needs_hatch);
  }

  return outcome;
}

} // namespace MapEditor::Presentation
