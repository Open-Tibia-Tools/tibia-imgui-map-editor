#include "Presentation/Overlays/SelectionOverlay.h"

#include "Application/Selection/SpriteContourBuilder.h"
#include "Core/Config.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Visibility/FloorIterator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace MapEditor {
namespace Rendering {

namespace {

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
        Config::Colors::TILE_SELECT_BORDER, 0.0f, 2.0f, ImDrawFlags_None);
  }
}

} // namespace

void SelectionOverlay::render(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const ISelectionDataProvider *provider, bool show_all_floors,
    Core::FloorVisibilityMode floor_visibility_mode,
    const Core::HighlightSettings *highlight_settings) {
  if (highlight_settings &&
      highlight_settings->mode == Core::HighlightMode::Modern) {
    return;
  }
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
    Services::Selection::SelectionOperationMode mode,
    const Core::HighlightSettings *highlight_settings) {
  gesture_overlay_.renderDragBox(draw_list, start_screen, current_screen, mode,
                                 highlight_settings);
}

void SelectionOverlay::renderLassoOverlay(
    ImDrawList *draw_list, const std::vector<glm::vec2> &points,
    const glm::vec2 &current_mouse,
    Services::Selection::SelectionOperationMode mode, bool show_handles,
    const Core::HighlightSettings *highlight_settings) {
  gesture_overlay_.renderLassoOverlay(draw_list, points, current_mouse, mode,
                                      show_handles, highlight_settings);
}

void SelectionOverlay::renderDragDimensions(
    ImDrawList *draw_list, const glm::vec2 &start_screen,
    const glm::vec2 &current_screen,
    const Domain::ICoordinateTransformer &camera,
    Services::Selection::SelectionOperationMode mode,
    const Core::HighlightSettings *highlight_settings) {
  gesture_overlay_.renderDragDimensions(draw_list, start_screen, current_screen,
                                        camera, mode, highlight_settings);
}

void SelectionOverlay::renderCursorBadge(
    ImDrawList *draw_list, const glm::vec2 &cursor_screen,
    const Domain::ICoordinateTransformer &camera, std::string_view text,
    uint32_t accent_color_argb, const char *icon_glyph,
    Core::TextureHandle swatch_tex) {
  gesture_overlay_.renderCursorBadge(draw_list, cursor_screen, camera, text,
                                     accent_color_argb, icon_glyph, swatch_tex);
}

void SelectionOverlay::renderMagicWandPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::MagicWandPreview &preview,
    const glm::vec2 &mouse_screen,
    const Core::HighlightSettings *highlight_settings) {
  magic_wand_bucket_overlay_.renderMagicWandPreview(
      draw_list, camera, preview, mouse_screen, highlight_settings,
      gesture_overlay_);
}

void SelectionOverlay::renderBucketPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::BucketPreviewData &preview,
    const Core::HighlightSettings *highlight_settings) {
  magic_wand_bucket_overlay_.renderBucketPreview(draw_list, camera, preview,
                                                 highlight_settings);
}

void SelectionOverlay::renderBucketPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::BucketPreviewData &preview,
    const Presentation::SilhouetteOverlayStyle &style, bool draw_outline) {
  magic_wand_bucket_overlay_.renderBucketPreview(draw_list, camera, preview,
                                                 style, draw_outline);
}

void SelectionOverlay::renderBucketPreview(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::BucketPreviewData &preview, ImU32 outline_color,
    ImU32 hatch_color, ImU32 wash_color, bool draw_outline) {
  magic_wand_bucket_overlay_.renderBucketPreview(draw_list, camera, preview,
                                                 outline_color, hatch_color,
                                                 wash_color, draw_outline);
}

