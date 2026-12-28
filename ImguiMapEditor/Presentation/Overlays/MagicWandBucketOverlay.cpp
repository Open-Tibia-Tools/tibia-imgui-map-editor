#include "Presentation/Overlays/MagicWandBucketOverlay.h"

#include "Application/Selection/SpriteContourBuilder.h"
#include "Core/Config.h"
#include "Presentation/Overlays/GridSpanEdgeUtils.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Presentation/Overlays/SelectionGestureOverlay.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace MapEditor::Presentation {

namespace {

[[nodiscard]] uint64_t packTileZXY(int16_t z, int32_t x, int32_t y) noexcept {
  return (static_cast<uint64_t>(static_cast<uint16_t>(z)) << 48) |
         (static_cast<uint64_t>(static_cast<uint32_t>(x) & 0xFFFFFFu) << 24) |
         static_cast<uint64_t>(static_cast<uint32_t>(y) & 0xFFFFFFu);
}

void renderSilhouettePreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::MagicWandPreview &preview, float zoom,
    const glm::vec2 &vp_pos, const glm::vec2 &vp_size,
    const SilhouetteOverlayStyle &style, bool snap_round) {
  const float vp_max_x = vp_pos.x + vp_size.x;
  const float vp_max_y = vp_pos.y + vp_size.y;
  auto isVisible = [&](const Services::Selection::MagicWandEntitySilhouette &sil,
                       const glm::vec2 &origin) noexcept {
    const float sx0 = origin.x + sil.min_local_px.x * zoom;
    const float sy0 = origin.y + sil.min_local_px.y * zoom;
    const float sx1 = origin.x + sil.max_local_px.x * zoom;
    const float sy1 = origin.y + sil.max_local_px.y * zoom;
    return sx1 >= vp_pos.x && sx0 <= vp_max_x && sy1 >= vp_pos.y &&
           sy0 <= vp_max_y;
  };
  if (style.hatch_color != 0u) {
    for (const auto &sil : preview.silhouettes) {
      if (sil.hatch_segments.empty()) continue;
      const glm::vec2 origin = camera.tileToScreen(sil.pos);
      if (!isVisible(sil, origin)) continue;
      drawCpuSilhouetteSegments(draw_list, origin, zoom, sil.hatch_segments,
                                style.hatch_color, style.hatch_width_px, false,
                                vp_pos, vp_size);
    }
  }
  for (const auto &sil : preview.silhouettes) {
    if (sil.contour_segments.empty()) continue;
    const glm::vec2 origin = camera.tileToScreen(sil.pos);
    if (!isVisible(sil, origin)) continue;
    drawCpuSilhouetteSegments(draw_list, origin, zoom, sil.contour_segments,
                              style.halo_color, style.halo_width_px, snap_round,
                              vp_pos, vp_size);
  }
  for (const auto &sil : preview.silhouettes) {
    if (sil.contour_segments.empty()) continue;
    const glm::vec2 origin = camera.tileToScreen(sil.pos);
    if (!isVisible(sil, origin)) continue;
    drawCpuSilhouetteSegments(draw_list, origin, zoom, sil.contour_segments,
                              style.outline_color, style.core_width_px,
                              snap_round, vp_pos, vp_size);
  }
}

[[nodiscard]] Core::HighlightContext
bucketContextForKind(Services::Map::Fill::BucketVisualKind kind) noexcept {
  switch (kind) {
  case Services::Map::Fill::BucketVisualKind::EraseFill:
    return Core::HighlightContext::DestructivePreview;
  case Services::Map::Fill::BucketVisualKind::BorderSwap:
    return Core::HighlightContext::BucketSwapPreview;
  case Services::Map::Fill::BucketVisualKind::NormalFill:
  default:
    return Core::HighlightContext::BucketPreview;
  }
}

} // namespace

