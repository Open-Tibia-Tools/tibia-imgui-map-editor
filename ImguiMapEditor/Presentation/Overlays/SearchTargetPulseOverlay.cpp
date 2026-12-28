#include "Presentation/Overlays/SearchTargetPulseOverlay.h"

#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Search/SearchSessionState.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Services/ViewSettings.h"
#include "Utils/HighlightPalette.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace MapEditor::Presentation {

namespace {

constexpr float kFarZoomBeaconThresholdPx = 10.0f;

void drawFarZoomBeacon(ImDrawList *draw_list, const glm::vec2 &center,
                       const glm::vec2 &vp_pos, const glm::vec2 &vp_size,
                       const HighlightOverlayVisuals &visuals) {
  const float radius = 7.0f + 2.5f * visuals.pulse_intensity;
  if (center.x + radius < vp_pos.x || center.x - radius > vp_pos.x + vp_size.x ||
      center.y + radius < vp_pos.y || center.y - radius > vp_pos.y + vp_size.y) {
    return;
  }
  const ImVec2 c(center.x, center.y);
  draw_list->AddCircle(c, radius, visuals.halo_color, 24,
                       visuals.halo_width_px * 0.85f);
  draw_list->AddCircle(c, radius, visuals.outline_color, 24,
                       visuals.core_width_px * 0.85f);
}

void drawSearchCornerReticle(ImDrawList *draw_list, const glm::vec2 &b0,
                             const glm::vec2 &b1, const glm::vec2 &vp_pos,
                             const glm::vec2 &vp_size,
                             const HighlightOverlayVisuals &visuals) {
  const float bw = b1.x - b0.x;
  const float bh = b1.y - b0.y;
  if (bw <= 0.0f || bh <= 0.0f) {
    return;
  }
  const float pad = 4.0f + 1.5f * visuals.pulse_intensity;
  const float x0 = std::floor(b0.x - pad) + 0.5f;
  const float y0 = std::floor(b0.y - pad) + 0.5f;
  const float x1 = std::floor(b1.x + pad) + 0.5f;
  const float y1 = std::floor(b1.y + pad) + 0.5f;
  const float margin = visuals.halo_width_px + 2.0f;
  if (x1 + margin < vp_pos.x || x0 - margin > vp_pos.x + vp_size.x ||
      y1 + margin < vp_pos.y || y0 - margin > vp_pos.y + vp_size.y) {
    return;
  }

  const float arm = std::clamp(std::min(bw, bh) * 0.28f, 5.0f, 11.0f);
  const float halo_w = std::clamp(visuals.halo_width_px * 0.90f, 2.4f, 4.4f);
  const float core_w = std::clamp(visuals.core_width_px * 0.90f, 1.3f, 2.4f);

  const std::array<std::array<ImVec2, 3>, 4> corners = {{
      {ImVec2(x0, y0 + arm), ImVec2(x0, y0), ImVec2(x0 + arm, y0)},
      {ImVec2(x1 - arm, y0), ImVec2(x1, y0), ImVec2(x1, y0 + arm)},
      {ImVec2(x1, y1 - arm), ImVec2(x1, y1), ImVec2(x1 - arm, y1)},
      {ImVec2(x0 + arm, y1), ImVec2(x0, y1), ImVec2(x0, y1 - arm)},
  }};

  for (const auto &pts : corners) {
    draw_list->AddPolyline(pts.data(), 3, visuals.halo_color, halo_w,
                           ImDrawFlags_None);
  }
  for (const auto &pts : corners) {
    draw_list->AddPolyline(pts.data(), 3, visuals.outline_color, core_w,
                           ImDrawFlags_None);
  }
}

void drawFallbackTileBorder(ImDrawList *draw_list,
                            const Domain::ICoordinateTransformer &camera,
                            const Domain::Position &pos, float zoom,
                            const HighlightOverlayVisuals &visuals) {
  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  const glm::vec2 s0 = camera.tileToScreen(pos);
  const glm::vec2 s1 = s0 + glm::vec2(tile_px, tile_px);

  const float pad = visuals.halo_width_px + 12.0f;
  if (s1.x + pad < vp_pos.x || s0.x - pad > vp_pos.x + vp_size.x ||
      s1.y + pad < vp_pos.y || s0.y - pad > vp_pos.y + vp_size.y) {
    return;
  }

  // Crisp square tile border (rounding == 0.0f) matches Tibia's tile grid and
  // avoids Dear ImGui 1.93.1 _AddRectTinyRounding geometry corruption when
  // stroke thickness approaches corner rounding.
  const ImVec2 p0(s0.x, s0.y);
  const ImVec2 p1(s1.x, s1.y);
  draw_list->AddRectFilled(p0, p1, visuals.wash_color, 0.0f);
  draw_list->AddRect(p0, p1, visuals.halo_color, 0.0f, visuals.halo_width_px,
                     ImDrawFlags_None);
  draw_list->AddRect(p0, p1, visuals.outline_color, 0.0f, visuals.core_width_px,
                     ImDrawFlags_None);

  if (tile_px < kFarZoomBeaconThresholdPx) {
    drawFarZoomBeacon(draw_list, (s0 + s1) * 0.5f, vp_pos, vp_size, visuals);
  } else if (visuals.needs_search_reticle) {
    drawSearchCornerReticle(draw_list, s0, s1, vp_pos, vp_size, visuals);
  }
}

} // namespace

