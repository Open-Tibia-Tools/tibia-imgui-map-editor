#include "Presentation/Overlays/SilhouetteImGuiBridge.h"

#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <algorithm>
#include <cmath>

namespace MapEditor::Presentation {

void SilhouetteMaskUploadTracker::reset() noexcept {
  last_rev = 0;
  last_min_x = 0;
  last_min_y = 0;
  last_step = 0;
  last_w = 0;
  last_h = 0;
  last_ptr = nullptr;
}

bool SilhouetteMaskUploadTracker::needsUpload(
    const Services::Selection::UnifiedMaskData &mask,
    bool texture_has_mask) const noexcept {
  if (!mask.isValid()) {
    return false;
  }
  // Note: mask.origin affects screen/world-min uniforms only, never R8_UNORM
  // texel content — omitting it enables true 0-upload rigid Paste/Drag moves.
  return !texture_has_mask || mask.revision == 0u ||
         mask.revision != last_rev || mask.min_x != last_min_x ||
         mask.min_y != last_min_y || mask.step != last_step ||
         mask.width != last_w || mask.height != last_h ||
         mask.packed_r8.data() != last_ptr;
}

bool SilhouetteMaskUploadTracker::syncAndUpload(
    Rendering::SilhouetteMaskTexture &mask_texture,
    const Services::Selection::UnifiedMaskData &mask,
    Rendering::GpuFrameContext *frame_ctx) {
  if (!mask.isValid()) {
    return false;
  }
  if (needsUpload(mask, mask_texture.hasMask())) {
    ++upload_seq;
    last_rev = mask.revision;
    last_min_x = mask.min_x;
    last_min_y = mask.min_y;
    last_step = mask.step;
    last_w = mask.width;
    last_h = mask.height;
    last_ptr = mask.packed_r8.data();
  }
  if (frame_ctx == nullptr) {
    return false;
  }
  return mask_texture.uploadMask(*frame_ctx, mask.width, mask.height,
                                 mask.packed_r8.data(), upload_seq);
}

SilhouetteOverlayStyle
makeSilhouetteOverlayStyle(const HighlightOverlayVisuals &visuals,
                           bool allow_hatch) noexcept {
  return SilhouetteOverlayStyle{
      .outline_color = visuals.outline_color,
      .halo_color = visuals.halo_color,
      .hatch_color = allow_hatch ? visuals.hatch_color : 0u,
      .wash_color = visuals.wash_color,
      .halo_width_px = visuals.halo_width_px,
      .core_width_px = visuals.core_width_px,
      .hatch_width_px = visuals.hatch_width_px,
      .hatch_period_world_px = visuals.hatch_period_world_px,
      .max_search_radius = visuals.max_search_radius,
  };
}

glm::vec4 imCol32ToVec4(ImU32 col) noexcept {
  return {static_cast<float>((col >> IM_COL32_R_SHIFT) & 0xFFu) / 255.0f,
          static_cast<float>((col >> IM_COL32_G_SHIFT) & 0xFFu) / 255.0f,
          static_cast<float>((col >> IM_COL32_B_SHIFT) & 0xFFu) / 255.0f,
          static_cast<float>((col >> IM_COL32_A_SHIFT) & 0xFFu) / 255.0f};
}

void drawCpuSilhouetteSegments(
    ImDrawList *draw_list, const glm::vec2 &origin, float zoom,
    std::span<const Services::Selection::ContourSegment> segments, ImU32 color,
    float thickness, bool snap_round, const glm::vec2 &vp_pos,
    const glm::vec2 &vp_size) {
  if (!draw_list || segments.empty() || color == 0u || !(thickness > 0.0f) ||
      !(zoom > 0.0f)) {
    return;
  }
  const bool cull = (vp_size.x > 0.0f && vp_size.y > 0.0f);
  const float vp_x0 = vp_pos.x;
  const float vp_y0 = vp_pos.y;
  const float vp_x1 = vp_pos.x + vp_size.x;
  const float vp_y1 = vp_pos.y + vp_size.y;
  for (const auto &seg : segments) {
    const float x0 = origin.x + seg.x0 * zoom;
    const float y0 = origin.y + seg.y0 * zoom;
    const float x1 = origin.x + seg.x1 * zoom;
    const float y1 = origin.y + seg.y1 * zoom;
    if (cull && (std::max(x0, x1) < vp_x0 || std::min(x0, x1) > vp_x1 ||
                 std::max(y0, y1) < vp_y0 || std::min(y0, y1) > vp_y1)) {
      continue;
    }
    draw_list->AddLine(
        snap_round ? ImVec2(std::round(x0), std::round(y0)) : ImVec2(x0, y0),
        snap_round ? ImVec2(std::round(x1), std::round(y1)) : ImVec2(x1, y1),
        color, thickness);
  }
}

void silhouetteOverlayCallback(const ImDrawList * /*parent*/,
                               const ImDrawCmd *cmd) {
  if (!cmd) {
    return;
  }
  const auto *payload =
      static_cast<const SilhouetteCbPayload *>(cmd->UserCallbackData);
  if (!payload || !payload->pipeline || !payload->pipeline->isInitialized() ||
      !payload->mask_texture || !payload->mask_texture->hasMask() ||
      !payload->frame_ctx) {
    return;
  }
  ImDrawData *dd = ImGui::GetDrawData();
  if (!dd || dd->DisplaySize.x <= 0.0f || dd->DisplaySize.y <= 0.0f) {
    return;
  }

  Rendering::SilhouetteDrawParams dp = payload->params;
  dp.display_pos_px = {dd->DisplayPos.x, dd->DisplayPos.y};
  dp.display_size_px = {dd->DisplaySize.x, dd->DisplaySize.y};
  dp.fb_scale = {dd->FramebufferScale.x, dd->FramebufferScale.y};
  dp.fb_size_px = {
      static_cast<int>(std::lround(dp.display_size_px.x * dp.fb_scale.x)),
      static_cast<int>(std::lround(dp.display_size_px.y * dp.fb_scale.y))};
  dp.scissor_screen_px = {
      static_cast<int>(std::floor(
          std::max(static_cast<float>(payload->params.scissor_screen_px.x),
                   cmd->ClipRect.x))),
      static_cast<int>(std::floor(
          std::max(static_cast<float>(payload->params.scissor_screen_px.y),
                   cmd->ClipRect.y))),
      static_cast<int>(std::ceil(
          std::min(static_cast<float>(payload->params.scissor_screen_px.z),
                   cmd->ClipRect.z))),
      static_cast<int>(std::ceil(
          std::min(static_cast<float>(payload->params.scissor_screen_px.w),
                   cmd->ClipRect.w)))};

  payload->pipeline->recordImGuiCallback(*payload->frame_ctx,
                                         *payload->mask_texture, dp);
}

void submitSilhouetteOverlayCallback(ImDrawList *draw_list,
                                     SilhouetteCbPayload &payload) {
  if (!draw_list || !payload.pipeline || !payload.mask_texture) {
    return;
  }
  draw_list->AddCallback(&silhouetteOverlayCallback, &payload);
  const ImDrawCallback reset_cb =
      ImGui::GetPlatformIO().DrawCallback_ResetRenderState;
  draw_list->AddCallback(
      reset_cb != nullptr ? reset_cb : ImDrawCallback_ResetRenderState,
      nullptr);
}

bool submitUnifiedSilhouetteMask(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::UnifiedMaskData &mask,
    Rendering::SilhouetteOverlayRenderer &pipeline,
    Rendering::SilhouetteMaskTexture &mask_texture,
    SilhouetteMaskUploadTracker &tracker, SilhouetteSubmissionQueue &queue,
    const SilhouetteOverlayStyle &style,
    Rendering::GpuFrameContext *frame_ctx) {
  Rendering::GpuFrameContext *effective_ctx =
      frame_ctx ? frame_ctx : queue.frameContext();
  if (!draw_list || !mask.isValid() || !pipeline.isInitialized() ||
      effective_ctx == nullptr) {
    return false;
  }
  const float zoom = camera.getZoom();
  if (!(zoom > 0.0f) ||
      !tracker.syncAndUpload(mask_texture, mask, effective_ctx)) {
    return false;
  }

  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const float vp_max_x = vp_pos.x + vp_size.x;
  const float vp_max_y = vp_pos.y + vp_size.y;
  const glm::vec2 mask_origin_screen =
      camera.tileToScreen(mask.origin) +
      glm::vec2(static_cast<float>(mask.min_x), static_cast<float>(mask.min_y)) *
          zoom;

  const float pad = style.halo_width_px * 0.5f + 1.5f;
  const float qx0 = std::max(
      vp_pos.x,
      mask_origin_screen.x +
          (mask.min_local_px.x - static_cast<float>(mask.min_x)) * zoom - pad);
  const float qy0 = std::max(
      vp_pos.y,
      mask_origin_screen.y +
          (mask.min_local_px.y - static_cast<float>(mask.min_y)) * zoom - pad);
  const float qx1 = std::min(
      vp_max_x,
      mask_origin_screen.x +
          (mask.max_local_px.x - static_cast<float>(mask.min_x)) * zoom + pad);
  const float qy1 = std::min(
      vp_max_y,
      mask_origin_screen.y +
          (mask.max_local_px.y - static_cast<float>(mask.min_y)) * zoom + pad);
  if (qx1 <= qx0 || qy1 <= qy0) {
    return false;
  }

  Rendering::SilhouetteDrawParams dp{};
  dp.quad_screen_px = {qx0, qy0, qx1, qy1};
  dp.scissor_screen_px = {
      static_cast<int>(std::floor(vp_pos.x)),
      static_cast<int>(std::floor(vp_pos.y)),
      static_cast<int>(std::ceil(vp_max_x)),
      static_cast<int>(std::ceil(vp_max_y))};
  dp.mask_origin_screen_px = mask_origin_screen;
  dp.mask_world_min_px = {
      static_cast<float>(mask.origin.x) * Config::Rendering::TILE_SIZE +
          static_cast<float>(mask.min_x),
      static_cast<float>(mask.origin.y) * Config::Rendering::TILE_SIZE +
          static_cast<float>(mask.min_y)};
  dp.zoom = zoom;
  dp.step_world_px = static_cast<float>(mask.step);
  dp.wash_color = imCol32ToVec4(style.wash_color);
  dp.hatch_color = imCol32ToVec4(style.hatch_color);
  dp.hatch_period_world_px = style.hatch_period_world_px;
  dp.hatch_width_px = style.hatch_width_px;
  dp.halo_color = imCol32ToVec4(style.halo_color);
  dp.core_color = imCol32ToVec4(style.outline_color);
  dp.halo_width_px = style.halo_width_px;
  dp.core_width_px = style.core_width_px;
  dp.max_search_radius = style.max_search_radius;

  SilhouetteCbPayload &payload = queue.enqueue(
      SilhouetteCbPayload{&pipeline, &mask_texture, effective_ctx, dp});
  submitSilhouetteOverlayCallback(draw_list, payload);
  return true;
}

// ============================================================================
// Unified GPU Tile-Mask Overlay Bridge
// ============================================================================

TileMaskOverlayStyle
makeTileMaskOverlayStyle(const HighlightOverlayVisuals &visuals,
                         bool allow_hatch, float outset_px) noexcept {
  return TileMaskOverlayStyle{
      .outline_color = visuals.outline_color,
      .halo_color = visuals.halo_color,
      .hatch_color = allow_hatch ? visuals.hatch_color : 0u,
      .wash_color = visuals.wash_color,
      .halo_width_px = visuals.halo_width_px,
      .core_width_px = visuals.core_width_px,
      .hatch_width_px = visuals.hatch_width_px,
      .hatch_period_world_px = visuals.hatch_period_world_px,
      .outset_px = outset_px,
      .non_active_floor_alpha = 0.55f,
      .max_search_radius = 8,
  };
}

void tileMaskOverlayCallback(const ImDrawList * /*parent*/,
                             const ImDrawCmd *cmd) {
  if (!cmd) {
    return;
  }
  const auto *payload =
      static_cast<const TileMaskCbPayload *>(cmd->UserCallbackData);
  if (!payload || !payload->pipeline || !payload->pipeline->isInitialized() ||
      !payload->gpu_buffer || !payload->gpu_buffer->hasGpuBuffers() ||
      !payload->frame_ctx) {
    return;
  }
  ImDrawData *dd = ImGui::GetDrawData();
  if (!dd || dd->DisplaySize.x <= 0.0f || dd->DisplaySize.y <= 0.0f) {
    return;
  }

  Rendering::TileMaskDrawParams dp = payload->params;
  dp.display_pos_px = {dd->DisplayPos.x, dd->DisplayPos.y};
  dp.display_size_px = {dd->DisplaySize.x, dd->DisplaySize.y};
  dp.fb_scale = {dd->FramebufferScale.x, dd->FramebufferScale.y};
  dp.fb_size_px = {
      static_cast<int>(std::lround(dp.display_size_px.x * dp.fb_scale.x)),
      static_cast<int>(std::lround(dp.display_size_px.y * dp.fb_scale.y))};
  dp.scissor_screen_px = {
      static_cast<int>(std::floor(
          std::max(static_cast<float>(payload->params.scissor_screen_px.x),
                   cmd->ClipRect.x))),
      static_cast<int>(std::floor(
          std::max(static_cast<float>(payload->params.scissor_screen_px.y),
                   cmd->ClipRect.y))),
      static_cast<int>(std::ceil(
          std::min(static_cast<float>(payload->params.scissor_screen_px.z),
                   cmd->ClipRect.z))),
      static_cast<int>(std::ceil(
          std::min(static_cast<float>(payload->params.scissor_screen_px.w),
                   cmd->ClipRect.w)))};

  payload->pipeline->recordImGuiCallback(*payload->frame_ctx,
                                         *payload->gpu_buffer, dp);
}

void submitTileMaskOverlayCallback(ImDrawList *draw_list,
                                   TileMaskCbPayload &payload) {
  if (!draw_list || !payload.pipeline || !payload.gpu_buffer) {
    return;
  }
  draw_list->AddCallback(&tileMaskOverlayCallback, &payload);
  const ImDrawCallback reset_cb =
      ImGui::GetPlatformIO().DrawCallback_ResetRenderState;
  draw_list->AddCallback(
      reset_cb != nullptr ? reset_cb : ImDrawCallback_ResetRenderState,
      nullptr);
}

bool submitTileMaskOverlay(const TileMaskOverlaySubmitInput &input) {
  if (!input.draw_list || !input.camera || !input.mask || input.mask->empty() ||
      !input.pipeline || !input.pipeline->isInitialized() ||
      !input.gpu_buffer || !input.queue) {
    return false;
  }
  Rendering::GpuFrameContext *effective_ctx =
      input.frame_ctx ? input.frame_ctx : input.queue->frameContext();
  if (effective_ctx == nullptr) {
    return false;
  }
  const float zoom = input.camera->getZoom();
  if (!(zoom > 0.0f) || !std::isfinite(zoom)) {
    return false;
  }

  const glm::vec2 vp_pos = input.camera->getViewportPos();
  const glm::vec2 vp_size = input.camera->getViewportSize();
  if (!(vp_size.x > 0.0f && vp_size.y > 0.0f)) {
    return false;
  }
  const float vp_max_x = vp_pos.x + vp_size.x;
  const float vp_max_y = vp_pos.y + vp_size.y;
  const float tile_px = Config::Rendering::TILE_SIZE * zoom;

  const glm::ivec2 mask_origin_xy =
      input.is_world_space ? glm::ivec2{0, 0}
                           : glm::ivec2{input.origin.x, input.origin.y};

  const int16_t vis_min_z =
      std::min(input.visible_start_z, input.visible_end_z);
  const int16_t vis_max_z =
      std::max(input.visible_start_z, input.visible_end_z);

  (void)input.gpu_buffer->sync(*effective_ctx, *input.mask);
  if (!input.gpu_buffer->hasActiveFloors()) {
    return false;
  }

  const float max_stroke_w =
      std::max(input.style.halo_width_px, input.style.core_width_px);
  const float pad =
      std::max(0.0f, input.style.outset_px) + 0.5f * max_stroke_w + 1.5f;

  const glm::vec4 base_wash = imCol32ToVec4(input.style.wash_color);
  const glm::vec4 base_hatch = imCol32ToVec4(input.style.hatch_color);
  const glm::vec4 base_halo = imCol32ToVec4(input.style.halo_color);
  const glm::vec4 base_core = imCol32ToVec4(input.style.outline_color);

  auto scaleAlpha = [](glm::vec4 c, float factor) noexcept {
    c.a *= factor;
    return c;
  };

  bool submitted_any = false;
  for (const Rendering::TileMaskFloorSlice &slice : input.gpu_buffer->floors()) {
    if (!slice.isValid()) {
      continue;
    }
    const int world_z_i = input.is_world_space
                              ? static_cast<int>(slice.mask_floor_z)
                              : (static_cast<int>(input.origin.z) +
                                 static_cast<int>(slice.mask_floor_z));
    if (world_z_i < Config::Map::MIN_FLOOR ||
        world_z_i > Config::Map::MAX_FLOOR || world_z_i < vis_min_z ||
        world_z_i > vis_max_z) {
      continue;
    }
    const int16_t world_z = static_cast<int16_t>(world_z_i);

    const Domain::Position min_world{slice.mask_min_x + mask_origin_xy.x,
                                     slice.mask_min_y + mask_origin_xy.y,
                                     world_z};
    const glm::vec2 tl_screen = input.camera->tileToScreen(min_world);
    const float span_w =
        static_cast<float>(slice.mask_max_x - slice.mask_min_x + 1) * tile_px;
    const float span_h =
        static_cast<float>(slice.mask_max_y - slice.mask_min_y + 1) * tile_px;

    const float qx0 = std::max(vp_pos.x, tl_screen.x - pad);
    const float qy0 = std::max(vp_pos.y, tl_screen.y - pad);
    const float qx1 = std::min(vp_max_x, tl_screen.x + span_w + pad);
    const float qy1 = std::min(vp_max_y, tl_screen.y + span_h + pad);
    if (qx1 <= qx0 || qy1 <= qy0) {
      continue;
    }

    const Domain::Position ref_world{
        slice.page_min_cx * Domain::Chunk::SIZE + mask_origin_xy.x,
        slice.page_min_cy * Domain::Chunk::SIZE + mask_origin_xy.y, world_z};
    const float a_scale =
        (world_z == input.active_floor) ? 1.0f
                                        : input.style.non_active_floor_alpha;

    Rendering::TileMaskDrawParams dp{};
    dp.quad_screen_px = {qx0, qy0, qx1, qy1};
    dp.scissor_screen_px = {
        static_cast<int>(std::floor(vp_pos.x)),
        static_cast<int>(std::floor(vp_pos.y)),
        static_cast<int>(std::ceil(vp_max_x)),
        static_cast<int>(std::ceil(vp_max_y))};
    dp.ref_tile_screen_px = input.camera->tileToScreen(ref_world);
    dp.page_min_chunk = {slice.page_min_cx, slice.page_min_cy};
    dp.page_grid_size = {slice.page_grid_w, slice.page_grid_h};
    dp.mask_origin_tile = mask_origin_xy;
    dp.map_bounds_tiles = input.map_bounds_tiles;
    dp.page_table_offset = slice.page_table_offset;
    dp.zoom = zoom;
    dp.wash_color = scaleAlpha(base_wash, a_scale);
    dp.hatch_color = scaleAlpha(base_hatch, a_scale);
    dp.hatch_period_world_px = input.style.hatch_period_world_px;
    dp.hatch_width_px = input.style.hatch_width_px;
    dp.halo_color = scaleAlpha(base_halo, a_scale);
    dp.core_color = scaleAlpha(base_core, a_scale);
    dp.halo_width_px = input.style.halo_width_px;
    dp.core_width_px = input.style.core_width_px;
    dp.outset_px = input.style.outset_px;
    dp.max_search_radius = input.style.max_search_radius;

    TileMaskCbPayload &payload = input.queue->enqueue(
        TileMaskCbPayload{input.pipeline, input.gpu_buffer, effective_ctx, dp});
    submitTileMaskOverlayCallback(input.draw_list, payload);
    submitted_any = true;
  }

  return submitted_any;
}

} // namespace MapEditor::Presentation
