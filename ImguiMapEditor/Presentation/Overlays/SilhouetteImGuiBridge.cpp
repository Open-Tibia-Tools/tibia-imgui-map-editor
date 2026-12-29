#include "Presentation/Overlays/SilhouetteImGuiBridge.h"

#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <algorithm>
#include <cmath>

namespace MapEditor::Presentation {

void SilhouetteSubmissionQueue::beginFrame(
    Rendering::GpuFrameContext *frame_ctx) noexcept {
  payloads_.clear();
  frame_ctx_ = frame_ctx;
  last_frame_ = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -1;
}

SilhouetteCbPayload &SilhouetteSubmissionQueue::enqueue(
    const Rendering::SilhouetteOverlayRenderer &pipeline,
    const Rendering::SilhouetteMaskTexture &mask_texture,
    const Rendering::SilhouetteDrawParams &params,
    const Rendering::GpuFrameContext *frame_ctx) {
  if (!ImGui::GetCurrentContext()) {
    // Without an active ImGui frame counter, clear before enqueue so headless
    // callers never leak payloads unboundedly.
    payloads_.clear();
    last_frame_ = -1;
  } else {
    const int frame = ImGui::GetFrameCount();
    if (frame != last_frame_) {
      payloads_.clear();
      last_frame_ = frame;
    }
  }
  return payloads_.emplace_back(SilhouetteCbPayload{
      &pipeline, &mask_texture, frame_ctx ? frame_ctx : frame_ctx_, params});
}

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

  SilhouetteCbPayload &payload =
      queue.enqueue(pipeline, mask_texture, dp, effective_ctx);
  submitSilhouetteOverlayCallback(draw_list, payload);
  return true;
}

bool submitOrDrawSilhouetteLayer(const SilhouetteLayerRenderInput &input) {
  if (!input.draw_list || !input.camera || !(input.zoom > 0.0f)) {
    return false;
  }
  const bool has_valid_mask = input.mask != nullptr && input.mask->isValid();
  if (input.gpu_ok && has_valid_mask && input.pipeline && input.mask_texture &&
      input.tracker && input.queue &&
      submitUnifiedSilhouetteMask(
          input.draw_list, *input.camera, *input.mask, *input.pipeline,
          *input.mask_texture, *input.tracker, *input.queue, input.style,
          input.frame_ctx)) {
    return true;
  }
  if (input.contour_segments.empty()) {
    return false;
  }

  const glm::vec2 vp_pos = input.camera->getViewportPos();
  const glm::vec2 vp_size = input.camera->getViewportSize();
  const glm::vec2 origin = input.camera->tileToScreen(
      has_valid_mask ? input.mask->origin : input.fallback_origin);
  const bool snap_round = (input.zoom >= 0.75f);

  if (input.style.hatch_color != 0u && !input.hatch_segments.empty()) {
    drawCpuSilhouetteSegments(input.draw_list, origin, input.zoom,
                              input.hatch_segments, input.style.hatch_color,
                              input.style.hatch_width_px, false, vp_pos,
                              vp_size);
  }
  drawCpuSilhouetteSegments(input.draw_list, origin, input.zoom,
                            input.contour_segments, input.style.halo_color,
                            input.style.halo_width_px, snap_round, vp_pos,
                            vp_size);
  drawCpuSilhouetteSegments(input.draw_list, origin, input.zoom,
                            input.contour_segments, input.style.outline_color,
                            input.style.core_width_px, snap_round, vp_pos,
                            vp_size);
  return true;
}

} // namespace MapEditor::Presentation
