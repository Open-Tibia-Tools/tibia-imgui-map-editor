#include "Presentation/Overlays/SelectionGestureOverlay.h"

#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "UI/Utils/ImGuiTexture.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace MapEditor::Presentation {

namespace {

[[nodiscard]] const char *
modeBadgeLabel(Services::Selection::SelectionOperationMode mode) noexcept {
  switch (mode) {
  case Services::Selection::SelectionOperationMode::Add:
    return "[Add]";
  case Services::Selection::SelectionOperationMode::Subtract:
    return "[Subtract]";
  default:
    return "[Replace]";
  }
}

[[nodiscard]] const char *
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

[[nodiscard]] ImU32
modeBorderColor(Services::Selection::SelectionOperationMode mode) noexcept {
  switch (mode) {
  case Services::Selection::SelectionOperationMode::Add:
    return IM_COL32(125, 215, 255, 245);
  case Services::Selection::SelectionOperationMode::Subtract:
    return IM_COL32(255, 130, 120, 245);
  default:
    return IM_COL32(255, 255, 255, 245);
  }
}

[[nodiscard]] ImU32
modeFillColor(Services::Selection::SelectionOperationMode mode) noexcept {
  switch (mode) {
  case Services::Selection::SelectionOperationMode::Add:
    return IM_COL32(100, 185, 255, 36);
  case Services::Selection::SelectionOperationMode::Subtract:
    return IM_COL32(255, 110, 100, 36);
  default:
    return IM_COL32(255, 255, 255, 36);
  }
}

[[nodiscard]] Core::HighlightContext
gestureContextForMode(Services::Selection::SelectionOperationMode mode) noexcept {
  return (mode == Services::Selection::SelectionOperationMode::Subtract)
             ? Core::HighlightContext::DestructivePreview
             : Core::HighlightContext::CommittedSelection;
}

float drawDashedGestureSegment(ImDrawList *draw_list, ImVec2 start, ImVec2 end,
                               ImU32 color, float thickness, float dash_len,
                               float gap_len, float phase_px) {
  const float dx = end.x - start.x;
  const float dy = end.y - start.y;
  const float length = std::hypot(dx, dy);
  if (length <= 0.5f) {
    return phase_px;
  }

  const float ux = dx / length;
  const float uy = dy / length;
  const float period = std::max(1.0f, dash_len + gap_len);
  float offset = std::fmod(phase_px, period);
  if (offset < 0.0f) {
    offset += period;
  }

  float dist = -offset;
  while (dist < length) {
    const float seg_start = std::max(0.0f, dist);
    const float seg_end = std::min(length, dist + dash_len);
    if (seg_end > seg_start + 0.1f) {
      draw_list->AddLine(
          ImVec2(start.x + ux * seg_start, start.y + uy * seg_start),
          ImVec2(start.x + ux * seg_end, start.y + uy * seg_end), color,
          thickness);
    }
    dist += period;
  }
  return std::fmod(phase_px + length, period);
}

} // namespace

