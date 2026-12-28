#include "Presentation/Overlays/SilhouetteImGuiBridge.h"

#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <glad/glad.h>

namespace MapEditor::Presentation {

namespace {

/**
 * Headless-safe RAII guard saving and restoring every OpenGL state touched by
 * SilhouetteOverlayRenderer::draw() during deferred ImDrawList execution.
 */
struct ScopedSilhouetteGlState {
  bool active = false;
  std::array<GLint, 4> viewport{0, 0, 0, 0};
  std::array<GLint, 4> scissor_box{0, 0, 0, 0};
  GLboolean scissor_enabled = GL_FALSE;
  GLboolean depth_enabled = GL_FALSE;
  GLboolean cull_enabled = GL_FALSE;
  GLboolean blend_enabled = GL_FALSE;
  GLint blend_eq_rgb = GL_FUNC_ADD;
  GLint blend_eq_alpha = GL_FUNC_ADD;
  GLint blend_src_rgb = GL_SRC_ALPHA;
  GLint blend_dst_rgb = GL_ONE_MINUS_SRC_ALPHA;
  GLint blend_src_alpha = GL_ONE;
  GLint blend_dst_alpha = GL_ONE_MINUS_SRC_ALPHA;
  GLint program = 0;
  GLint vao = 0;
  GLint active_texture = GL_TEXTURE0;
  GLint tex0_2d = 0;
  GLint sampler0 = 0;

  ScopedSilhouetteGlState() noexcept {
    if (glGetIntegerv == nullptr || glIsEnabled == nullptr ||
        glEnable == nullptr || glDisable == nullptr ||
        glActiveTexture == nullptr || glBindTexture == nullptr ||
        glBindSampler == nullptr || glUseProgram == nullptr ||
        glBindVertexArray == nullptr || glViewport == nullptr ||
        glScissor == nullptr || glBlendFuncSeparate == nullptr ||
        glBlendEquationSeparate == nullptr) {
      return;
    }
    active = true;
    glGetIntegerv(GL_VIEWPORT, viewport.data());
    glGetIntegerv(GL_SCISSOR_BOX, scissor_box.data());
    scissor_enabled = glIsEnabled(GL_SCISSOR_TEST);
    depth_enabled = glIsEnabled(GL_DEPTH_TEST);
    cull_enabled = glIsEnabled(GL_CULL_FACE);
    blend_enabled = glIsEnabled(GL_BLEND);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &blend_eq_rgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blend_eq_alpha);
    glGetIntegerv(GL_BLEND_SRC_RGB, &blend_src_rgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &blend_dst_rgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &blend_src_alpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &blend_dst_alpha);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active_texture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex0_2d);
    glGetIntegerv(GL_SAMPLER_BINDING, &sampler0);
  }

  ~ScopedSilhouetteGlState() noexcept {
    if (!active) {
      return;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(tex0_2d));
    glBindSampler(0, static_cast<GLuint>(sampler0));
    glActiveTexture(static_cast<GLenum>(active_texture));
    glBindVertexArray(static_cast<GLuint>(vao));
    glUseProgram(static_cast<GLuint>(program));
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glScissor(scissor_box[0], scissor_box[1], scissor_box[2], scissor_box[3]);
    if (scissor_enabled != GL_FALSE) {
      glEnable(GL_SCISSOR_TEST);
    } else {
      glDisable(GL_SCISSOR_TEST);
    }
    if (depth_enabled != GL_FALSE) {
      glEnable(GL_DEPTH_TEST);
    } else {
      glDisable(GL_DEPTH_TEST);
    }
    if (cull_enabled != GL_FALSE) {
      glEnable(GL_CULL_FACE);
    } else {
      glDisable(GL_CULL_FACE);
    }
    glBlendEquationSeparate(static_cast<GLenum>(blend_eq_rgb),
                            static_cast<GLenum>(blend_eq_alpha));
    glBlendFuncSeparate(static_cast<GLenum>(blend_src_rgb),
                        static_cast<GLenum>(blend_dst_rgb),
                        static_cast<GLenum>(blend_src_alpha),
                        static_cast<GLenum>(blend_dst_alpha));
    if (blend_enabled != GL_FALSE) {
      glEnable(GL_BLEND);
    } else {
      glDisable(GL_BLEND);
    }
  }

