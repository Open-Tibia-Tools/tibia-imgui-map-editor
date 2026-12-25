#include "SilhouetteOverlayRenderer.h"
#include "Rendering/Overlays/OverlayGLHelpers.h"
#include "Rendering/Resources/ShaderLoader.h"
#include <algorithm>
#include <cmath>
#include <glad/glad.h>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

void SilhouetteOverlayRenderer::setShaderDirectory(
    std::filesystem::path shader_directory) {
  shader_directory_ = std::move(shader_directory);
  if (!initialized_) {
    init_attempted_ = false;
  }
}

bool SilhouetteOverlayRenderer::ensureInitialized() {
  if (initialized_) {
    return true;
  }
  if (init_attempted_) {
    return false;
  }
  // Guard headless tests without an OpenGL context.
  if (glGenTextures == nullptr || glGenVertexArrays == nullptr ||
      glGenBuffers == nullptr || glCreateProgram == nullptr ||
      glBindSampler == nullptr) {
    return false;
  }
  init_attempted_ = true;

  shader_ = ShaderLoader::load("silhouette_overlay", shader_directory_);
  if (!shader_ || !shader_->isValid()) {
    spdlog::warn("SilhouetteOverlayRenderer: shader load failed, falling back to CPU overlay");
    shader_.reset();
    return false;
  }

  static constexpr float kQuadVerts[8] = {
      0.0f, 0.0f,
      1.0f, 0.0f,
      0.0f, 1.0f,
      1.0f, 1.0f,
  };

  vao_.create();
  vbo_.create();
  glBindVertexArray(vao_.get());
  glBindBuffer(GL_ARRAY_BUFFER, vbo_.get());
  glBufferData(GL_ARRAY_BUFFER, sizeof(kQuadVerts), kQuadVerts, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  const GLuint prog = shader_->id();
  u_quad_ = glGetUniformLocation(prog, "uQuadScreenPx");
  u_vp_size_ = glGetUniformLocation(prog, "uViewportSizePx");
  u_disp_pos_ = glGetUniformLocation(prog, "uDisplayPosPx");
  u_mask_origin_ = glGetUniformLocation(prog, "uMaskOriginPx");
  u_cell_px_ = glGetUniformLocation(prog, "uCellScreenPx");
  u_step_px_ = glGetUniformLocation(prog, "uStepWorldPx");
  u_mask_tex_ = glGetUniformLocation(prog, "uMaskTex");
  u_mask_size_ = glGetUniformLocation(prog, "uMaskSize");
  u_zoom_ = glGetUniformLocation(prog, "uZoom");
  u_mask_world_min_ = glGetUniformLocation(prog, "uMaskWorldMinPx");
  u_wash_ = glGetUniformLocation(prog, "uWashColor");
  u_hatch_ = glGetUniformLocation(prog, "uHatchColor");
  u_hatch_period_ = glGetUniformLocation(prog, "uHatchPeriodWorldPx");
  u_hatch_width_ = glGetUniformLocation(prog, "uHatchWidthPx");
  u_halo_ = glGetUniformLocation(prog, "uHaloColor");
  u_core_ = glGetUniformLocation(prog, "uCoreColor");
  u_halo_width_ = glGetUniformLocation(prog, "uHaloWidthPx");
  u_core_width_ = glGetUniformLocation(prog, "uCoreWidthPx");
  u_search_radius_ = glGetUniformLocation(prog, "uSearchRadius");
  u_max_search_radius_ = glGetUniformLocation(prog, "uMaxSearchRadius");

  initialized_ = true;
  return true;
}

bool SilhouetteOverlayRenderer::uploadMask(int width, int height,
                                           const uint8_t *packed_r8,
                                           uint64_t revision) {
  if (!initialized_ && !ensureInitialized()) {
    return false;
  }
  if (width <= 0 || height <= 0 || !packed_r8) {
    return false;
  }
  if (revision != 0u && revision == uploaded_revision_ &&
      width == mask_width_ && height == mask_height_ && tex_.isValid()) {
    return true;
  }

  const bool created_tex = !tex_.isValid();
  if (created_tex) {
    tex_.create();
  }

  GLint prev_unpack_align = 4;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &prev_unpack_align);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex_.get());
  if (created_tex) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }

  if (width > alloc_width_ || height > alloc_height_) {
    alloc_width_ = (std::max(width, alloc_width_) + 255) & ~255;
    alloc_height_ = (std::max(height, alloc_height_) + 255) & ~255;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, alloc_width_, alloc_height_, 0,
                 GL_RED, GL_UNSIGNED_BYTE, nullptr);
  }
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RED,
                  GL_UNSIGNED_BYTE, packed_r8);
  mask_width_ = width;
  mask_height_ = height;

  glBindTexture(GL_TEXTURE_2D, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, prev_unpack_align);
  uploaded_revision_ = revision;
  return true;
}

