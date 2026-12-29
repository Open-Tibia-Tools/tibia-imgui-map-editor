#include "Presentation/Overlays/PreviewTileMaskRenderer.h"

#include "Domain/ChunkedMap.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Rendering/Overlays/TileMaskOverlayRenderer.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/Preview/ActiveStrokeDiffTracker.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace MapEditor::Presentation {

namespace {

[[nodiscard]] glm::ivec4
resolveMapBoundsTiles(const Domain::ChunkedMap *map,
                      bool use_map_bounds) noexcept {
  return (use_map_bounds && map && map->getWidth() > 0 && map->getHeight() > 0)
             ? glm::ivec4{0, 0, map->getWidth(), map->getHeight()}
             : glm::ivec4{0, 0, 0, 0};
}

[[nodiscard]] ImU32 unpackZoneRgb(uint32_t argb, uint32_t alpha) noexcept {
  return IM_COL32((argb >> 16) & 0xFFu, (argb >> 8) & 0xFFu, argb & 0xFFu,
                  alpha);
}

[[nodiscard]] ImU32 scaleImU32Alpha(ImU32 col, float factor) noexcept {
  const uint32_t a = (col >> IM_COL32_A_SHIFT) & 0xFFu;
  const uint32_t scaled = static_cast<uint32_t>(
      std::clamp(std::lround(static_cast<float>(a) * factor), 0L, 255L));
  return (col & ~IM_COL32_A_MASK) | (scaled << IM_COL32_A_SHIFT);
}

[[nodiscard]] TileMaskOverlayStyle buildFootprintTileMaskStyle(
    const PreviewTileMaskRenderer::FootprintMaskRenderContext &ctx,
    bool force_invalid) noexcept {
  const auto &fp = *ctx.footprint;
  const bool is_modern =
      ctx.highlightSettings != nullptr &&
      ctx.highlightSettings->mode == Core::HighlightMode::Modern;
  const bool is_invalid = force_invalid || fp.is_invalid;
  const bool is_destructive = !is_invalid && fp.is_destructive;

  if (is_modern) {
    const Core::HighlightContext hl_ctx =
        is_invalid
            ? Core::HighlightContext::InvalidPreview
            : (is_destructive
                   ? Core::HighlightContext::DestructivePreview
                   : (ctx.isPasteOrDrag
                          ? Core::HighlightContext::PasteDragPreview
                          : Core::HighlightContext::BrushPreview));
    const HighlightOverlayVisuals vis =
        resolveHighlightVisuals(ctx.highlightSettings, hl_ctx, ctx.zoom);
    TileMaskOverlayStyle style = makeTileMaskOverlayStyle(vis, false, 0.0f);
    if (!is_invalid && !is_destructive && fp.zone_color != 0u) {
      const uint32_t core_a = static_cast<uint32_t>(
          std::clamp(225.0f + 25.0f * vis.pulse_intensity, 0.0f, 255.0f));
      style.outline_color = unpackZoneRgb(fp.zone_color, core_a);
      style.wash_color = unpackZoneRgb(
          fp.zone_color,
          std::max<uint32_t>((fp.zone_color >> 24) & 0xFFu, 0x4Cu));
      style.core_width_px = vis.perimeter_core_width_px;
      style.halo_width_px = vis.perimeter_halo_width_px;
    }
    if (ctx.subtleEraseCursor) {
      style.outline_color = scaleImU32Alpha(vis.outline_color, 0.62f);
      style.halo_color = scaleImU32Alpha(vis.halo_color, 0.55f);
      style.wash_color = 0u;
    } else if (ctx.suppressWash && !is_invalid && fp.zone_color == 0u) {
      style.wash_color = 0u;
    }
    return style;
  }

  TileMaskOverlayStyle style{};
  style.halo_width_px = 0.0f;
  style.core_width_px = std::max(1.5f, ctx.zoom * 1.5f);
  if (is_invalid) {
    style.outline_color = IM_COL32(255, 64, 64, 220);
    style.wash_color = ctx.suppressWash ? 0u : IM_COL32(255, 48, 48, 110);
  } else if (is_destructive) {
    style.outline_color = IM_COL32(255, 80, 70, 220);
    style.wash_color = ctx.suppressWash ? 0u : IM_COL32(255, 64, 64, 80);
  } else if (fp.zone_color != 0u) {
    style.outline_color = unpackZoneRgb(fp.zone_color, 220u);
    style.wash_color = unpackZoneRgb(
        fp.zone_color,
        std::max<uint32_t>((fp.zone_color >> 24) & 0xFFu, 0x4Cu));
  } else {
    style.outline_color =
        (ctx.classicTintColor & ~IM_COL32_A_MASK) | (220u << IM_COL32_A_SHIFT);
    style.wash_color = ctx.suppressWash
                           ? 0u
                           : ((ctx.classicTintColor & ~IM_COL32_A_MASK) |
                              (84u << IM_COL32_A_SHIFT));
  }
  return style;
}

} // namespace

