#include "SelectionOverlay.h"
#include "Core/Config.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Visibility/FloorIterator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace MapEditor {
namespace Rendering {

namespace {

const char *
modeBadgeLabel(Services::Selection::SelectionOperationMode mode) noexcept {
  switch (mode) {
  case Services::Selection::SelectionOperationMode::Add: return "[Add]";
  case Services::Selection::SelectionOperationMode::Subtract: return "[Subtract]";
  default: return "[Replace]";
  }
}

const char *
lassoBadgeLabel(Services::Selection::SelectionOperationMode mode) noexcept {
  switch (mode) {
  case Services::Selection::SelectionOperationMode::Add:
    return "Lasso [Add] - Release Alt to apply";
  case Services::Selection::SelectionOperationMode::Subtract:
    return "Lasso [Sub] - Release Alt to apply";
  default:
    return "Lasso [Replace] - Release Alt to apply";
  }
}

ImU32 modeBorderColor(Services::Selection::SelectionOperationMode mode) noexcept {
  switch (mode) {
  case Services::Selection::SelectionOperationMode::Add:
    return IM_COL32(125, 215, 255, 245);
  case Services::Selection::SelectionOperationMode::Subtract:
    return IM_COL32(255, 130, 120, 245);
  default:
    return IM_COL32(255, 255, 255, 245);
  }
}

ImU32 modeFillColor(Services::Selection::SelectionOperationMode mode) noexcept {
  switch (mode) {
  case Services::Selection::SelectionOperationMode::Add:
    return IM_COL32(100, 185, 255, 36);
  case Services::Selection::SelectionOperationMode::Subtract:
    return IM_COL32(255, 110, 100, 36);
  default:
    return IM_COL32(255, 255, 255, 36);
  }
}

void drawDashedSegment(ImDrawList *draw_list, ImVec2 start, ImVec2 end,
                       ImU32 color, float thickness, float dash_len = 4.0f,
                       float gap_len = 3.0f) {
  const float dx = end.x - start.x;
  const float dy = end.y - start.y;
  const float length = std::hypot(dx, dy);
  if (length <= 0.5f) {
    return;
  }

  const float ux = dx / length;
  const float uy = dy / length;
  const float step = dash_len + gap_len;
  for (float dist = 0.0f; dist < length; dist += step) {
    const float seg_end = std::min(dist + dash_len, length);
    draw_list->AddLine(ImVec2(start.x + ux * dist, start.y + uy * dist),
                       ImVec2(start.x + ux * seg_end, start.y + uy * seg_end),
                       color, thickness);
  }
}

ImVec2 clampBadgePos(const glm::vec2 &vp_pos, const glm::vec2 &vp_size,
                     float desired_x, float desired_y, float box_w, float box_h,
                     float flip_above_y) noexcept {
  const float min_x = vp_pos.x + 2.0f;
  const float min_y = vp_pos.y + 2.0f;
  const float max_x = std::max(min_x, vp_pos.x + vp_size.x - box_w - 2.0f);
  const float max_y = std::max(min_y, vp_pos.y + vp_size.y - box_h - 2.0f);
  float x = desired_x;
  float y = desired_y;
  if (y > max_y && flip_above_y >= min_y) {
    y = flip_above_y;
  }
  x = std::clamp(x, min_x, max_x);
  y = std::clamp(y, min_y, max_y);
  return ImVec2(std::floor(x), std::floor(y));
}

void drawSpawnSelectionHighlight(ImDrawList *draw_list,
                                 const glm::vec2 &screen_pos,
                                 float tile_screen_size) {
  if (tile_screen_size > 4.0f) {
    draw_list->AddRectFilled(
        ImVec2(screen_pos.x + 2.0f, screen_pos.y + 2.0f),
        ImVec2(screen_pos.x + tile_screen_size - 2.0f,
               screen_pos.y + tile_screen_size - 2.0f),
        Config::Colors::TILE_SELECT_FILL);
  } else if (tile_screen_size > 0.0f) {
    draw_list->AddRectFilled(
        ImVec2(screen_pos.x, screen_pos.y),
        ImVec2(screen_pos.x + tile_screen_size,
               screen_pos.y + tile_screen_size),
        Config::Colors::TILE_SELECT_FILL);
  }
  if (tile_screen_size > 2.0f) {
    draw_list->AddRect(
        ImVec2(screen_pos.x + 1.0f, screen_pos.y + 1.0f),
        ImVec2(screen_pos.x + tile_screen_size - 1.0f,
               screen_pos.y + tile_screen_size - 1.0f),
        Config::Colors::TILE_SELECT_BORDER, 0.0f, 0, 2.0f);
  }
}

} // namespace

void SelectionOverlay::render(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const ISelectionDataProvider *provider, bool show_all_floors,
    Core::FloorVisibilityMode floor_visibility_mode) {
  if (!draw_list || !provider || !provider->hasSelectedSpawns()) {
    return;
  }

  const int current_floor = camera.getCurrentFloor();
  const float tile_screen_size = Config::Rendering::TILE_SIZE * camera.getZoom();
  if (tile_screen_size <= 0.0f) {
    return;
  }

  const glm::vec2 vp_size = camera.getViewportSize();
  const float cols = vp_size.x / tile_screen_size;
  const float rows = vp_size.y / tile_screen_size;
  const size_t visible_tiles_count =
      static_cast<size_t>(std::max(1.0f, cols * rows));
  const bool use_viewport_scan =
      provider->getSelectionCount() > visible_tiles_count;

  const FloorRange range = FloorIterator::calculateRangeWithToggle(
      current_floor, show_all_floors, floor_visibility_mode);
  const Domain::Position min_bound = provider->getMinBound();
  const Domain::Position max_bound = provider->getMaxBound();

  for (int z = range.start_z; z >= range.end_z; --z) {
    if (z < min_bound.z || z > max_bound.z) {
      continue;
    }
    if (use_viewport_scan) {
      renderSelectionViewport(draw_list, camera, provider, z, tile_screen_size);
    } else {
      renderSelectionIterative(draw_list, camera, provider, z, tile_screen_size);
    }
  }
}

void SelectionOverlay::renderDragBox(
    ImDrawList *draw_list, const glm::vec2 &start_screen,
    const glm::vec2 &current_screen,
    Services::Selection::SelectionOperationMode mode) {
  if (!draw_list) {
    return;
  }

  const float min_x = std::floor(std::min(start_screen.x, current_screen.x));
  const float max_x = std::floor(std::max(start_screen.x, current_screen.x));
  const float min_y = std::floor(std::min(start_screen.y, current_screen.y));
  const float max_y = std::floor(std::max(start_screen.y, current_screen.y));

  draw_list->AddRectFilled(ImVec2(min_x, min_y), ImVec2(max_x, max_y),
                           modeFillColor(mode));

  const ImU32 border_col = modeBorderColor(mode);
  const ImVec2 tl(min_x, min_y);
  const ImVec2 tr(max_x, min_y);
  const ImVec2 br(max_x, max_y);
  const ImVec2 bl(min_x, max_y);
  drawDashedSegment(draw_list, tl, tr, border_col, 1.5f);
  drawDashedSegment(draw_list, tr, br, border_col, 1.5f);
  drawDashedSegment(draw_list, br, bl, border_col, 1.5f);
  drawDashedSegment(draw_list, bl, tl, border_col, 1.5f);
}

void SelectionOverlay::renderLassoOverlay(
    ImDrawList *draw_list, const std::vector<glm::vec2> &points,
    const glm::vec2 &current_mouse,
    Services::Selection::SelectionOperationMode mode, bool show_handles) {
  if (!draw_list || points.empty()) {
    return;
  }

  lasso_scratch_points_.clear();
  if (lasso_scratch_points_.capacity() < points.size()) {
    lasso_scratch_points_.reserve(points.size());
  }
  for (const auto &pt : points) {
    lasso_scratch_points_.push_back(ImVec2(pt.x, pt.y));
  }

  const ImU32 stroke_col = modeBorderColor(mode);
  if (lasso_scratch_points_.size() >= 2) {
    draw_list->AddPolyline(lasso_scratch_points_.data(),
                           static_cast<int>(lasso_scratch_points_.size()),
                           stroke_col, ImDrawFlags_None, 1.5f);
  }

  const ImVec2 last_point = lasso_scratch_points_.back();
  const ImVec2 mouse_pos(current_mouse.x, current_mouse.y);
  drawDashedSegment(draw_list, last_point, mouse_pos, stroke_col, 1.25f);
  if (lasso_scratch_points_.size() >= 2) {
    const ImU32 close_col = (stroke_col & 0x00FFFFFFu) | (150u << 24);
    drawDashedSegment(draw_list, mouse_pos, lasso_scratch_points_.front(),
                      close_col, 1.0f);
  }

  if (show_handles) {
    for (const auto &pt : lasso_scratch_points_) {
      draw_list->AddCircleFilled(pt, 3.0f, stroke_col);
    }
  }

  const char *badge_text = lassoBadgeLabel(mode);
  const ImVec2 text_size = ImGui::CalcTextSize(badge_text);
  const float box_w = text_size.x + 6.0f;
  const float box_h = text_size.y + 4.0f;
  const ImVec2 clip_min = draw_list->GetClipRectMin();
  const ImVec2 clip_max = draw_list->GetClipRectMax();
  const ImVec2 badge_pos = clampBadgePos(
      glm::vec2(clip_min.x, clip_min.y),
      glm::vec2(clip_max.x - clip_min.x, clip_max.y - clip_min.y),
      current_mouse.x + 14.0f, current_mouse.y + 14.0f, box_w, box_h,
      current_mouse.y - box_h - 10.0f);
  draw_list->AddRectFilled(
      badge_pos,
      ImVec2(badge_pos.x + box_w, badge_pos.y + box_h),
      IM_COL32(0, 0, 0, 205), 2.0f);
  draw_list->AddText(ImVec2(badge_pos.x + 3.0f, badge_pos.y + 2.0f), stroke_col,
                     badge_text);
}

void SelectionOverlay::renderDragDimensions(
    ImDrawList *draw_list, const glm::vec2 &start_screen,
    const glm::vec2 &current_screen,
    const Domain::ICoordinateTransformer &camera,
    Services::Selection::SelectionOperationMode mode) {
  if (!draw_list) {
    return;
  }

  const Domain::Position start_pos = camera.screenToTile(start_screen);
  const Domain::Position end_pos = camera.screenToTile(current_screen);

  const int64_t width =
      std::abs(static_cast<int64_t>(end_pos.x) -
               static_cast<int64_t>(start_pos.x)) +
      1;
  const int64_t height =
      std::abs(static_cast<int64_t>(end_pos.y) -
               static_cast<int64_t>(start_pos.y)) +
      1;
  const int64_t total = width * height;

  std::array<char, 96> dim_buf{};
  const auto fmt_res = std::format_to_n(
      dim_buf.data(), dim_buf.size() - 1, "{}x{} ({}) {}", width, height, total,
      modeBadgeLabel(mode));
  *fmt_res.out = '\0';

  const ImVec2 text_size = ImGui::CalcTextSize(dim_buf.data(), fmt_res.out);
  const float box_w = text_size.x + 6.0f;
  const float box_h = text_size.y + 4.0f;
  const ImVec2 text_pos = clampBadgePos(
      camera.getViewportPos(), camera.getViewportSize(),
      current_screen.x + 15.0f, current_screen.y + 15.0f, box_w, box_h,
      current_screen.y - box_h - 10.0f);

  draw_list->AddRectFilled(
      text_pos,
      ImVec2(text_pos.x + box_w, text_pos.y + box_h),
      IM_COL32(0, 0, 0, 210), 2.0f);
  draw_list->AddText(ImVec2(text_pos.x + 3.0f, text_pos.y + 2.0f),
                     modeBorderColor(mode), dim_buf.data(), fmt_res.out);
}

void SelectionOverlay::renderCursorBadge(
    ImDrawList *draw_list, const glm::vec2 &cursor_screen,
    const Domain::ICoordinateTransformer &camera, std::string_view text,
    uint32_t accent_color_argb, const char *icon_glyph,
    ImTextureID swatch_tex) {
  const bool has_text = !text.empty();
  const bool has_swatch = (swatch_tex != 0);
  const bool has_icon = (icon_glyph != nullptr && icon_glyph[0] != '\0');
  if (!draw_list || (!has_text && !has_swatch && !has_icon)) {
    return;
  }
  const char *begin = has_text ? text.data() : nullptr;
  const char *end = has_text ? (begin + text.size()) : nullptr;
  const ImVec2 text_size =
      has_text ? ImGui::CalcTextSize(begin, end) : ImVec2(0.0f, 0.0f);
  const ImVec2 icon_size =
      has_icon ? ImGui::CalcTextSize(icon_glyph) : ImVec2(0.0f, 0.0f);
  constexpr float kSwatchPx = 18.0f;
  const float pad_x = has_text ? 6.0f : 4.0f;
  const float pad_y = has_text ? 4.0f : 2.0f;
  constexpr float kGap = 5.0f;

  float content_w = 0.0f;
  float content_h = 0.0f;
  auto appendItem = [&](float w, float h) {
    if (content_w > 0.0f) {
      content_w += kGap;
    }
    content_w += w;
    content_h = std::max(content_h, h);
  };
  if (has_swatch) {
    appendItem(kSwatchPx, kSwatchPx);
  }
  if (has_icon) {
    appendItem(icon_size.x, icon_size.y);
  }
  if (has_text) {
    appendItem(text_size.x, text_size.y);
  }
  const float box_w = content_w + pad_x * 2.0f;
  const float box_h = content_h + pad_y * 2.0f;
  const float offset = has_text ? 16.0f : 14.0f;
  const ImVec2 pill_pos = clampBadgePos(
      camera.getViewportPos(), camera.getViewportSize(),
      cursor_screen.x + offset, cursor_screen.y + offset, box_w, box_h,
      cursor_screen.y - box_h - 10.0f);
  const ImVec2 pill_max(pill_pos.x + box_w, pill_pos.y + box_h);
  const uint32_t r = (accent_color_argb >> 16) & 0xFFu;
  const uint32_t g = (accent_color_argb >> 8) & 0xFFu;
  const uint32_t b = accent_color_argb & 0xFFu;
  const uint32_t a = (accent_color_argb >> 24) & 0xFFu;
  const ImU32 accent = IM_COL32(r, g, b, a);

  draw_list->AddRectFilled(pill_pos, pill_max, IM_COL32(18, 22, 28, 228), 4.0f);
  draw_list->AddRect(pill_pos, pill_max, IM_COL32(r, g, b, 190), 4.0f, 0, 1.0f);

  float cursor_x = pill_pos.x + pad_x;
  const float mid_y = pill_pos.y + box_h * 0.5f;
  if (has_swatch) {
    const ImVec2 s0(std::floor(cursor_x), std::floor(mid_y - kSwatchPx * 0.5f));
    const ImVec2 s1(s0.x + kSwatchPx, s0.y + kSwatchPx);
    draw_list->AddImage(swatch_tex, s0, s1);
    draw_list->AddRect(s0, s1, IM_COL32(255, 255, 255, 90), 1.0f, 0, 1.0f);
    cursor_x += kSwatchPx + kGap;
  }
  if (has_icon) {
    draw_list->AddText(
        ImVec2(cursor_x, std::floor(mid_y - icon_size.y * 0.5f)),
        IM_COL32(238, 244, 250, 255), icon_glyph);
    cursor_x += icon_size.x + kGap;
  }
  if (has_text) {
    draw_list->AddText(
        ImVec2(cursor_x, std::floor(mid_y - text_size.y * 0.5f)), accent, begin,
        end);
  }
}

void SelectionOverlay::renderHoverTarget(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::HoverTargetInfo &hover_target,
    ImU32 outline_color, ImU32 hatch_color) {
  if (!draw_list || !hover_target.isValid()) {
    return;
  }

  const float zoom = camera.getZoom();
  const Domain::Position &pos = hover_target.entry.getPosition();
  const glm::vec2 origin = camera.tileToScreen(pos);

  const float halo_thickness = std::clamp(1.2f + zoom * 1.8f, 1.8f, 4.5f);
  const float core_thickness = std::clamp(0.75f + zoom * 0.85f, 1.0f, 2.5f);
  const bool snap_round = (zoom >= 0.75f);
  const uint8_t core_a =
      static_cast<uint8_t>((outline_color >> IM_COL32_A_SHIFT) & 0xFFu);
  const uint8_t halo_a =
      static_cast<uint8_t>((static_cast<uint32_t>(core_a) * 185u) / 255u);
  const ImU32 halo_color = IM_COL32(0, 0, 0, halo_a);
  const ImU32 core_color = outline_color;

  const auto drawSegments = [&](ImU32 color, float thickness) {
    if (!hover_target.contour_segments.empty()) {
      for (const auto &seg : hover_target.contour_segments) {
        const float x0 = origin.x + seg.x0 * zoom;
        const float y0 = origin.y + seg.y0 * zoom;
        const float x1 = origin.x + seg.x1 * zoom;
        const float y1 = origin.y + seg.y1 * zoom;
        draw_list->AddLine(
            snap_round ? ImVec2(std::round(x0), std::round(y0))
                       : ImVec2(x0, y0),
            snap_round ? ImVec2(std::round(x1), std::round(y1))
                       : ImVec2(x1, y1),
            color, thickness);
      }
      return;
    }

    const float rx0 = origin.x + hover_target.rect_min_local_px.x * zoom;
    const float ry0 = origin.y + hover_target.rect_min_local_px.y * zoom;
    const float rx1 = origin.x + hover_target.rect_max_local_px.x * zoom;
    const float ry1 = origin.y + hover_target.rect_max_local_px.y * zoom;
    const ImVec2 tl(snap_round ? std::round(rx0) : rx0,
                    snap_round ? std::round(ry0) : ry0);
    const ImVec2 tr(snap_round ? std::round(rx1) : rx1, tl.y);
    const ImVec2 br(tr.x, snap_round ? std::round(ry1) : ry1);
    const ImVec2 bl(tl.x, br.y);
    draw_list->AddLine(tl, tr, color, thickness);
    draw_list->AddLine(tr, br, color, thickness);
    draw_list->AddLine(br, bl, color, thickness);
    draw_list->AddLine(bl, tl, color, thickness);
  };

  if (hatch_color != 0 && !hover_target.hatch_segments.empty()) {
    const float hatch_thickness = std::clamp(zoom * 1.0f, 1.0f, 3.0f);
    for (const auto &seg : hover_target.hatch_segments) {
      draw_list->AddLine(
          ImVec2(origin.x + seg.x0 * zoom, origin.y + seg.y0 * zoom),
          ImVec2(origin.x + seg.x1 * zoom, origin.y + seg.y1 * zoom),
          hatch_color, hatch_thickness);
    }
  }

  drawSegments(halo_color, halo_thickness);
  drawSegments(core_color, core_thickness);

  if (pos.z != camera.getCurrentFloor()) {
    const float tag_x =
        std::floor(origin.x + hover_target.rect_min_local_px.x * zoom);
    const float tag_y =
        std::floor(origin.y + hover_target.rect_min_local_px.y * zoom);
    std::array<char, 16> floor_buf{};
    const auto fmt_res = std::format_to_n(floor_buf.data(), floor_buf.size() - 1,
                                          "Z{}", static_cast<int>(pos.z));
    *fmt_res.out = '\0';
    const ImVec2 tag_size = ImGui::CalcTextSize(floor_buf.data(), fmt_res.out);
    const float box_w = tag_size.x + 4.0f;
    const float box_h = tag_size.y + 2.0f;
    const float desired_y = tag_y - box_h - 1.0f;
    const ImVec2 tag_pos =
        clampBadgePos(camera.getViewportPos(), camera.getViewportSize(), tag_x,
                      desired_y, box_w, box_h, desired_y);
    draw_list->AddRectFilled(
        tag_pos, ImVec2(tag_pos.x + box_w, tag_pos.y + box_h),
        IM_COL32(0, 0, 0, 200), 2.0f);
    draw_list->AddText(ImVec2(tag_pos.x + 2.0f, tag_pos.y + 1.0f),
                       core_color, floor_buf.data(), fmt_res.out);
  }
}

void SelectionOverlay::renderSelectionIterative(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const ISelectionDataProvider *provider, int floor, float tile_screen_size) {
  const glm::vec2 vp_pos_vec = camera.getViewportPos(), vp_size_vec = camera.getViewportSize();
  provider->forEachEntryOnFloor(static_cast<int16_t>(floor),
      [&](const Domain::Position &pos, Domain::Selection::EntityType type) {
        if (type != Domain::Selection::EntityType::Spawn) return;
        const glm::vec2 s = camera.tileToScreen(pos);
        if (s.x + tile_screen_size < vp_pos_vec.x || s.x > vp_pos_vec.x + vp_size_vec.x ||
            s.y + tile_screen_size < vp_pos_vec.y || s.y > vp_pos_vec.y + vp_size_vec.y) return;
        drawSpawnSelectionHighlight(draw_list, s, tile_screen_size);
      });
}

void SelectionOverlay::renderSelectionViewport(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const ISelectionDataProvider *provider, int floor, float tile_screen_size) {
  const glm::vec2 vp_pos_vec = camera.getViewportPos();
  const glm::vec2 vp_size_vec = camera.getViewportSize();

  const Domain::Position top_left =
      camera.screenToTile(glm::vec2(vp_pos_vec.x, vp_pos_vec.y));
  const Domain::Position bottom_right = camera.screenToTile(glm::vec2(
      vp_pos_vec.x + vp_size_vec.x, vp_pos_vec.y + vp_size_vec.y));

  // Adjust viewport tile bounds for floor parallax relative to current_floor.
  const int current_floor = camera.getCurrentFloor();
  const float cur_off =
      FloorIterator::getFloorOffset(current_floor, current_floor);
  const float floor_off = FloorIterator::getFloorOffset(current_floor, floor);
  const int32_t shift_tiles = static_cast<int32_t>(
      std::lround((floor_off - cur_off) / Config::Rendering::TILE_SIZE));

  const int32_t start_x = top_left.x + shift_tiles - 1;
  const int32_t end_x = bottom_right.x + shift_tiles + 1;
  const int32_t start_y = top_left.y + shift_tiles - 1;
  const int32_t end_y = bottom_right.y + shift_tiles + 1;

  for (int32_t y = start_y; y <= end_y; ++y) {
    for (int32_t x = start_x; x <= end_x; ++x) {
      const Domain::Position pos(x, y, static_cast<int16_t>(floor));
      if (provider->isSpawnSelected(pos)) {
        const glm::vec2 screen_pos = camera.tileToScreen(pos);
        drawSpawnSelectionHighlight(draw_list, screen_pos, tile_screen_size);
      }
    }
  }
}

void SelectionOverlay::onSelectionChanged(
    const std::vector<Domain::Selection::SelectionEntry> & /*added*/,
    const std::vector<Domain::Selection::SelectionEntry> & /*removed*/) {
  dirty_ = true;
}

void SelectionOverlay::onSelectionCleared() { dirty_ = true; }

} // namespace Rendering
} // namespace MapEditor

