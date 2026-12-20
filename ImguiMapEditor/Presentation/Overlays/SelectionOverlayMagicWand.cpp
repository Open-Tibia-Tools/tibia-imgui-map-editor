#include "SelectionOverlay.h"
#include "Application/Selection/MagicWandSelector.h"
#include "Application/Selection/SpriteContourBuilder.h"
#include "Core/Config.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace MapEditor {
namespace Rendering {

namespace {

uint64_t packTileZXY(int16_t z, int32_t x, int32_t y) noexcept {
  return (static_cast<uint64_t>(static_cast<uint16_t>(z)) << 48) |
         (static_cast<uint64_t>(static_cast<uint32_t>(x) & 0xFFFFFFu) << 24) |
         static_cast<uint64_t>(static_cast<uint32_t>(y) & 0xFFFFFFu);
}

void drawSilhouetteSegments(ImDrawList *draw_list,
                            const glm::vec2 &origin, float zoom,
                            const std::vector<AppLogic::ContourSegment> &segs,
                            ImU32 color, float thickness, bool snap_round) {
  for (const auto &seg : segs) {
    const float x0 = origin.x + seg.x0 * zoom;
    const float y0 = origin.y + seg.y0 * zoom;
    const float x1 = origin.x + seg.x1 * zoom;
    const float y1 = origin.y + seg.y1 * zoom;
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

  // Pass 1: diagonal hatch fill under all contours.
  if (hatch_color != 0) {
    for (const auto &sil : preview.silhouettes) {
      if (sil.hatch_segments.empty()) continue;
      const glm::vec2 origin = camera.tileToScreen(sil.pos);
      if (!isVisible(sil, origin)) continue;
      drawSilhouetteSegments(draw_list, origin, zoom, sil.hatch_segments,
                             hatch_color, hatch_thickness, false);
    }
  }

  // Pass 2: dark halos beneath all bright cores so adjacent items stay crisp.
  for (const auto &sil : preview.silhouettes) {
    if (sil.contour_segments.empty()) continue;
    const glm::vec2 origin = camera.tileToScreen(sil.pos);
    if (!isVisible(sil, origin)) continue;
    drawSilhouetteSegments(draw_list, origin, zoom, sil.contour_segments,
                           halo_col, halo_thickness, snap_round);
  }

  // Pass 3: bright outline cores.
  for (const auto &sil : preview.silhouettes) {
    if (sil.contour_segments.empty()) continue;
    const glm::vec2 origin = camera.tileToScreen(sil.pos);
    if (!isVisible(sil, origin)) continue;
    drawSilhouetteSegments(draw_list, origin, zoom, sil.contour_segments,
                           outline_color, core_thickness, snap_round);
  }
}

} // namespace

void SelectionOverlay::renderMagicWandPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const AppLogic::MagicWandPreview &preview, const glm::vec2 &mouse_screen,
    ImU32 outline_color, ImU32 hatch_color) {
  if (!draw_list || !preview.valid || preview.tiles.empty()) return;

  const float zoom = camera.getZoom();
  const float tile_sz = Config::Rendering::TILE_SIZE * zoom;
  if (tile_sz <= 0.0f) return;

  const float halo_thickness = std::clamp(1.2f + zoom * 1.8f, 1.8f, 4.5f);
  const float core_thickness = std::clamp(0.75f + zoom * 0.85f, 1.0f, 2.5f);
  const bool snap_round = (zoom >= 0.75f);
  const uint8_t core_a =
      static_cast<uint8_t>((outline_color >> IM_COL32_A_SHIFT) & 0xFFu);
  const uint8_t halo_a =
      static_cast<uint8_t>((static_cast<uint32_t>(core_a) * 185u) / 255u);
  const ImU32 halo_col = IM_COL32(0, 0, 0, halo_a);
  const float hatch_thickness = std::clamp(zoom * 1.0f, 1.0f, 3.0f);
  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const float vp_max_x = vp_pos.x + vp_size.x;
  const float vp_max_y = vp_pos.y + vp_size.y;

  if (preview.use_sprite_silhouettes) {
    renderSilhouettePreview(draw_list, camera, preview, zoom, vp_pos, vp_max_x,
                            vp_max_y, outline_color, halo_col, halo_thickness,
                            core_thickness, snap_round, hatch_color,
                            hatch_thickness);
  } else {
    const bool need_rebuild =
        preview.revision == 0 || preview.revision != wand_preview_cached_rev_ ||
        preview.origin != wand_preview_cached_origin_ ||
        preview.tiles.size() != wand_preview_cached_count_;
    if (need_rebuild) {
      wand_preview_tile_set_.clear();
      if (static_cast<double>(wand_preview_tile_set_.bucket_count()) *
              static_cast<double>(wand_preview_tile_set_.max_load_factor()) <
          static_cast<double>(preview.tiles.size())) {
        wand_preview_tile_set_.reserve(preview.tiles.size());
      }
      wand_preview_spans_.clear();
      wand_preview_edges_.clear();
      for (const Domain::Position &pos : preview.tiles) {
        wand_preview_tile_set_.insert(packTileZXY(pos.z, pos.x, pos.y));
        if (!wand_preview_spans_.empty() &&
            wand_preview_spans_.back().z == pos.z &&
            wand_preview_spans_.back().y == pos.y &&
            wand_preview_spans_.back().x1 + 1 == pos.x) {
          wand_preview_spans_.back().x1 = pos.x;
        } else {
          wand_preview_spans_.push_back({pos.z, pos.y, pos.x, pos.x});
        }
      }
      for (const Domain::Position &pos : preview.tiles) {
        if (!wand_preview_tile_set_.contains(packTileZXY(pos.z, pos.x, pos.y - 1)))
          wand_preview_edges_.push_back({pos.z, pos.x, pos.y, pos.x + 1, pos.y});
        if (!wand_preview_tile_set_.contains(packTileZXY(pos.z, pos.x, pos.y + 1)))
          wand_preview_edges_.push_back({pos.z, pos.x, pos.y + 1, pos.x + 1, pos.y + 1});
        if (!wand_preview_tile_set_.contains(packTileZXY(pos.z, pos.x - 1, pos.y)))
          wand_preview_edges_.push_back({pos.z, pos.x, pos.y, pos.x, pos.y + 1});
        if (!wand_preview_tile_set_.contains(packTileZXY(pos.z, pos.x + 1, pos.y)))
          wand_preview_edges_.push_back({pos.z, pos.x + 1, pos.y, pos.x + 1, pos.y + 1});
      }
      wand_preview_cached_rev_ = preview.revision;
      wand_preview_cached_origin_ = preview.origin;
      wand_preview_cached_count_ = preview.tiles.size();
    }

    const uint8_t fill_a =
        std::min<uint8_t>(38u, static_cast<uint8_t>(core_a / 4u));
    const ImU32 fill_col = (outline_color & 0x00FFFFFFu) |
                           (static_cast<ImU32>(fill_a) << IM_COL32_A_SHIFT);
    const int hatch_period_px =
        AppLogic::SpriteContourBuilder::computeHatchPeriodPx(zoom);
    const float hatch_step =
        static_cast<float>(hatch_period_px) * zoom;
    const Domain::Position anchor_tile = camera.screenToTile(vp_pos);
    bool has_cached_phase = false;
    int16_t cached_phase_z = 0;
    double cached_screen_phase = 0.0;
    const double step_d = static_cast<double>(hatch_step);
    for (const auto &span : wand_preview_spans_) {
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
      if (vis_x1 <= vis_x0 || vis_y1 <= vis_y0)
        continue;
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
      } else {
        draw_list->AddRectFilled(ImVec2(vis_x0, vis_y0), ImVec2(vis_x1, vis_y1),
                                 fill_col);
      }
    }
    for (const auto &e : wand_preview_edges_) {
      const glm::vec2 p0 = camera.tileToScreen({e.x0, e.y0, e.z});
      const glm::vec2 p1 = camera.tileToScreen({e.x1, e.y1, e.z});
      const float ax = snap_round ? std::floor(p0.x) : p0.x;
      const float ay = snap_round ? std::floor(p0.y) : p0.y;
      const float bx = snap_round ? std::floor(p1.x) : p1.x;
      const float by = snap_round ? std::floor(p1.y) : p1.y;
      if (std::max(ax, bx) < vp_pos.x || std::min(ax, bx) > vp_max_x ||
          std::max(ay, by) < vp_pos.y || std::min(ay, by) > vp_max_y)
        continue;
      draw_list->AddLine(ImVec2(ax, ay), ImVec2(bx, by), halo_col,
                         halo_thickness);
    }
    for (const auto &e : wand_preview_edges_) {
      const glm::vec2 p0 = camera.tileToScreen({e.x0, e.y0, e.z});
      const glm::vec2 p1 = camera.tileToScreen({e.x1, e.y1, e.z});
      const float ax = snap_round ? std::floor(p0.x) : p0.x;
      const float ay = snap_round ? std::floor(p0.y) : p0.y;
      const float bx = snap_round ? std::floor(p1.x) : p1.x;
      const float by = snap_round ? std::floor(p1.y) : p1.y;
      if (std::max(ax, bx) < vp_pos.x || std::min(ax, bx) > vp_max_x ||
          std::max(ay, by) < vp_pos.y || std::min(ay, by) > vp_max_y)
        continue;
      draw_list->AddLine(ImVec2(ax, ay), ImVec2(bx, by), outline_color,
                         core_thickness);
    }
  }

