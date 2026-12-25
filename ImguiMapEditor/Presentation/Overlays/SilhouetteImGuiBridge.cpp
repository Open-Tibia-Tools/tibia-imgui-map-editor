#include "Presentation/Overlays/SilhouetteImGuiBridge.h"

#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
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

void SilhouetteMaskUploadTracker::reset() noexcept {
  last_rev = 0;
  last_origin = {};
  last_min_x = 0;
  last_min_y = 0;
  last_step = 0;
  last_w = 0;
  last_h = 0;
  last_ptr = nullptr;
}

bool SilhouetteMaskUploadTracker::syncAndUpload(
    Rendering::SilhouetteOverlayRenderer &renderer,
    const Services::Selection::UnifiedMaskData &mask) {
  if (!mask.isValid()) {
    return false;
  }
  const bool changed =
      mask.revision == 0u || mask.revision != last_rev ||
      mask.origin != last_origin || mask.min_x != last_min_x ||
      mask.min_y != last_min_y || mask.step != last_step ||
      mask.width != last_w || mask.height != last_h ||
      mask.packed_r8.data() != last_ptr;
  if (changed) {
    ++upload_seq;
    last_rev = mask.revision;
    last_origin = mask.origin;
    last_min_x = mask.min_x;
    last_min_y = mask.min_y;
    last_step = mask.step;
    last_w = mask.width;
    last_h = mask.height;
    last_ptr = mask.packed_r8.data();
  }
  return renderer.uploadMask(mask.width, mask.height, mask.packed_r8.data(),
                             upload_seq);
}

glm::vec4 imCol32ToVec4(ImU32 col) noexcept {
  return {static_cast<float>((col >> IM_COL32_R_SHIFT) & 0xFFu) / 255.0f,
          static_cast<float>((col >> IM_COL32_G_SHIFT) & 0xFFu) / 255.0f,
          static_cast<float>((col >> IM_COL32_B_SHIFT) & 0xFFu) / 255.0f,
          static_cast<float>((col >> IM_COL32_A_SHIFT) & 0xFFu) / 255.0f};
}

void silhouetteOverlayCallback(const ImDrawList * /*parent*/,
                               const ImDrawCmd *cmd) {
  if (!cmd) {
    return;
  }
  const auto *payload =
      static_cast<const SilhouetteCbPayload *>(cmd->UserCallbackData);
  if (!payload || !payload->renderer) {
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
  payload->renderer->draw(dp);
}

void submitSilhouetteOverlayCallback(ImDrawList *draw_list,
                                     SilhouetteCbPayload &payload) {
  if (!draw_list || !payload.renderer) {
    return;
  }
  draw_list->AddCallback(&silhouetteOverlayCallback, &payload);
  draw_list->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
}

bool submitUnifiedSilhouetteMask(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::UnifiedMaskData &mask,
    Rendering::SilhouetteOverlayRenderer &renderer,
    SilhouetteMaskUploadTracker &tracker, SilhouetteCbPayload &payload,
    const SilhouetteOverlayStyle &style) {
  if (!draw_list || !mask.isValid()) {
    return false;
  }
  const float zoom = camera.getZoom();
  if (!(zoom > 0.0f) || !tracker.syncAndUpload(renderer, mask)) {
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
      mask_origin_screen.x + (mask.min_local_px.x - static_cast<float>(mask.min_x)) * zoom - pad);
  const float qy0 = std::max(
      vp_pos.y,
      mask_origin_screen.y + (mask.min_local_px.y - static_cast<float>(mask.min_y)) * zoom - pad);
  const float qx1 = std::min(
      vp_max_x,
      mask_origin_screen.x + (mask.max_local_px.x - static_cast<float>(mask.min_x)) * zoom + pad);
  const float qy1 = std::min(
      vp_max_y,
      mask_origin_screen.y + (mask.max_local_px.y - static_cast<float>(mask.min_y)) * zoom + pad);
  if (qx1 <= qx0 || qy1 <= qy0) {
    return false;
  }

  payload.renderer = &renderer;
  auto &dp = payload.params;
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

  submitSilhouetteOverlayCallback(draw_list, payload);
  return true;
}

} // namespace MapEditor::Presentation
