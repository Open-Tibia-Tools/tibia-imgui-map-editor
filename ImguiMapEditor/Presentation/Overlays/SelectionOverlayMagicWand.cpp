#include "SelectionOverlay.h"
#include "Application/Selection/BucketRegionPreview.h"
#include "Application/Selection/MagicWandSelector.h"
#include "Application/Selection/SpriteContourBuilder.h"
#include "Core/Config.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace MapEditor {
namespace Rendering {

namespace {

uint64_t packTileZXY(int16_t z, int32_t x, int32_t y) noexcept {
  return (static_cast<uint64_t>(static_cast<uint16_t>(z)) << 48) |
         (static_cast<uint64_t>(static_cast<uint32_t>(x) & 0xFFFFFFu) << 24) |
         static_cast<uint64_t>(static_cast<uint32_t>(y) & 0xFFFFFFu);
}

glm::vec4 imColToVec4(ImU32 c) noexcept {
  return {static_cast<float>((c >> IM_COL32_R_SHIFT) & 0xFFu) / 255.0f,
          static_cast<float>((c >> IM_COL32_G_SHIFT) & 0xFFu) / 255.0f,
          static_cast<float>((c >> IM_COL32_B_SHIFT) & 0xFFu) / 255.0f,
          static_cast<float>((c >> IM_COL32_A_SHIFT) & 0xFFu) / 255.0f};
}

void drawSilhouetteSegments(ImDrawList *draw_list, const glm::vec2 &origin,
                            float zoom,
                            const std::vector<AppLogic::ContourSegment> &segs,
                            ImU32 color, float thickness, bool snap_round,
                            float vp_x0, float vp_y0, float vp_x1, float vp_y1) {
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

void renderSilhouettePreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const AppLogic::MagicWandPreview &preview, float zoom,
    const glm::vec2 &vp_pos, float vp_max_x, float vp_max_y,
    ImU32 outline_color, ImU32 halo_col, float halo_thickness,
    float core_thickness, bool snap_round, ImU32 hatch_color,
    float hatch_thickness) {
  auto isVisible = [&](const AppLogic::MagicWandEntitySilhouette &sil,
                       const glm::vec2 &origin) noexcept {
    const float sx0 = origin.x + sil.min_local_px.x * zoom;
    const float sy0 = origin.y + sil.min_local_px.y * zoom;
    const float sx1 = origin.x + sil.max_local_px.x * zoom;
    const float sy1 = origin.y + sil.max_local_px.y * zoom;
    return sx1 >= vp_pos.x && sx0 <= vp_max_x && sy1 >= vp_pos.y &&
           sy0 <= vp_max_y;
  };
  if (hatch_color != 0) {
    for (const auto &sil : preview.silhouettes) {
      if (sil.hatch_segments.empty()) continue;
      const glm::vec2 origin = camera.tileToScreen(sil.pos);
      if (!isVisible(sil, origin)) continue;
      drawSilhouetteSegments(draw_list, origin, zoom, sil.hatch_segments,
                             hatch_color, hatch_thickness, false, vp_pos.x,
                             vp_pos.y, vp_max_x, vp_max_y);
    }
  }
  for (const auto &sil : preview.silhouettes) {
    if (sil.contour_segments.empty()) continue;
    const glm::vec2 origin = camera.tileToScreen(sil.pos);
    if (!isVisible(sil, origin)) continue;
    drawSilhouetteSegments(draw_list, origin, zoom, sil.contour_segments,
                           halo_col, halo_thickness, snap_round, vp_pos.x,
                           vp_pos.y, vp_max_x, vp_max_y);
  }
  for (const auto &sil : preview.silhouettes) {
    if (sil.contour_segments.empty()) continue;
    const glm::vec2 origin = camera.tileToScreen(sil.pos);
    if (!isVisible(sil, origin)) continue;
    drawSilhouetteSegments(draw_list, origin, zoom, sil.contour_segments,
                           outline_color, core_thickness, snap_round, vp_pos.x,
                           vp_pos.y, vp_max_x, vp_max_y);
  }
}

} // namespace

void SelectionOverlay::silhouetteCallback(const ImDrawList *,
                                          const ImDrawCmd *cmd) {
  const auto *p =
      static_cast<const SilhouetteCbPayload *>(cmd->UserCallbackData);
  if (!p || !p->renderer) {
    return;
  }
  ImDrawData *dd = ImGui::GetDrawData();
  if (!dd || dd->DisplaySize.x <= 0.0f || dd->DisplaySize.y <= 0.0f) {
    return;
  }

  SilhouetteDrawParams dp = p->params;
  dp.display_pos_px = {dd->DisplayPos.x, dd->DisplayPos.y};
  dp.display_size_px = {dd->DisplaySize.x, dd->DisplaySize.y};
  dp.fb_scale = {dd->FramebufferScale.x, dd->FramebufferScale.y};
  dp.fb_size_px = {
      static_cast<int>(std::lround(dp.display_size_px.x * dp.fb_scale.x)),
      static_cast<int>(std::lround(dp.display_size_px.y * dp.fb_scale.y))};
  dp.scissor_screen_px = {
      static_cast<int>(std::floor(
          std::max(static_cast<float>(p->params.scissor_screen_px.x),
                   cmd->ClipRect.x))),
      static_cast<int>(std::floor(
          std::max(static_cast<float>(p->params.scissor_screen_px.y),
                   cmd->ClipRect.y))),
      static_cast<int>(std::ceil(
          std::min(static_cast<float>(p->params.scissor_screen_px.z),
                   cmd->ClipRect.z))),
      static_cast<int>(std::ceil(
          std::min(static_cast<float>(p->params.scissor_screen_px.w),
                   cmd->ClipRect.w)))};
  p->renderer->draw(dp);
}

void SelectionOverlay::emitUnifiedMaskGpu(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const AppLogic::UnifiedMaskData &m, float zoom, ImU32 outline_color,
    ImU32 halo_col, float halo_thickness, float core_thickness,
    ImU32 hatch_color, float hatch_thickness, ImU32 wash_color) {
  if (m.revision == 0u || m.revision != last_mask_rev_ ||
      m.origin != last_mask_origin_ || m.min_x != last_mask_min_x_ ||
      m.min_y != last_mask_min_y_ || m.step != last_mask_step_ ||
      m.width != last_mask_w_ || m.height != last_mask_h_ ||
      m.packed_r8.data() != last_mask_ptr_) {
    ++mask_upload_seq_;
    last_mask_rev_ = m.revision;
    last_mask_origin_ = m.origin;
    last_mask_min_x_ = m.min_x;
    last_mask_min_y_ = m.min_y;
    last_mask_step_ = m.step;
    last_mask_w_ = m.width;
    last_mask_h_ = m.height;
    last_mask_ptr_ = m.packed_r8.data();
  }
  silhouette_renderer_.uploadMask(m.width, m.height, m.packed_r8.data(),
                                  mask_upload_seq_);
  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const float vp_max_x = vp_pos.x + vp_size.x;
  const float vp_max_y = vp_pos.y + vp_size.y;
  const glm::vec2 mask_origin_screen =
      camera.tileToScreen(m.origin) +
      glm::vec2(static_cast<float>(m.min_x), static_cast<float>(m.min_y)) * zoom;
  const float pad = halo_thickness * 0.5f + 1.5f;
  const float qx0 = std::max(vp_pos.x, mask_origin_screen.x + (m.min_local_px.x - m.min_x) * zoom - pad);
  const float qy0 = std::max(vp_pos.y, mask_origin_screen.y + (m.min_local_px.y - m.min_y) * zoom - pad);
  const float qx1 = std::min(vp_max_x, mask_origin_screen.x + (m.max_local_px.x - m.min_x) * zoom + pad);
  const float qy1 = std::min(vp_max_y, mask_origin_screen.y + (m.max_local_px.y - m.min_y) * zoom + pad);
  if (qx1 <= qx0 || qy1 <= qy0) {
    return;
  }

  silhouette_cb_payload_.renderer = &silhouette_renderer_;
  auto &dp = silhouette_cb_payload_.params;
  dp.quad_screen_px = {qx0, qy0, qx1, qy1};
  dp.scissor_screen_px = {
      static_cast<int>(std::floor(vp_pos.x)),
      static_cast<int>(std::floor(vp_pos.y)),
      static_cast<int>(std::ceil(vp_max_x)),
      static_cast<int>(std::ceil(vp_max_y))};
  dp.mask_origin_screen_px = mask_origin_screen;
  dp.mask_world_min_px = {
      static_cast<float>(m.origin.x) * 32.0f + static_cast<float>(m.min_x),
      static_cast<float>(m.origin.y) * 32.0f + static_cast<float>(m.min_y)};
  dp.zoom = zoom;
  dp.step_world_px = static_cast<float>(m.step);
  dp.wash_color = imColToVec4(wash_color);
  dp.hatch_color = imColToVec4(hatch_color);
  dp.hatch_period_world_px =
      static_cast<float>(AppLogic::SpriteContourBuilder::computeHatchPeriodPx(zoom));
  dp.hatch_width_px = hatch_thickness;
  dp.halo_color = imColToVec4(halo_col);
  dp.core_color = imColToVec4(outline_color);
  dp.halo_width_px = halo_thickness;
  dp.core_width_px = core_thickness;
  draw_list->AddCallback(&SelectionOverlay::silhouetteCallback,
                         &silhouette_cb_payload_);
  draw_list->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
}

void SelectionOverlay::drawTileSpanFallback(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const std::vector<Domain::Position> &tiles, uint64_t rev,
    const Domain::Position &origin, float zoom, bool snap_round,
    ImU32 outline_color, ImU32 halo_col, float halo_thickness,
    float core_thickness, ImU32 hatch_color, float hatch_thickness,
    ImU32 wash_color) {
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
      if (!preview_spans_.empty() && preview_spans_.back().z == pos.z &&
          preview_spans_.back().y == pos.y &&
          preview_spans_.back().x1 + 1 == pos.x) {
        preview_spans_.back().x1 = pos.x;
      } else {
        preview_spans_.push_back({pos.z, pos.y, pos.x, pos.x});
      }
    }
    for (const Domain::Position &pos : tiles) {
      if (!preview_tile_set_.contains(packTileZXY(pos.z, pos.x, pos.y - 1))) {
        preview_edges_.push_back({pos.z, pos.x, pos.y, pos.x + 1, pos.y});
      }
      if (!preview_tile_set_.contains(packTileZXY(pos.z, pos.x, pos.y + 1))) {
        preview_edges_.push_back(
            {pos.z, pos.x, pos.y + 1, pos.x + 1, pos.y + 1});
      }
      if (!preview_tile_set_.contains(packTileZXY(pos.z, pos.x - 1, pos.y))) {
        preview_edges_.push_back({pos.z, pos.x, pos.y, pos.x, pos.y + 1});
      }
      if (!preview_tile_set_.contains(packTileZXY(pos.z, pos.x + 1, pos.y))) {
        preview_edges_.push_back(
            {pos.z, pos.x + 1, pos.y, pos.x + 1, pos.y + 1});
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
    if (wash_color != 0) {
      draw_list->AddRectFilled(ImVec2(vis_x0, vis_y0), ImVec2(vis_x1, vis_y1),
                               wash_color);
    }
    if (hatch_color != 0 && hatch_step >= 2.0f) {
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
          draw_list->AddLine(ImVec2(lx0, ly0), ImVec2(lx1, ly1), hatch_color,
                             hatch_thickness);
        }
      }
    }
  }
  if (outline_color == 0) return;
  auto drawEdgePass = [&](ImU32 col, float thick) {
    for (const auto &e : preview_edges_) {
      const glm::vec2 p0 = camera.tileToScreen({e.x0, e.y0, e.z});
      const glm::vec2 p1 = camera.tileToScreen({e.x1, e.y1, e.z});
      const float ax = snap_round ? std::floor(p0.x) : p0.x;
      const float ay = snap_round ? std::floor(p0.y) : p0.y;
      const float bx = snap_round ? std::floor(p1.x) : p1.x;
      const float by = snap_round ? std::floor(p1.y) : p1.y;
      if (std::max(ax, bx) < vp_pos.x || std::min(ax, bx) > vp_max_x ||
          std::max(ay, by) < vp_pos.y || std::min(ay, by) > vp_max_y) continue;
      draw_list->AddLine(ImVec2(ax, ay), ImVec2(bx, by), col, thick);
    }
  };
  drawEdgePass(halo_col, halo_thickness);
  drawEdgePass(outline_color, core_thickness);
}