void SelectionOverlay::renderHoverTarget(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::HoverTargetInfo &hover_target,
    const Core::HighlightSettings *highlight_settings,
    const Services::Selection::UnifiedMaskData *hover_mask) {
  if (!draw_list || !hover_target.isValid()) {
    return;
  }

  const float zoom = camera.getZoom();
  if (!(zoom > 0.0f)) {
    return;
  }

  const auto vis = Presentation::resolveHighlightVisuals(
      highlight_settings, Core::HighlightContext::HoverTarget, zoom);
  const Domain::Position &pos = hover_target.entry.getPosition();
  const glm::vec2 origin = camera.tileToScreen(pos);

  const Services::Selection::UnifiedMaskData *effective_mask =
      (hover_mask && hover_mask->isValid())
          ? hover_mask
          : (hover_target.mask.isValid() ? &hover_target.mask : nullptr);
  bool rendered_gpu = false;
  if (effective_mask && isGpuSilhouetteAvailable()) {
    Presentation::SilhouetteOverlayStyle hover_style =
        Presentation::makeSilhouetteOverlayStyle(vis);
    if (!(hover_style.hatch_period_world_px > 0.0f)) {
      hover_style.hatch_period_world_px = static_cast<float>(
          AppLogic::SpriteContourBuilder::computeHatchPeriodPx(zoom));
    }
    rendered_gpu = Presentation::submitUnifiedSilhouetteMask(
        draw_list, camera, *effective_mask, *silhouette_pipeline_,
        hover_mask_texture_, hover_upload_tracker_, *silhouette_queue_,
        hover_style);
  }

  if (!rendered_gpu) {
    const bool snap_round = (zoom >= 0.75f);
    const glm::vec2 vp_pos = camera.getViewportPos();
    const glm::vec2 vp_size = camera.getViewportSize();
    const auto drawSegments = [&](ImU32 color, float thickness) {
      if (color == 0u || thickness <= 0.0f) return;
      if (!hover_target.contour_segments.empty()) {
        Presentation::drawCpuSilhouetteSegments(
            draw_list, origin, zoom, hover_target.contour_segments, color,
            thickness, snap_round, vp_pos, vp_size);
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

    if (vis.hatch_color != 0u && !hover_target.hatch_segments.empty()) {
      Presentation::drawCpuSilhouetteSegments(
          draw_list, origin, zoom, hover_target.hatch_segments, vis.hatch_color,
          vis.hatch_width_px, false, vp_pos, vp_size);
    }

    drawSegments(vis.halo_color, vis.halo_width_px);
    drawSegments(vis.outline_color, vis.core_width_px);
  }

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
    const ImVec2 tag_pos = Presentation::SelectionGestureOverlay::clampBadgePos(
        camera.getViewportPos(), camera.getViewportSize(), tag_x, desired_y,
        box_w, box_h, desired_y);
    draw_list->AddRectFilled(
        tag_pos, ImVec2(tag_pos.x + box_w, tag_pos.y + box_h),
        IM_COL32(0, 0, 0, 200), 2.0f);
    draw_list->AddText(ImVec2(tag_pos.x + 2.0f, tag_pos.y + 1.0f),
                       vis.outline_color, floor_buf.data(), fmt_res.out);
  }
}

void SelectionOverlay::renderSelectionIterative(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const ISelectionDataProvider *provider, int floor, float tile_screen_size) {
  const glm::vec2 vp_pos_vec = camera.getViewportPos();
  const glm::vec2 vp_size_vec = camera.getViewportSize();
  provider->forEachEntryOnFloor(
      static_cast<int16_t>(floor),
      [&](const Domain::Position &pos, Domain::Selection::EntityType type) {
        if (type != Domain::Selection::EntityType::Spawn) return;
        const glm::vec2 s = camera.tileToScreen(pos);
        if (s.x + tile_screen_size < vp_pos_vec.x ||
            s.x > vp_pos_vec.x + vp_size_vec.x ||
            s.y + tile_screen_size < vp_pos_vec.y ||
            s.y > vp_pos_vec.y + vp_size_vec.y) {
          return;
        }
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
    const std::vector<Domain::Selection::SelectionEntry> &,
    const std::vector<Domain::Selection::SelectionEntry> &) {
  dirty_ = true;
}

void SelectionOverlay::onSelectionCleared() { dirty_ = true; }

} // namespace Rendering
} // namespace MapEditor
