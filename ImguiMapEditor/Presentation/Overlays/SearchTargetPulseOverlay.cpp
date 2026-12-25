#include "Presentation/Overlays/SearchTargetPulseOverlay.h"

#include "Application/Selection/SpriteContourBuilder.h"
#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Search/SearchSessionState.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace MapEditor::Presentation {

namespace {

constexpr float kPulseAngularSpeed = 5.5f;
constexpr float kPi = 3.1415926535897932f;
constexpr float kHalfPi = 1.5707963267948966f;
constexpr float kFarZoomBeaconThresholdPx = 10.0f;
constexpr int kSearchPulseMaxSearchRadius = 8;

struct PulseStyleColors {
  ImU32 outline_color = 0;
  ImU32 halo_color = 0;
  ImU32 wash_color = 0;
  ImU32 hatch_color = 0;
  float halo_width_px = 3.0f;
  float core_width_px = 1.8f;
  float hatch_width_px = 1.0f;
};

[[nodiscard]] uint8_t toByte(float v) noexcept {
  return static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
}

[[nodiscard]] PulseStyleColors computePulseStyle(float zoom, float pulse_t,
                                                 bool is_xray) noexcept {
  PulseStyleColors s;
  s.halo_width_px = std::clamp(2.4f + zoom * 1.4f, 2.4f, 4.4f) + 1.4f * pulse_t;
  s.core_width_px = std::clamp(1.2f + zoom * 0.7f, 1.3f, 2.4f) + 0.8f * pulse_t;
  s.halo_color = IM_COL32(10, 12, 16, toByte(195.0f + 45.0f * pulse_t));
  s.outline_color =
      IM_COL32(255, toByte(196.0f + 48.0f * pulse_t),
               toByte(68.0f + 88.0f * pulse_t), toByte(232.0f + 23.0f * pulse_t));
  const float wash_a =
      is_xray ? (36.0f + 46.0f * pulse_t) : (12.0f + 40.0f * pulse_t);
  s.wash_color = IM_COL32(255, 212, 64, toByte(wash_a));
  s.hatch_color =
      is_xray ? IM_COL32(255, 200, 64, toByte(72.0f + 48.0f * pulse_t)) : 0u;
  s.hatch_width_px = std::clamp(zoom * 1.0f, 1.0f, 2.5f);
  return s;
}

void drawFarZoomBeacon(ImDrawList *draw_list, const glm::vec2 &center,
                       const glm::vec2 &vp_pos, const glm::vec2 &vp_size,
                       const PulseStyleColors &style, float pulse_t) {
  const float radius = 7.0f + 2.5f * pulse_t;
  if (center.x + radius < vp_pos.x || center.x - radius > vp_pos.x + vp_size.x ||
      center.y + radius < vp_pos.y || center.y - radius > vp_pos.y + vp_size.y) {
    return;
  }
  const ImVec2 c(center.x, center.y);
  draw_list->AddCircle(c, radius, style.halo_color, 24,
                       style.halo_width_px * 0.85f);
  draw_list->AddCircle(c, radius, style.outline_color, 24,
                       style.core_width_px * 0.85f);
}

void drawCpuSegments(
    ImDrawList *draw_list, const glm::vec2 &origin, float zoom,
    const std::vector<Services::Selection::ContourSegment> &segs, ImU32 color,
    float thickness, bool snap_round, float vp_x0, float vp_y0, float vp_x1,
    float vp_y1) {
  for (const auto &seg : segs) {
    const float x0 = origin.x + seg.x0 * zoom;
    const float y0 = origin.y + seg.y0 * zoom;
    const float x1 = origin.x + seg.x1 * zoom;
    const float y1 = origin.y + seg.y1 * zoom;
    if (std::max(x0, x1) < vp_x0 || std::min(x0, x1) > vp_x1 ||
        std::max(y0, y1) < vp_y0 || std::min(y0, y1) > vp_y1) {
      continue;
    }
    draw_list->AddLine(
        snap_round ? ImVec2(std::round(x0), std::round(y0)) : ImVec2(x0, y0),
        snap_round ? ImVec2(std::round(x1), std::round(y1)) : ImVec2(x1, y1),
        color, thickness);
  }
}

void drawFallbackTileBorder(ImDrawList *draw_list,
                            const Domain::ICoordinateTransformer &camera,
                            const Domain::Position &pos, float zoom,
                            const PulseStyleColors &style, float pulse_t) {
  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  const glm::vec2 s0 = camera.tileToScreen(pos);
  const glm::vec2 s1 = s0 + glm::vec2(tile_px, tile_px);

  const float pad = style.halo_width_px;
  if (s1.x + pad < vp_pos.x || s0.x - pad > vp_pos.x + vp_size.x ||
      s1.y + pad < vp_pos.y || s0.y - pad > vp_pos.y + vp_size.y) {
    return;
  }

  // Crisp square tile border (rounding == 0.0f) matches Tibia's tile grid and
  // avoids Dear ImGui 1.93.1 _AddRectTinyRounding geometry corruption when
  // stroke thickness approaches corner rounding.
  const ImVec2 p0(s0.x, s0.y);
  const ImVec2 p1(s1.x, s1.y);
  draw_list->AddRectFilled(p0, p1, style.wash_color, 0.0f);
  draw_list->AddRect(p0, p1, style.halo_color, 0.0f, style.halo_width_px,
                     ImDrawFlags_None);
  draw_list->AddRect(p0, p1, style.outline_color, 0.0f, style.core_width_px,
                     ImDrawFlags_None);

  if (tile_px < kFarZoomBeaconThresholdPx) {
    drawFarZoomBeacon(draw_list, (s0 + s1) * 0.5f, vp_pos, vp_size, style,
                      pulse_t);
  }
}

} // namespace