void SilhouetteOverlayRenderer::draw(const SilhouetteDrawParams &params) const {
  if (!initialized_ || !hasMask() || !(params.zoom > 0.0f) ||
      !(params.step_world_px > 0.0f) || params.display_size_px.x <= 0.0f ||
      params.display_size_px.y <= 0.0f) {
    return;
  }

  const float cell_screen_px = params.step_world_px * params.zoom;
  const int max_r = std::clamp(params.max_search_radius, 1, 8);
  const int search_r = std::clamp(
      static_cast<int>(std::ceil((0.5f * params.halo_width_px + 0.5f) /
                                 std::max(cell_screen_px, 0.25f))),
      1, max_r);

  glm::ivec4 gl_scissor{};
  if (!OverlayGL::computeFramebufferScissor(
          params.scissor_screen_px, params.display_pos_px, params.fb_scale,
          params.fb_size_px, gl_scissor)) {
    return;
  }

  OverlayGL::applyOverlay2DGlState(params.fb_size_px, gl_scissor);

  // Critical for Dear ImGui v1.93.1: clear ImGui's bound GL sampler object on unit 0.
  glActiveTexture(GL_TEXTURE0);
  glBindSampler(0, 0);
  glBindTexture(GL_TEXTURE_2D, tex_.get());

  shader_->use();
  glUniform4f(u_quad_, params.quad_screen_px.x, params.quad_screen_px.y,
              params.quad_screen_px.z, params.quad_screen_px.w);
  glUniform2f(u_vp_size_, params.display_size_px.x, params.display_size_px.y);
  glUniform2f(u_disp_pos_, params.display_pos_px.x, params.display_pos_px.y);
  glUniform2f(u_mask_origin_, params.mask_origin_screen_px.x,
              params.mask_origin_screen_px.y);
  glUniform1f(u_cell_px_, cell_screen_px);
  glUniform1f(u_step_px_, params.step_world_px);
  glUniform1i(u_mask_tex_, 0);
  glUniform2i(u_mask_size_, mask_width_, mask_height_);
  glUniform1f(u_zoom_, params.zoom);
  glUniform2f(u_mask_world_min_, params.mask_world_min_px.x,
              params.mask_world_min_px.y);
  glUniform4f(u_wash_, params.wash_color.r, params.wash_color.g,
              params.wash_color.b, params.wash_color.a);
  glUniform4f(u_hatch_, params.hatch_color.r, params.hatch_color.g,
              params.hatch_color.b, params.hatch_color.a);
  glUniform1f(u_hatch_period_, params.hatch_period_world_px);
  glUniform1f(u_hatch_width_, params.hatch_width_px);
  glUniform4f(u_halo_, params.halo_color.r, params.halo_color.g,
              params.halo_color.b, params.halo_color.a);
  glUniform4f(u_core_, params.core_color.r, params.core_color.g,
              params.core_color.b, params.core_color.a);
  glUniform1f(u_halo_width_, params.halo_width_px);
  glUniform1f(u_core_width_, params.core_width_px);
  glUniform1i(u_search_radius_, search_r);
  if (u_max_search_radius_ >= 0) {
    glUniform1i(u_max_search_radius_, max_r);
  }

  glBindVertexArray(vao_.get());
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

} // namespace MapEditor::Rendering