  char badge_buf[192];
  const char *mode_str = preview.additive ? "[Add/Toggle]" : "[Replace]";
  if (preview.floor_count > 1u) {
    std::snprintf(badge_buf, sizeof(badge_buf),
                  "Magic Wand %s: %zu tiles (%zu) [%zu floors] - %s", mode_str,
                  preview.tiles.size(), preview.entries.size(),
                  preview.floor_count, preview.target_label.c_str());
  } else {
    std::snprintf(badge_buf, sizeof(badge_buf),
                  "Magic Wand %s: %zu tiles (%zu) - %s", mode_str,
                  preview.tiles.size(), preview.entries.size(),
                  preview.target_label.c_str());
  }
  const ImVec2 text_size = ImGui::CalcTextSize(badge_buf);
  const float pad_x = 6.0f;
  const float pad_y = 4.0f;
  float bx = mouse_screen.x + 14.0f;
  float by = mouse_screen.y + 14.0f;
  if (bx + text_size.x + pad_x > vp_max_x)
    bx = std::max(vp_pos.x + 2.0f, vp_max_x - text_size.x - pad_x - 2.0f);
  if (by + text_size.y + pad_y > vp_max_y)
    by = std::max(vp_pos.y + 2.0f, mouse_screen.y - text_size.y - pad_y - 10.0f);
  const ImVec2 badge_pos(std::floor(bx), std::floor(by));
  draw_list->AddRectFilled(
      badge_pos,
      ImVec2(badge_pos.x + text_size.x + pad_x,
             badge_pos.y + text_size.y + pad_y),
      IM_COL32(0, 0, 0, 210), 2.0f);
  draw_list->AddText(ImVec2(badge_pos.x + 3.0f, badge_pos.y + 2.0f),
                     outline_color, badge_buf);
}

} // namespace Rendering
} // namespace MapEditor
