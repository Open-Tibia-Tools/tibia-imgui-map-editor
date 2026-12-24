#pragma once

#include <algorithm>
#include <cmath>
#include <glad/glad.h>
#include <glm/glm.hpp>

namespace MapEditor::Rendering::OverlayGL {

/**
 * Converts a top-left logical ImGui scissor rectangle (x0, y0, x1, y1) into
 * a clamped physical OpenGL glScissor rectangle (x, y_bottom, width, height).
 * Returns false when the resulting area is empty.
 */
[[nodiscard]] inline bool computeFramebufferScissor(
    const glm::ivec4 &scissor_screen_px, const glm::vec2 &display_pos_px,
    const glm::vec2 &fb_scale, const glm::ivec2 &fb_size_px,
    glm::ivec4 &out_gl_scissor) noexcept {
  const int sx0 = static_cast<int>(
      std::floor((scissor_screen_px.x - display_pos_px.x) * fb_scale.x));
  const int sy0 = static_cast<int>(
      std::floor((scissor_screen_px.y - display_pos_px.y) * fb_scale.y));
  const int sx1 = static_cast<int>(
      std::ceil((scissor_screen_px.z - display_pos_px.x) * fb_scale.x));
  const int sy1 = static_cast<int>(
      std::ceil((scissor_screen_px.w - display_pos_px.y) * fb_scale.y));
  const int sc_x = std::clamp(sx0, 0, fb_size_px.x);
  const int sc_w = std::clamp(sx1, 0, fb_size_px.x) - sc_x;
  const int sc_y_top = std::clamp(sy0, 0, fb_size_px.y);
  const int sc_y_bot = std::clamp(sy1, 0, fb_size_px.y);
  const int sc_h = sc_y_bot - sc_y_top;
  if (sc_w <= 0 || sc_h <= 0) {
    return false;
  }
  out_gl_scissor = {sc_x, fb_size_px.y - sc_y_bot, sc_w, sc_h};
  return true;
}

/**
 * Applies standard 2D Porter-Duff source-over GL state so translucent overlays
 * preserve opaque FBO alpha and composite coverage onto transparent FBOs.
 */
inline void applyOverlay2DGlState(const glm::ivec2 &fb_size_px,
                                  const glm::ivec4 &gl_scissor) noexcept {
  glViewport(0, 0, fb_size_px.x, fb_size_px.y);
  glEnable(GL_SCISSOR_TEST);
  glScissor(gl_scissor.x, gl_scissor.y, gl_scissor.z, gl_scissor.w);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                      GL_ONE_MINUS_SRC_ALPHA);
}

} // namespace MapEditor::Rendering::OverlayGL