bool MagicWandBucketOverlay::emitUnifiedMaskGpu(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::UnifiedMaskData &m, float zoom,
    const SilhouetteOverlayStyle &style) {
  if (!silhouette_pipeline_ || !silhouette_queue_) {
    return false;
  }
  SilhouetteOverlayStyle resolved = style;
  if (!(resolved.hatch_period_world_px > 0.0f)) {
    resolved.hatch_period_world_px = static_cast<float>(
        AppLogic::SpriteContourBuilder::computeHatchPeriodPx(zoom));
  }
  return submitUnifiedSilhouetteMask(draw_list, camera, m,
                                     *silhouette_pipeline_, mask_texture_,
                                     mask_upload_tracker_, *silhouette_queue_,
                                     resolved);
}

void MagicWandBucketOverlay::drawTileSpanFallback(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const std::vector<Domain::Position> &tiles, uint64_t rev,
    const Domain::Position &origin, float zoom, bool snap_round,
    const SilhouetteOverlayStyle &style) {
  const float tile_sz = Config::Rendering::TILE_SIZE * zoom;
  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const float vp_max_x = vp_pos.x + vp_size.x;
  const float vp_max_y = vp_pos.y + vp_size.y;
  const bool need_rebuild =
      rev == 0 || rev != preview_cached_rev_ ||
      origin != preview_cached_origin_ ||
      tiles.size() != preview_cached_count_;
  if (need_rebuild) {
    preview_tile_set_.clear();
    if (static_cast<double>(preview_tile_set_.bucket_count()) *
            static_cast<double>(preview_tile_set_.max_load_factor()) <
        static_cast<double>(tiles.size())) {
      preview_tile_set_.reserve(tiles.size());
    }
    preview_spans_.clear();
    preview_edges_.clear();
    for (const Domain::Position &pos : tiles) {
      preview_tile_set_.insert(packTileZXY(pos.z, pos.x, pos.y));
      appendMergedAreaSpan(preview_spans_, pos.z, pos.y, pos.x, pos.x);
    }
    for (const Domain::Position &pos : tiles) {
      for (const auto &d : kCardinalEdgeDirs) {
        if (!preview_tile_set_.contains(
                packTileZXY(pos.z, pos.x + d[0], pos.y + d[1]))) {
          preview_edges_.push_back(
              {pos.z, pos.x + d[2], pos.y + d[3], pos.x + d[4], pos.y + d[5]});
        }
      }
    }
    preview_cached_rev_ = rev;
    preview_cached_origin_ = origin;
    preview_cached_count_ = tiles.size();
  }

  const int hatch_period_px =
      AppLogic::SpriteContourBuilder::computeHatchPeriodPx(zoom);
  const float hatch_step = static_cast<float>(hatch_period_px) * zoom;
  const Domain::Position anchor_tile = camera.screenToTile(vp_pos);
  bool has_cached_phase = false;
  int16_t cached_phase_z = 0;
  double cached_screen_phase = 0.0;
  const double step_d = static_cast<double>(hatch_step);
  for (const auto &span : preview_spans_) {
    const glm::vec2 s0 = camera.tileToScreen({span.x0, span.y, span.z});
    const float sx0 = snap_round ? std::floor(s0.x) : s0.x;
    const float sy0 = snap_round ? std::floor(s0.y) : s0.y;
    const float span_w = static_cast<float>(span.x1 - span.x0 + 1) * tile_sz;
    const float sx1 = snap_round ? std::floor(s0.x + span_w) : (s0.x + span_w);
    const float sy1 = snap_round ? std::floor(s0.y + tile_sz) : (s0.y + tile_sz);
    const float vis_x0 = std::max(sx0, vp_pos.x);
    const float vis_y0 = std::max(sy0, vp_pos.y);
    const float vis_x1 = std::min(sx1, vp_max_x);
    const float vis_y1 = std::min(sy1, vp_max_y);
    if (vis_x1 <= vis_x0 || vis_y1 <= vis_y0) continue;
    if (style.wash_color != 0u) {
      draw_list->AddRectFilled(ImVec2(vis_x0, vis_y0), ImVec2(vis_x1, vis_y1),
                               style.wash_color);
    }
    if (style.hatch_color != 0u && hatch_step >= 2.0f) {
      if (!has_cached_phase || span.z != cached_phase_z) {
        const glm::vec2 anchor_screen =
            camera.tileToScreen({anchor_tile.x, anchor_tile.y, span.z});
        const double tile_shift =
            std::fmod((static_cast<double>(anchor_tile.x) +
                       static_cast<double>(anchor_tile.y)) *
                          static_cast<double>(tile_sz),
                      step_d);
        cached_screen_phase =
            std::fmod(static_cast<double>(anchor_screen.x) +
                          static_cast<double>(anchor_screen.y) - tile_shift,
                      step_d);
        cached_phase_z = span.z;
        has_cached_phase = true;
      }
      const double c_min =
          static_cast<double>(vis_x0) + static_cast<double>(vis_y0);
      const double c_max =
          static_cast<double>(vis_x1) + static_cast<double>(vis_y1);
      double c = cached_screen_phase +
                 std::ceil((c_min - cached_screen_phase) / step_d) * step_d;
      if (c <= c_min) c += step_d;
      for (; c < c_max; c += step_d) {
        const float cf = static_cast<float>(c);
        const float lx0 = std::max(vis_x0, cf - vis_y1);
        const float ly0 = cf - lx0;
        const float lx1 = std::min(vis_x1, cf - vis_y0);
        const float ly1 = cf - lx1;
        if (lx1 > lx0 || ly0 > ly1) {
          draw_list->AddLine(ImVec2(lx0, ly0), ImVec2(lx1, ly1),
                             style.hatch_color, style.hatch_width_px);
        }
      }
    }
  }
  if (style.outline_color == 0u) return;
  auto drawEdgePass = [&](ImU32 col, float thick) {
    if (col == 0u || thick <= 0.0f) return;
    for (const auto &e : preview_edges_) {
      const glm::vec2 p0 = camera.tileToScreen({e.x0, e.y0, e.z});
      const glm::vec2 p1 = camera.tileToScreen({e.x1, e.y1, e.z});
      const float ax = snap_round ? std::floor(p0.x) : p0.x;
      const float ay = snap_round ? std::floor(p0.y) : p0.y;
      const float bx = snap_round ? std::floor(p1.x) : p1.x;
      const float by = snap_round ? std::floor(p1.y) : p1.y;
      if (std::max(ax, bx) < vp_pos.x || std::min(ax, bx) > vp_max_x ||
          std::max(ay, by) < vp_pos.y || std::min(ay, by) > vp_max_y) {
        continue;
      }
      draw_list->AddLine(ImVec2(ax, ay), ImVec2(bx, by), col, thick);
    }
  };
  drawEdgePass(style.halo_color, style.halo_width_px);
  drawEdgePass(style.outline_color, style.core_width_px);
}

