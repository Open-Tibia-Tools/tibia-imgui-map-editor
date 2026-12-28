#include "Presentation/Overlays/CommittedSelectionOverlay.h"

#include "Domain/ICoordinateTransformer.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace MapEditor::Presentation {
namespace {

[[nodiscard]] ImU32 ensureLodWashAlpha(ImU32 wash_color,
                                       float pulse_intensity) noexcept {
  const uint32_t current_a = (wash_color >> IM_COL32_A_SHIFT) & 0xFFu;
  const uint32_t min_lod_a = static_cast<uint32_t>(
      std::lround(30.0f + 14.0f * std::clamp(pulse_intensity, 0.0f, 1.0f)));
  const uint32_t final_a = std::max(current_a, min_lod_a);
  return (wash_color & ~(0xFFu << IM_COL32_A_SHIFT)) |
         (final_a << IM_COL32_A_SHIFT);
}

} // namespace

void CommittedSelectionOverlay::setSilhouettePipeline(
    Rendering::SilhouetteOverlayRenderer *pipeline,
    SilhouetteSubmissionQueue *queue) noexcept {
  silhouette_pipeline_ = pipeline;
  submission_queue_ = queue;
}

void CommittedSelectionOverlay::clearCache() noexcept {
  silhouette_cache_.clear();
  perimeter_cache_.clear();
  upload_tracker_.reset();
  mask_texture_.reset();
}

void CommittedSelectionOverlay::render(
    const CommittedSelectionRenderContext &ctx) {
  const bool modern_active =
      ctx.highlight_settings != nullptr &&
      ctx.highlight_settings->mode == Core::HighlightMode::Modern;
  const bool has_selection =
      ctx.selection_provider != nullptr && !ctx.selection_provider->isEmpty();

  if (!modern_active || !has_selection) {
    if (silhouette_cache_.has_key || perimeter_cache_.valid) {
      clearCache();
    }
    return;
  }

  if (!ctx.draw_list || !ctx.camera) {
    return;
  }

  const float zoom = ctx.camera->getZoom();
  if (!(zoom > 0.0f) || !std::isfinite(zoom)) {
    return;
  }

  const bool show_all_floors =
      ctx.view_settings ? ctx.view_settings->show_all_floors
                        : ctx.show_all_floors;
  const Core::FloorVisibilityMode vis_mode =
      ctx.view_settings ? ctx.view_settings->floor_visibility_mode
                        : ctx.floor_visibility_mode;
  const bool show_as_minimap =
      ctx.view_settings && ctx.view_settings->show_as_minimap;

  const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
  bool is_lod_mode = show_as_minimap;

  const bool can_build_sil = ctx.map != nullptr && ctx.client_data != nullptr &&
                             ctx.sprite_manager != nullptr;
  if (can_build_sil) {
    const glm::vec2 vp_pos = ctx.camera->getViewportPos();
    const glm::vec2 vp_size = ctx.camera->getViewportSize();
    const bool has_vp = (vp_size.x > 0.0f && vp_size.y > 0.0f);
    Domain::ViewportTileBounds vp_tiles{};
    if (has_vp) {
      const Domain::Position tl = ctx.camera->screenToTile(vp_pos);
      const Domain::Position br = ctx.camera->screenToTile(vp_pos + vp_size);
      vp_tiles.min_x = std::min(tl.x, br.x);
      vp_tiles.min_y = std::min(tl.y, br.y);
      vp_tiles.max_x = std::max(tl.x, br.x);
      vp_tiles.max_y = std::max(tl.y, br.y);
    }

    const bool gpu_ok = silhouette_pipeline_ != nullptr &&
                        submission_queue_ != nullptr &&
                        silhouette_pipeline_->ensureInitialized();

    const AppLogic::SelectionSilhouetteRequest req{
        .map = ctx.map,
        .selection_provider = ctx.selection_provider,
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .view_settings = ctx.view_settings,
        .brush_registry = ctx.brush_registry,
        .technical_items =
            ctx.technical_items ? ctx.technical_items : technical_items_,
        .active_floor = ctx.active_floor,
        .zoom = zoom,
        .viewport_tiles = vp_tiles,
        .has_viewport_bounds = has_vp,
        .camera_moving = ctx.is_camera_moving,
        .anim_item_ms = ctx.anim_ticks ? ctx.anim_ticks->global_ms : 0,
        .anim_creature_ms = ctx.anim_ticks ? ctx.anim_ticks->creature_ms : 0,
        .map_mutation_epoch = ctx.map_mutation_epoch,
        .extract_cpu_segments = !gpu_ok,
        .build_hatch = !gpu_ok,
    };

    const auto &sil =
        AppLogic::SelectionSilhouetteBuilder::updateCached(req,
                                                           silhouette_cache_);
    using Resolution = AppLogic::SelectionSilhouetteResult::Resolution;

    if (sil.resolution == Resolution::PerimeterAndWashLod) {
      is_lod_mode = true;
    } else if (sil.resolution == Resolution::SpriteSilhouette) {
      const HighlightOverlayVisuals visuals = resolveHighlightVisuals(
          ctx.highlight_settings, Core::HighlightContext::CommittedSelection,
          zoom, now, sil.is_xray_fallback);
      (void)submitOrDrawSilhouetteLayer(SilhouetteLayerRenderInput{
          .draw_list = ctx.draw_list,
          .camera = ctx.camera,
          .mask = &sil.mask,
          .contour_segments = sil.contour_segments,
          .hatch_segments = sil.hatch_segments,
          .fallback_origin = sil.mask.origin,
          .zoom = zoom,
          .gpu_ok = gpu_ok,
          .pipeline = silhouette_pipeline_,
          .mask_texture = &mask_texture_,
          .tracker = &upload_tracker_,
          .queue = submission_queue_,
          .style = makeSilhouetteOverlayStyle(visuals, sil.is_xray_fallback),
      });
    }
  } else {
    is_lod_mode = true;
  }

  // Only draw tile-grid perimeter + wash when in Tier-3 LOD / minimap (no GPU
  // sprite silhouette), styled solid to match the crisp Modern contour.
  if (!is_lod_mode) {
    return;
  }

  updateSelectionPerimeterCache(perimeter_cache_, *ctx.selection_provider,
                                ctx.active_floor, show_all_floors, vis_mode,
                                *ctx.camera);

  const HighlightOverlayVisuals lod_visuals = resolveHighlightVisuals(
      ctx.highlight_settings, Core::HighlightContext::CommittedSelection, zoom,
      now, false);

  if (!perimeter_cache_.tile_spans.empty()) {
    const ImU32 lod_wash =
        ensureLodWashAlpha(lod_visuals.wash_color, lod_visuals.pulse_intensity);
    drawAreaTileSpans(ctx.draw_list, *ctx.camera, perimeter_cache_.tile_spans,
                      ctx.active_floor, lod_wash);
  }

  if (!perimeter_cache_.segments.empty()) {
    const OuterPerimeterDrawStyle lod_perim_style{
        .core_color = lod_visuals.outline_color,
        .halo_color = lod_visuals.halo_color,
        .core_width_px = lod_visuals.core_width_px,
        .halo_width_px = lod_visuals.halo_width_px,
        .outset_px = 0.0f,
        .non_active_floor_alpha = 0.55f,
    };
    drawOutsetPerimeterSegments(ctx.draw_list, *ctx.camera,
                                perimeter_cache_.segments, ctx.active_floor,
                                lod_perim_style);
  }
}

} // namespace MapEditor::Presentation