float SearchTargetPulseOverlay::computePulseIntensity(
    float elapsed_sec) noexcept {
  if (!(elapsed_sec >= 0.0f)) {
    return 1.0f;
  }
  const float settle_end = kActivePulseDurationSec + kSettleDurationSec;
  if (elapsed_sec >= settle_end) {
    return 0.0f;
  }
  const float wave =
      0.5f + 0.5f * std::sin(elapsed_sec * kPulseAngularSpeed + kHalfPi);
  if (elapsed_sec <= kActivePulseDurationSec) {
    return wave;
  }
  const float fade_u =
      (elapsed_sec - kActivePulseDurationSec) / kSettleDurationSec;
  const float envelope = 0.5f * (1.0f + std::cos(kPi * fade_u));
  return wave * envelope;
}

void SearchTargetPulseOverlay::setShaderDirectory(
    std::filesystem::path shader_directory) {
  silhouette_renderer_.setShaderDirectory(std::move(shader_directory));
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
    const Rendering::AnimationTicks *anim_ticks) {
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

  const double now = ImGui::GetTime();
  if (pulse_target->epoch != last_pulse_epoch_) {
    last_pulse_epoch_ = pulse_target->epoch;
    pulse_start_time_ = now;
  }
  const float elapsed =
      static_cast<float>(std::max(0.0, now - pulse_start_time_));
  const float pulse_t = computePulseIntensity(elapsed);

  const bool gpu_ok = silhouette_renderer_.ensureInitialized();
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

  const PulseStyleColors style =
      computePulseStyle(zoom, pulse_t, sil.is_xray_fallback);

  if (sil.resolution == Resolution::FallbackTileOutline) {
    drawFallbackTileBorder(draw_list, camera, pulse_target->position, zoom,
                           style, pulse_t);
    return;
  }

  if (gpu_ok && sil.mask.isValid()) {
    const SilhouetteOverlayStyle gpu_style{
        .outline_color = style.outline_color,
        .halo_color = style.halo_color,
        .hatch_color = style.hatch_color,
        .wash_color = style.wash_color,
        .halo_width_px = style.halo_width_px,
        .core_width_px = style.core_width_px,
        .hatch_width_px = style.hatch_width_px,
        .hatch_period_world_px = static_cast<float>(
            AppLogic::SpriteContourBuilder::computeHatchPeriodPx(zoom)),
        .max_search_radius = kSearchPulseMaxSearchRadius,
    };
    (void)submitUnifiedSilhouetteMask(draw_list, camera, sil.mask,
                                      silhouette_renderer_, upload_tracker_,
                                      cb_payload_, gpu_style);
  } else if (!sil.contour_segments.empty()) {
    const glm::vec2 vp_pos = camera.getViewportPos();
    const glm::vec2 vp_size = camera.getViewportSize();
    const float vp_x1 = vp_pos.x + vp_size.x;
    const float vp_y1 = vp_pos.y + vp_size.y;
    const glm::vec2 origin = camera.tileToScreen(
        sil.mask.isValid() ? sil.mask.origin : pulse_target->position);
    const bool snap_round = (zoom >= 0.75f);

    if (sil.is_xray_fallback && style.hatch_color != 0 &&
        !sil.hatch_segments.empty()) {
      drawCpuSegments(draw_list, origin, zoom, sil.hatch_segments,
                      style.hatch_color, style.hatch_width_px, false, vp_pos.x,
                      vp_pos.y, vp_x1, vp_y1);
    }
    drawCpuSegments(draw_list, origin, zoom, sil.contour_segments,
                    style.halo_color, style.halo_width_px, snap_round, vp_pos.x,
                    vp_pos.y, vp_x1, vp_y1);
    drawCpuSegments(draw_list, origin, zoom, sil.contour_segments,
                    style.outline_color, style.core_width_px, snap_round,
                    vp_pos.x, vp_pos.y, vp_x1, vp_y1);
  }

  if (sil.mask.isValid()) {
    const float bw = (sil.mask.max_local_px.x - sil.mask.min_local_px.x) * zoom;
    const float bh = (sil.mask.max_local_px.y - sil.mask.min_local_px.y) * zoom;
    if (std::max(bw, bh) < kFarZoomBeaconThresholdPx) {
      const glm::vec2 origin = camera.tileToScreen(sil.mask.origin);
      const glm::vec2 center =
          origin +
          (sil.mask.min_local_px + sil.mask.max_local_px) * (0.5f * zoom);
      drawFarZoomBeacon(draw_list, center, camera.getViewportPos(),
                        camera.getViewportSize(), style, pulse_t);
    }
  }
}

} // namespace MapEditor::Presentation