void SelectionOverlay::renderMagicWandPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const AppLogic::MagicWandPreview &preview, const glm::vec2 &mouse_screen,
    ImU32 outline_color, ImU32 hatch_color) {
  if (!draw_list || !preview.valid || preview.tiles.empty()) return;
  const float zoom = camera.getZoom();
  if (Config::Rendering::TILE_SIZE * zoom <= 0.0f) return;

  const float halo_thickness = std::clamp(1.2f + zoom * 1.8f, 1.8f, 4.5f);
  const float core_thickness = std::clamp(0.75f + zoom * 0.85f, 1.0f, 2.5f);
  const bool snap_round = (zoom >= 0.75f);
  const uint8_t core_a =
      static_cast<uint8_t>((outline_color >> IM_COL32_A_SHIFT) & 0xFFu);
  const ImU32 halo_col =
      IM_COL32(0, 0, 0, static_cast<uint8_t>((core_a * 185u) / 255u));
  const float hatch_thickness = std::clamp(zoom * 1.0f, 1.0f, 3.0f);
  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const float vp_max_x = vp_pos.x + vp_size.x;
  const float vp_max_y = vp_pos.y + vp_size.y;

  if (preview.use_sprite_silhouettes) {
    if (preview.unified_mask.isValid() &&
        silhouette_renderer_.ensureInitialized()) {
      emitUnifiedMaskGpu(draw_list, camera, preview.unified_mask, zoom,
                         outline_color, halo_col, halo_thickness,
                         core_thickness, hatch_color, hatch_thickness, 0u);
    } else {
      renderSilhouettePreview(draw_list, camera, preview, zoom, vp_pos, vp_max_x,
                              vp_max_y, outline_color, halo_col, halo_thickness,
                              core_thickness, snap_round, hatch_color,
                              hatch_thickness);
    }
  } else {
    const uint8_t fill_a = std::min<uint8_t>(38u, static_cast<uint8_t>(core_a / 4u));
    const ImU32 wash_col =
        (hatch_color != 0 &&
         static_cast<float>(AppLogic::SpriteContourBuilder::computeHatchPeriodPx(zoom)) * zoom >= 2.0f)
            ? 0u
            : ((outline_color & 0x00FFFFFFu) | (static_cast<ImU32>(fill_a) << IM_COL32_A_SHIFT));
    drawTileSpanFallback(draw_list, camera, preview.tiles, preview.revision,
                         preview.origin, zoom, snap_round, outline_color,
                         halo_col, halo_thickness, core_thickness, hatch_color,
                         hatch_thickness, wash_col);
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
      (static_cast<uint32_t>((outline_color >> IM_COL32_A_SHIFT) & 0xFFu) << 24) |
      (static_cast<uint32_t>((outline_color >> IM_COL32_R_SHIFT) & 0xFFu) << 16) |
      (static_cast<uint32_t>((outline_color >> IM_COL32_G_SHIFT) & 0xFFu) << 8) |
      static_cast<uint32_t>((outline_color >> IM_COL32_B_SHIFT) & 0xFFu);
  renderCursorBadge(draw_list, mouse_screen, camera, badge_buf.data(),
                    outline_argb);
}

void SelectionOverlay::renderBucketPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const AppLogic::BucketPreviewData &preview, ImU32 outline_color,
    ImU32 hatch_color, ImU32 wash_color, bool draw_outline) {
  if (!draw_list || !preview.valid) return;
  const float zoom = camera.getZoom();
  if (Config::Rendering::TILE_SIZE * zoom <= 0.0f) return;

  const ImU32 eff_outline = draw_outline ? outline_color : 0u;
  if (eff_outline == 0u && hatch_color == 0u && wash_color == 0u) return;

  const float halo_thickness = std::clamp(1.2f + zoom * 1.8f, 1.8f, 4.5f);
  const float core_thickness = std::clamp(0.75f + zoom * 0.85f, 1.0f, 2.5f);
  const bool snap_round = (zoom >= 0.75f);
  const uint8_t core_a =
      static_cast<uint8_t>((eff_outline >> IM_COL32_A_SHIFT) & 0xFFu);
  const ImU32 halo_col =
      (eff_outline != 0u)
          ? IM_COL32(0, 0, 0, static_cast<uint8_t>((core_a * 185u) / 255u))
          : 0u;
  const float hatch_thickness = std::clamp(zoom * 1.0f, 1.0f, 3.0f);

  if (preview.use_sprite_silhouettes && preview.unified_mask.isValid()) {
    if (silhouette_renderer_.ensureInitialized()) {
      emitUnifiedMaskGpu(draw_list, camera, preview.unified_mask, zoom,
                         eff_outline, halo_col, halo_thickness, core_thickness,
                         hatch_color, hatch_thickness, wash_color);
      return;
    }
    const glm::vec2 vp_pos = camera.getViewportPos();
    const glm::vec2 vp_size = camera.getViewportSize();
    const float vp_max_x = vp_pos.x + vp_size.x;
    const float vp_max_y = vp_pos.y + vp_size.y;
    const glm::vec2 origin = camera.tileToScreen(preview.origin);
    if (wash_color != 0) {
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
          const bool vis = (x < m.width) &&
              ((m.at(x, y) & AppLogic::UnifiedMaskData::kBitVisible) != 0u);
          if (vis && run_x < 0) {
            run_x = x;
          } else if (!vis && run_x >= 0) {
            const float sx0 = std::max(vp_pos.x, base_x + static_cast<float>(run_x) * step_px);
            const float sx1 = std::min(vp_max_x, base_x + static_cast<float>(x) * step_px);
            if (sx1 > sx0) {
              draw_list->AddRectFilled(
                  ImVec2(sx0, std::max(vp_pos.y, sy0)),
                  ImVec2(sx1, std::min(vp_max_y, sy1)), wash_color);
            }
            run_x = -1;
          }
        }
      }
    }
    if (hatch_color != 0 && !preview.hatch_segments.empty()) {
      drawSilhouetteSegments(draw_list, origin, zoom, preview.hatch_segments,
                             hatch_color, hatch_thickness, false, vp_pos.x,
                             vp_pos.y, vp_max_x, vp_max_y);
    }
    if (eff_outline != 0 && !preview.contour_segments.empty()) {
      drawSilhouetteSegments(draw_list, origin, zoom, preview.contour_segments,
                             halo_col, halo_thickness, snap_round, vp_pos.x,
                             vp_pos.y, vp_max_x, vp_max_y);
      drawSilhouetteSegments(draw_list, origin, zoom, preview.contour_segments,
                             eff_outline, core_thickness, snap_round, vp_pos.x,
                             vp_pos.y, vp_max_x, vp_max_y);
    }
    return;
  }

  if (!preview.fallback_tiles.empty()) {
    drawTileSpanFallback(draw_list, camera, preview.fallback_tiles,
                         preview.revision, preview.origin, zoom, snap_round,
                         eff_outline, halo_col, halo_thickness, core_thickness,
                         hatch_color, hatch_thickness, wash_color);
  }
}

} // namespace Rendering
} // namespace MapEditor