float SearchTargetPulseOverlay::computePulseIntensity(
    float elapsed_sec) noexcept {
  return MapEditor::Utils::computeHighlightPulseIntensity(
      Core::HighlightMode::Classic, Core::HighlightContext::SearchTarget, true,
      elapsed_sec);
}

void SearchTargetPulseOverlay::setSilhouettePipeline(
    Rendering::SilhouetteOverlayRenderer *pipeline,
    SilhouetteSubmissionQueue *queue) noexcept {
  silhouette_pipeline_ = pipeline;
  submission_queue_ = queue;
}

void SearchTargetPulseOverlay::clearCache() noexcept {
  silhouette_cache_.clear();
  upload_tracker_.reset();
  last_pulse_epoch_ = 0;
}

void SearchTargetPulseOverlay::render(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Domain::ChunkedMap *map,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager, int16_t floor,
    uint64_t map_mutation_epoch,
    const Domain::Search::SearchCanvasPulseTarget *pulse_target,
    const Services::ViewSettings *view_settings,
    const Brushes::BrushRegistry *brush_registry,
    const Rendering::AnimationTicks *anim_ticks,
    const Core::HighlightSettings *highlight_settings) {
  if (!pulse_target || !pulse_target->active) {
    if (silhouette_cache_.has_key || last_pulse_epoch_ != 0) {
      clearCache();
    }
    return;
  }
  if (!draw_list || !map || !client_data || !sprite_manager ||
      pulse_target->position.z != floor) {
    return;
  }
  if (view_settings && view_settings->show_as_minimap) {
    return;
  }

  const float zoom = camera.getZoom();
  if (!(zoom > 0.0f)) {
    return;
  }

  const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
  if (pulse_target->epoch != last_pulse_epoch_) {
    last_pulse_epoch_ = pulse_target->epoch;
    pulse_start_time_ = now;
  }
  const float elapsed =
      static_cast<float>(std::max(0.0, now - pulse_start_time_));

  const bool gpu_ok = silhouette_pipeline_ != nullptr &&
                      submission_queue_ != nullptr &&
                      silhouette_pipeline_->ensureInitialized();
  const AppLogic::SearchTargetSilhouetteRequest req{
      .map = map,
      .client_data = client_data,
      .sprite_manager = sprite_manager,
      .view_settings = view_settings,
      .brush_registry = brush_registry,
      .target =
          AppLogic::SearchTargetSpec{
              .position = pulse_target->position,
              .entity_instance_id = pulse_target->entity_instance_id,
              .item_id = pulse_target->item_id,
              .is_creature = (pulse_target->kind ==
                              Domain::Search::SearchResultKind::Creature),
              .epoch = pulse_target->epoch,
          },
      .active_floor = floor,
      .zoom = zoom,
      .anim_item_ms = anim_ticks ? anim_ticks->global_ms : 0,
      .anim_creature_ms = anim_ticks ? anim_ticks->creature_ms : 0,
      .map_mutation_epoch = map_mutation_epoch,
      .extract_cpu_segments = !gpu_ok,
      .build_hatch = false,
  };

  const auto &sil =
      AppLogic::SearchTargetSilhouetteBuilder::updateCached(req,
                                                            silhouette_cache_);
  using Resolution = AppLogic::SearchTargetSilhouetteResult::Resolution;
  if (sil.resolution == Resolution::None) {
    return;
  }

  const HighlightOverlayVisuals visuals = resolveHighlightVisuals(
      highlight_settings, Core::HighlightContext::SearchTarget, zoom, now,
      sil.is_xray_fallback, elapsed);

  if (sil.resolution == Resolution::FallbackTileOutline) {
    drawFallbackTileBorder(draw_list, camera, pulse_target->position, zoom,
                           visuals);
    return;
  }

  (void)submitOrDrawSilhouetteLayer(SilhouetteLayerRenderInput{
      .draw_list = draw_list,
      .camera = &camera,
      .mask = &sil.mask,
      .contour_segments = sil.contour_segments,
      .hatch_segments = sil.hatch_segments,
      .fallback_origin = pulse_target->position,
      .zoom = zoom,
      .gpu_ok = gpu_ok,
      .pipeline = silhouette_pipeline_,
      .mask_texture = &mask_texture_,
      .tracker = &upload_tracker_,
      .queue = submission_queue_,
      .style = makeSilhouetteOverlayStyle(visuals, sil.is_xray_fallback),
  });

  if (sil.mask.isValid()) {
    const glm::vec2 origin = camera.tileToScreen(sil.mask.origin);
    const glm::vec2 b0 = origin + sil.mask.min_local_px * zoom;
    const glm::vec2 b1 = origin + sil.mask.max_local_px * zoom;
    const float bw = b1.x - b0.x;
    const float bh = b1.y - b0.y;
    if (std::max(bw, bh) < kFarZoomBeaconThresholdPx) {
      drawFarZoomBeacon(draw_list, (b0 + b1) * 0.5f, camera.getViewportPos(),
                        camera.getViewportSize(), visuals);
    } else if (visuals.needs_search_reticle) {
      drawSearchCornerReticle(draw_list, b0, b1, camera.getViewportPos(),
                              camera.getViewportSize(), visuals);
    }
  }
}

} // namespace MapEditor::Presentation