ImVec2 SelectionGestureOverlay::clampBadgePos(
    const glm::vec2 &vp_pos, const glm::vec2 &vp_size, float desired_x,
    float desired_y, float box_w, float box_h, float flip_above_y) noexcept {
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

void SelectionGestureOverlay::renderDragBox(
    ImDrawList *draw_list, const glm::vec2 &start_screen,
    const glm::vec2 &current_screen,
    Services::Selection::SelectionOperationMode mode,
    const Core::HighlightSettings *highlight_settings) const {
  if (!draw_list) {
    return;
  }

  const float min_x = std::floor(std::min(start_screen.x, current_screen.x));
  const float max_x = std::floor(std::max(start_screen.x, current_screen.x));
  const float min_y = std::floor(std::min(start_screen.y, current_screen.y));
  const float max_y = std::floor(std::max(start_screen.y, current_screen.y));
  const ImVec2 tl(min_x, min_y);
  const ImVec2 tr(max_x, min_y);
  const ImVec2 br(max_x, max_y);
  const ImVec2 bl(min_x, max_y);

  const bool is_modern =
      highlight_settings &&
      highlight_settings->mode == Core::HighlightMode::Modern;
  if (!is_modern) {
    draw_list->AddRectFilled(tl, br, modeFillColor(mode));
    const ImU32 border_col = modeBorderColor(mode);
    drawDashedGestureSegment(draw_list, tl, tr, border_col, 1.5f, 4.0f, 3.0f,
                             0.0f);
    drawDashedGestureSegment(draw_list, tr, br, border_col, 1.5f, 4.0f, 3.0f,
                             0.0f);
    drawDashedGestureSegment(draw_list, br, bl, border_col, 1.5f, 4.0f, 3.0f,
                             0.0f);
    drawDashedGestureSegment(draw_list, bl, tl, border_col, 1.5f, 4.0f, 3.0f,
                             0.0f);
    return;
  }

  const auto vis = resolveHighlightVisuals(highlight_settings,
                                           gestureContextForMode(mode), 1.0f);
  draw_list->AddRectFilled(tl, br, vis.marquee_fill_color);

  auto strokeRect = [&](ImU32 col, float thick) {
    float ph = 0.0f;
    ph = drawDashedGestureSegment(draw_list, tl, tr, col, thick, 6.0f, 4.0f,
                                  ph);
    ph = drawDashedGestureSegment(draw_list, tr, br, col, thick, 6.0f, 4.0f,
                                  ph);
    ph = drawDashedGestureSegment(draw_list, br, bl, col, thick, 6.0f, 4.0f,
                                  ph);
    (void)drawDashedGestureSegment(draw_list, bl, tl, col, thick, 6.0f, 4.0f,
                                   ph);
  };
  strokeRect(vis.perimeter_halo_color, vis.perimeter_halo_width_px);
  strokeRect(vis.perimeter_core_color, vis.perimeter_core_width_px);
}

void SelectionGestureOverlay::renderLassoOverlay(
    ImDrawList *draw_list, const std::vector<glm::vec2> &points,
    const glm::vec2 &current_mouse,
    Services::Selection::SelectionOperationMode mode, bool show_handles,
    const Core::HighlightSettings *highlight_settings) {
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

  const bool is_modern =
      highlight_settings &&
      highlight_settings->mode == Core::HighlightMode::Modern;
  const ImVec2 last_point = lasso_scratch_points_.back();
  const ImVec2 mouse_pos(current_mouse.x, current_mouse.y);
  ImU32 badge_col = modeBorderColor(mode);

  if (!is_modern) {
    const ImU32 stroke_col = badge_col;
    if (lasso_scratch_points_.size() >= 2) {
      draw_list->AddPolyline(lasso_scratch_points_.data(),
                             static_cast<int>(lasso_scratch_points_.size()),
                             stroke_col, 1.5f, ImDrawFlags_None);
    }
    drawDashedGestureSegment(draw_list, last_point, mouse_pos, stroke_col,
                             1.25f, 4.0f, 3.0f, 0.0f);
    if (lasso_scratch_points_.size() >= 2) {
      const ImU32 close_col = (stroke_col & 0x00FFFFFFu) | (150u << 24);
      drawDashedGestureSegment(draw_list, mouse_pos,
                               lasso_scratch_points_.front(), close_col, 1.0f,
                               4.0f, 3.0f, 0.0f);
    }
    if (show_handles) {
      for (const auto &pt : lasso_scratch_points_) {
        draw_list->AddCircleFilled(pt, 3.0f, stroke_col);
      }
    }
  } else {
    const auto vis = resolveHighlightVisuals(highlight_settings,
                                             gestureContextForMode(mode), 1.0f);
    badge_col = vis.outline_color;
    if (lasso_scratch_points_.size() >= 2) {
      draw_list->AddPolyline(lasso_scratch_points_.data(),
                             static_cast<int>(lasso_scratch_points_.size()),
                             vis.perimeter_halo_color,
                             vis.perimeter_halo_width_px, ImDrawFlags_None);
      draw_list->AddPolyline(lasso_scratch_points_.data(),
                             static_cast<int>(lasso_scratch_points_.size()),
                             vis.perimeter_core_color,
                             vis.perimeter_core_width_px, ImDrawFlags_None);
    }
    drawDashedGestureSegment(draw_list, last_point, mouse_pos,
                             vis.perimeter_halo_color,
                             vis.perimeter_halo_width_px, 6.0f, 4.0f, 0.0f);
    drawDashedGestureSegment(draw_list, last_point, mouse_pos,
                             vis.perimeter_core_color,
                             vis.perimeter_core_width_px, 6.0f, 4.0f, 0.0f);
    if (lasso_scratch_points_.size() >= 2) {
      const ImU32 close_halo =
          (vis.perimeter_halo_color & 0x00FFFFFFu) | (140u << 24);
      const ImU32 close_core =
          (vis.perimeter_core_color & 0x00FFFFFFu) | (165u << 24);
      drawDashedGestureSegment(draw_list, mouse_pos,
                               lasso_scratch_points_.front(), close_halo,
                               vis.perimeter_halo_width_px * 0.85f, 6.0f, 4.0f,
                               0.0f);
      drawDashedGestureSegment(draw_list, mouse_pos,
                               lasso_scratch_points_.front(), close_core,
                               vis.perimeter_core_width_px * 0.85f, 6.0f, 4.0f,
                               0.0f);
    }
    if (show_handles) {
      for (const auto &pt : lasso_scratch_points_) {
        draw_list->AddCircleFilled(pt, 4.0f, vis.perimeter_halo_color);
        draw_list->AddCircleFilled(pt, 2.75f, vis.perimeter_core_color);
      }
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
      badge_pos, ImVec2(badge_pos.x + box_w, badge_pos.y + box_h),
      IM_COL32(0, 0, 0, 205), 2.0f);
  draw_list->AddText(ImVec2(badge_pos.x + 3.0f, badge_pos.y + 2.0f), badge_col,
                     badge_text);
}

void SelectionGestureOverlay::renderDragDimensions(
    ImDrawList *draw_list, const glm::vec2 &start_screen,
    const glm::vec2 &current_screen,
    const Domain::ICoordinateTransformer &camera,
    Services::Selection::SelectionOperationMode mode,
    const Core::HighlightSettings *highlight_settings) const {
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

  ImU32 badge_col = modeBorderColor(mode);
  if (highlight_settings &&
      highlight_settings->mode == Core::HighlightMode::Modern) {
    badge_col =
        resolveHighlightVisuals(highlight_settings, gestureContextForMode(mode),
                                camera.getZoom())
            .outline_color;
  }

  draw_list->AddRectFilled(
      text_pos, ImVec2(text_pos.x + box_w, text_pos.y + box_h),
      IM_COL32(0, 0, 0, 210), 2.0f);
  draw_list->AddText(ImVec2(text_pos.x + 3.0f, text_pos.y + 2.0f), badge_col,
                     dim_buf.data(), fmt_res.out);
}

void SelectionGestureOverlay::renderCursorBadge(
    ImDrawList *draw_list, const glm::vec2 &cursor_screen,
    const Domain::ICoordinateTransformer &camera, std::string_view text,
    uint32_t accent_color_argb, const char *icon_glyph,
    Core::TextureHandle swatch_tex) const {
  const bool has_text = !text.empty();
  const bool has_swatch = swatch_tex.isValid();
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
    if (content_w > 0.0f) content_w += kGap;
    content_w += w;
    content_h = std::max(content_h, h);
  };
  if (has_swatch) appendItem(kSwatchPx, kSwatchPx);
  if (has_icon) appendItem(icon_size.x, icon_size.y);
  if (has_text) appendItem(text_size.x, text_size.y);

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
  draw_list->AddRect(pill_pos, pill_max, IM_COL32(r, g, b, 190), 4.0f, 1.0f,
                     ImDrawFlags_None);

  float cursor_x = pill_pos.x + pad_x;
  const float mid_y = pill_pos.y + box_h * 0.5f;
  if (has_swatch) {
    const ImVec2 s0(std::floor(cursor_x), std::floor(mid_y - kSwatchPx * 0.5f));
    const ImVec2 s1(s0.x + kSwatchPx, s0.y + kSwatchPx);
    UI::addImageNearest(draw_list, swatch_tex, s0, s1);
    draw_list->AddRect(s0, s1, IM_COL32(255, 255, 255, 90), 1.0f, 1.0f,
                       ImDrawFlags_None);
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

} // namespace MapEditor::Presentation