void PreviewTileMaskRenderer::setPipeline(
    Rendering::TileMaskOverlayRenderer *pipeline,
    TileMaskSubmissionQueue *queue) noexcept {
  tile_mask_pipeline_ = pipeline;
  tile_mask_queue_ = queue;
}

bool PreviewTileMaskRenderer::isReady() const noexcept {
  return tile_mask_pipeline_ != nullptr && tile_mask_queue_ != nullptr &&
         tile_mask_pipeline_->isInitialized();
}

void PreviewTileMaskRenderer::shutdownGpu() noexcept {
  hover_primary_mask_buf_.shutdown();
  hover_invalid_mask_buf_.shutdown();
  active_stroke_mask_buf_.shutdown();
}

bool PreviewTileMaskRenderer::renderFootprintMask(
    const FootprintMaskRenderContext &ctx) {
  if (!ctx.drawList || !ctx.footprint || !isReady() || !(ctx.zoom > 0.0f) ||
      !std::isfinite(ctx.zoom)) {
    return false;
  }
  const auto &fp = *ctx.footprint;
  const bool has_primary = fp.mask != nullptr && !fp.mask->empty();
  const bool has_invalid =
      fp.invalid_mask != nullptr && !fp.invalid_mask->empty();
  if (!has_primary && !has_invalid) {
    return false;
  }

  const PreviewCameraAdapter camera(ctx.viewFloor, ctx.cameraPos,
                                    ctx.viewportPos, ctx.viewportSize,
                                    ctx.zoom);
  const auto floor_range = Rendering::FloorIterator::calculateRangeWithToggle(
      ctx.viewFloor, ctx.showAllFloors, ctx.floorVisibilityMode);
  TileMaskOverlaySubmitInput in{
      .draw_list = ctx.drawList,
      .camera = &camera,
      .origin = fp.origin,
      .is_world_space = fp.is_world_space,
      .active_floor = static_cast<int16_t>(ctx.viewFloor),
      .visible_start_z = static_cast<int16_t>(floor_range.start_z),
      .visible_end_z = static_cast<int16_t>(floor_range.end_z),
      .map_bounds_tiles = resolveMapBoundsTiles(ctx.map, fp.use_map_bounds),
      .pipeline = tile_mask_pipeline_,
      .queue = tile_mask_queue_,
      .frame_ctx = ctx.gpuFrameContext,
  };
  bool submitted = false;
  if (has_primary) {
    in.mask = fp.mask;
    in.gpu_buffer = &hover_primary_mask_buf_;
    in.style = buildFootprintTileMaskStyle(ctx, false);
    submitted |= submitTileMaskOverlay(in);
  }
  if (has_invalid) {
    in.mask = fp.invalid_mask;
    in.gpu_buffer = &hover_invalid_mask_buf_;
    in.style = buildFootprintTileMaskStyle(ctx, true);
    submitted |= submitTileMaskOverlay(in);
  }
  return submitted;
}

bool PreviewTileMaskRenderer::renderActiveStrokeTileMask(
    const ActiveStrokeTileMaskContext &ctx) {
  if (!ctx.drawList || !ctx.strokeTracker || !ctx.strokeTracker->hasChanges() ||
      !isReady() || !(ctx.zoom > 0.0f) || !std::isfinite(ctx.zoom)) {
    return false;
  }
  const PreviewCameraAdapter camera(ctx.viewFloor, ctx.cameraPos,
                                    ctx.viewportPos, ctx.viewportSize,
                                    ctx.zoom);
  const auto floor_range = Rendering::FloorIterator::calculateRangeWithToggle(
      ctx.viewFloor, ctx.showAllFloors, ctx.floorVisibilityMode);
  const bool destructive =
      ctx.strokeTracker->isEraseStroke() ||
      (!ctx.strokeTracker->hasAnyPrimary() && ctx.strokeTracker->hasAnyAlert());
  const HighlightOverlayVisuals vis = resolveHighlightVisuals(
      ctx.highlightSettings,
      destructive ? Core::HighlightContext::DestructivePreview
                  : Core::HighlightContext::BrushPreview,
      ctx.zoom);
  return submitTileMaskOverlay(TileMaskOverlaySubmitInput{
      .draw_list = ctx.drawList,
      .camera = &camera,
      .mask = &ctx.strokeTracker->getTouchedMask(),
      .origin = Domain::Position{0, 0, 0},
      .is_world_space = true,
      .active_floor = static_cast<int16_t>(ctx.viewFloor),
      .visible_start_z = static_cast<int16_t>(floor_range.start_z),
      .visible_end_z = static_cast<int16_t>(floor_range.end_z),
      .map_bounds_tiles = resolveMapBoundsTiles(ctx.map, true),
      .pipeline = tile_mask_pipeline_,
      .gpu_buffer = &active_stroke_mask_buf_,
      .queue = tile_mask_queue_,
      .style = makeTileMaskOverlayStyle(vis, false, 0.0f),
      .frame_ctx = ctx.gpuFrameContext,
  });
}

} // namespace MapEditor::Presentation