void MagicWandBucketOverlay::renderMagicWandPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::MagicWandPreview &preview,
    const glm::vec2 &mouse_screen,
    const Core::HighlightSettings *highlight_settings,
    const SelectionGestureOverlay &gesture_overlay) {
  if (!draw_list || !preview.valid || preview.tiles.empty()) return;
  const float zoom = camera.getZoom();
  if (Config::Rendering::TILE_SIZE * zoom <= 0.0f) return;

  const auto vis = resolveHighlightVisuals(
      highlight_settings, Core::HighlightContext::MagicWandPreview, zoom);
  const auto style = makeSilhouetteOverlayStyle(vis);
  const bool snap_round = (zoom >= 0.75f);
  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();

  if (preview.use_sprite_silhouettes) {
    if (preview.unified_mask.isValid() && isGpuSilhouetteAvailable()) {
      (void)emitUnifiedMaskGpu(draw_list, camera, preview.unified_mask, zoom,
                               style);
    } else {
      renderSilhouettePreview(draw_list, camera, preview, zoom, vp_pos, vp_size,
                              style, snap_round);
    }
  } else {
    SilhouetteOverlayStyle fallback_style = style;
    if (style.hatch_color != 0u && style.hatch_period_world_px * zoom >= 2.0f) {
      fallback_style.wash_color = 0u;
    }
    drawTileSpanFallback(draw_list, camera, preview.tiles, preview.revision,
                         preview.origin, zoom, snap_round, fallback_style);
  }

  std::array<char, 192> badge_buf{};
  const char *mode_str = preview.additive ? "[Add/Toggle]" : "[Replace]";
  if (preview.floor_count > 1u) {
    const auto res = std::format_to_n(
        badge_buf.data(), badge_buf.size() - 1,
        "Magic Wand {}: {} tiles ({}) [{} floors] - {}", mode_str,
        preview.tiles.size(), preview.entries.size(), preview.floor_count,
        preview.target_label);
    *res.out = '\0';
  } else {
    const auto res = std::format_to_n(
        badge_buf.data(), badge_buf.size() - 1,
        "Magic Wand {}: {} tiles ({}) - {}", mode_str, preview.tiles.size(),
        preview.entries.size(), preview.target_label);
    *res.out = '\0';
  }
  const uint32_t outline_argb =
      (static_cast<uint32_t>((vis.outline_color >> IM_COL32_A_SHIFT) & 0xFFu) << 24) |
      (static_cast<uint32_t>((vis.outline_color >> IM_COL32_R_SHIFT) & 0xFFu) << 16) |
      (static_cast<uint32_t>((vis.outline_color >> IM_COL32_G_SHIFT) & 0xFFu) << 8) |
      static_cast<uint32_t>((vis.outline_color >> IM_COL32_B_SHIFT) & 0xFFu);
  gesture_overlay.renderCursorBadge(draw_list, mouse_screen, camera,
                                    badge_buf.data(), outline_argb);
}