  ScopedSilhouetteGlState(const ScopedSilhouetteGlState &) = delete;
  ScopedSilhouetteGlState &operator=(const ScopedSilhouetteGlState &) = delete;
};

} // namespace

void SilhouetteSubmissionQueue::beginFrame() noexcept {
  payloads_.clear();
  last_frame_ = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -1;
}

SilhouetteCbPayload &SilhouetteSubmissionQueue::enqueue(
    const Rendering::SilhouetteOverlayRenderer &pipeline,
    const Rendering::SilhouetteMaskTexture &mask_texture,
    const Rendering::SilhouetteDrawParams &params) {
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
  return payloads_.emplace_back(
      SilhouetteCbPayload{&pipeline, &mask_texture, params});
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
  // Note: mask.origin affects screen/world-min uniforms only, never GL_R8
  // texel content — omitting it enables true 0-upload rigid Paste/Drag moves.
  return !texture_has_mask || mask.revision == 0u ||
         mask.revision != last_rev || mask.min_x != last_min_x ||
         mask.min_y != last_min_y || mask.step != last_step ||
         mask.width != last_w || mask.height != last_h ||
         mask.packed_r8.data() != last_ptr;
}

bool SilhouetteMaskUploadTracker::syncAndUpload(
    Rendering::SilhouetteMaskTexture &mask_texture,
    const Services::Selection::UnifiedMaskData &mask) {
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
  return mask_texture.uploadMask(mask.width, mask.height, mask.packed_r8.data(),
                                 upload_seq);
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
      !payload->mask_texture || !payload->mask_texture->hasMask()) {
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

  ScopedSilhouetteGlState gl_guard;
  payload->pipeline->draw(*payload->mask_texture, dp);
}

void submitSilhouetteOverlayCallback(ImDrawList *draw_list,
                                     SilhouetteCbPayload &payload) {
  if (!draw_list || !payload.pipeline || !payload.mask_texture) {
    return;
  }
  draw_list->AddCallback(&silhouetteOverlayCallback, &payload);
  draw_list->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
}

bool submitUnifiedSilhouetteMask(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::UnifiedMaskData &mask,
    Rendering::SilhouetteOverlayRenderer &pipeline,
    Rendering::SilhouetteMaskTexture &mask_texture,
    SilhouetteMaskUploadTracker &tracker, SilhouetteSubmissionQueue &queue,
    const SilhouetteOverlayStyle &style) {
  if (!draw_list || !mask.isValid() || !pipeline.ensureInitialized()) {
    return false;
  }
  const float zoom = camera.getZoom();
  if (!(zoom > 0.0f) || !tracker.syncAndUpload(mask_texture, mask)) {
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

  SilhouetteCbPayload &payload = queue.enqueue(pipeline, mask_texture, dp);
  submitSilhouetteOverlayCallback(draw_list, payload);
  return true;
}

bool submitOrDrawSilhouetteLayer(const SilhouetteLayerRenderInput &input) {
  if (!input.draw_list || !input.camera || !(input.zoom > 0.0f)) {
    return false;
  }
  const bool has_valid_mask = input.mask != nullptr && input.mask->isValid();
  if (input.gpu_ok && has_valid_mask && input.pipeline && input.mask_texture &&
      input.tracker && input.queue) {
    return submitUnifiedSilhouetteMask(
        input.draw_list, *input.camera, *input.mask, *input.pipeline,
        *input.mask_texture, *input.tracker, *input.queue, input.style);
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