void MagicWandBucketOverlay::renderBucketPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::BucketPreviewData &preview,
    const Core::HighlightSettings *highlight_settings) {
  if (!draw_list || !preview.valid) return;
  const float zoom = camera.getZoom();
  if (Config::Rendering::TILE_SIZE * zoom <= 0.0f) return;

  const auto vis = resolveHighlightVisuals(
      highlight_settings, bucketContextForKind(preview.visual_kind), zoom);
  renderBucketPreview(draw_list, camera, preview,
                      makeSilhouetteOverlayStyle(vis), vis.outline_color != 0u);
}

void MagicWandBucketOverlay::renderBucketPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::BucketPreviewData &preview, ImU32 outline_color,
    ImU32 hatch_color, ImU32 wash_color, bool draw_outline) {
  const SilhouetteOverlayStyle style{
      .outline_color = outline_color,
      .halo_color = 0u,
      .hatch_color = hatch_color,
      .wash_color = wash_color,
      .halo_width_px = 0.0f,
      .core_width_px = 0.0f,
      .hatch_width_px = 0.0f,
      .hatch_period_world_px = 0.0f,
      .max_search_radius = 4,
  };
  renderBucketPreview(draw_list, camera, preview, style, draw_outline);
}

void MagicWandBucketOverlay::renderBucketPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::BucketPreviewData &preview,
    const SilhouetteOverlayStyle &style, bool draw_outline) {
  if (!draw_list || !preview.valid) return;
  const float zoom = camera.getZoom();
  if (Config::Rendering::TILE_SIZE * zoom <= 0.0f) return;

  SilhouetteOverlayStyle eff = style;
  if (!draw_outline) {
    eff.outline_color = 0u;
  }
  if (eff.outline_color == 0u && eff.hatch_color == 0u &&
      eff.wash_color == 0u) {
    return;
  }

  if (!(eff.halo_width_px > 0.0f)) {
    eff.halo_width_px = std::clamp(1.2f + zoom * 1.8f, 1.8f, 4.5f);
  }
  if (!(eff.core_width_px > 0.0f)) {
    eff.core_width_px = std::clamp(0.75f + zoom * 0.85f, 1.0f, 2.5f);
  }
  if (!(eff.hatch_width_px > 0.0f)) {
    eff.hatch_width_px = std::clamp(zoom * 1.0f, 1.0f, 3.0f);
  }
  if (eff.outline_color == 0u) {
    eff.halo_color = 0u;
  } else if (eff.halo_color == 0u) {
    const uint8_t core_a =
        static_cast<uint8_t>((eff.outline_color >> IM_COL32_A_SHIFT) & 0xFFu);
    eff.halo_color =
        IM_COL32(0, 0, 0, static_cast<uint8_t>((core_a * 185u) / 255u));
  }
  const bool snap_round = (zoom >= 0.75f);

  if (preview.use_sprite_silhouettes && preview.unified_mask.isValid()) {
    if (isGpuSilhouetteAvailable()) {
      (void)emitUnifiedMaskGpu(draw_list, camera, preview.unified_mask, zoom,
                               eff);
      return;
    }
    const glm::vec2 vp_pos = camera.getViewportPos();
    const glm::vec2 vp_size = camera.getViewportSize();
    const float vp_max_x = vp_pos.x + vp_size.x;
    const float vp_max_y = vp_pos.y + vp_size.y;
    const glm::vec2 origin = camera.tileToScreen(preview.origin);
    if (eff.wash_color != 0u) {
      const auto &m = preview.unified_mask;
      const float step_px = static_cast<float>(m.step) * zoom;
      const float base_x = origin.x + static_cast<float>(m.min_x) * zoom;
      const float base_y = origin.y + static_cast<float>(m.min_y) * zoom;
      for (int y = 0; y < m.height; ++y) {
        const float sy0 = base_y + static_cast<float>(y) * step_px;
        const float sy1 = sy0 + step_px;
        if (sy1 <= vp_pos.y || sy0 >= vp_max_y) continue;
        int run_x = -1;
        for (int x = 0; x <= m.width; ++x) {
          const bool vis =
              (x < m.width) &&
              ((m.at(x, y) & Services::Selection::UnifiedMaskData::kBitVisible) !=
               0u);
          if (vis && run_x < 0) {
            run_x = x;
          } else if (!vis && run_x >= 0) {
            const float sx0 =
                std::max(vp_pos.x, base_x + static_cast<float>(run_x) * step_px);
            const float sx1 =
                std::min(vp_max_x, base_x + static_cast<float>(x) * step_px);
            if (sx1 > sx0) {
              draw_list->AddRectFilled(
                  ImVec2(sx0, std::max(vp_pos.y, sy0)),
                  ImVec2(sx1, std::min(vp_max_y, sy1)), eff.wash_color);
            }
            run_x = -1;
          }
        }
      }
    }
    if (eff.hatch_color != 0u && !preview.hatch_segments.empty()) {
      drawCpuSilhouetteSegments(draw_list, origin, zoom, preview.hatch_segments,
                                eff.hatch_color, eff.hatch_width_px, false,
                                vp_pos, vp_size);
    }
    if (eff.outline_color != 0u && !preview.contour_segments.empty()) {
      drawCpuSilhouetteSegments(draw_list, origin, zoom,
                                preview.contour_segments, eff.halo_color,
                                eff.halo_width_px, snap_round, vp_pos, vp_size);
      drawCpuSilhouetteSegments(draw_list, origin, zoom,
                                preview.contour_segments, eff.outline_color,
                                eff.core_width_px, snap_round, vp_pos, vp_size);
    }
    return;
  }

  if (!preview.fallback_tiles.empty()) {
    drawTileSpanFallback(draw_list, camera, preview.fallback_tiles,
                         preview.revision, preview.origin, zoom, snap_round,
                         eff);
  }
}

} // namespace MapEditor::Presentation
