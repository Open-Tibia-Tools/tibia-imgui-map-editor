#include "OverlayAtlasBatch.h"
#include "Rendering/Core/GLOffset.h"
#include "Rendering/Overlays/OverlayGLHelpers.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/ShaderLoader.h"
#include <algorithm>
#include <cstddef>
#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

void OverlayAtlasBatch::setShaderDirectory(
    std::filesystem::path shader_directory) {
  shader_directory_ = std::move(shader_directory);
  if (!initialized_) {
    init_attempted_ = false;
  }
}

bool OverlayAtlasBatch::ensureInitialized() {
  if (initialized_) {
    return true;
  }
  if (init_attempted_) {
    return false;
  }
  if (glGenVertexArrays == nullptr || glGenBuffers == nullptr ||
      glCreateProgram == nullptr || glBindSampler == nullptr ||
      glDrawElementsInstanced == nullptr) {
    return false;
  }
  init_attempted_ = true;

  shader_ = ShaderLoader::load("sprite_batch", shader_directory_);
  if (!shader_ || !shader_->isValid()) {
    spdlog::warn("OverlayAtlasBatch: sprite_batch shader load failed, using fallback");
    shader_.reset();
    return false;
  }

  static constexpr float kQuadVerts[16] = {
      0.0f, 0.0f, 0.0f, 0.0f,
      1.0f, 0.0f, 1.0f, 0.0f,
      1.0f, 1.0f, 1.0f, 1.0f,
      0.0f, 1.0f, 0.0f, 1.0f,
  };
  static constexpr uint32_t kIndices[6] = {0u, 1u, 2u, 2u, 3u, 0u};

  vao_.create();
  quad_vbo_.create();
  ebo_.create();
  instance_vbo_.create();

  glBindVertexArray(vao_.get());

  glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_.get());
  glBufferData(GL_ARRAY_BUFFER, sizeof(kQuadVerts), kQuadVerts, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                        glByteOffset(2 * sizeof(float)));

  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_.get());
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kIndices), kIndices,
               GL_STATIC_DRAW);

  glBindBuffer(GL_ARRAY_BUFFER, instance_vbo_.get());
  bindInstanceAttribs(0u);

  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  const GLuint prog = shader_->id();
  u_mvp_ = glGetUniformLocation(prog, "uMVP");
  u_tex_ = glGetUniformLocation(prog, "uTextureArray");
  u_global_tint_ = glGetUniformLocation(prog, "uGlobalTint");

  // These sprite_batch filter uniforms remain constant (disabled) for overlays.
  shader_->use();
  glUniform1i(u_tex_, 0);
  glUniform1i(glGetUniformLocation(prog, "uShowTechnicalItems"), 0);
  glUniform1i(glGetUniformLocation(prog, "uShowInvalidTiles"), 0);
  glUniform1i(glGetUniformLocation(prog, "uShowInvalidZones"), 0);
  glUniform1i(glGetUniformLocation(prog, "uShowHouses"), 0);
  glUniform1i(glGetUniformLocation(prog, "uExtHouseShader"), 0);
  glUniform1ui(glGetUniformLocation(prog, "uCurrentHouseId"), 0u);
  glUniform1i(glGetUniformLocation(prog, "uShowBlocking"), 0);
  glUniform1i(glGetUniformLocation(prog, "uExtPathingShader"), 0);
  glUniform1i(glGetUniformLocation(prog, "uShowTowns"), 0);

  initialized_ = true;
  return true;
}

void OverlayAtlasBatch::uploadInstances(
    std::span<const SpriteInstance> instances) {
  instance_count_ = instances.size();
  if (instance_count_ == 0u || (!initialized_ && !ensureInitialized())) {
    return;
  }
  glBindBuffer(GL_ARRAY_BUFFER, instance_vbo_.get());
  const size_t bytes = instance_count_ * sizeof(SpriteInstance);
  if (instance_count_ > gpu_capacity_) {
    gpu_capacity_ = std::max<size_t>(instance_count_, std::max<size_t>(256u, gpu_capacity_ * 2u));
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(gpu_capacity_ * sizeof(SpriteInstance)),
                 nullptr, GL_DYNAMIC_DRAW);
  }
  glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(bytes),
                  instances.data());
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void OverlayAtlasBatch::bindInstanceAttribs(size_t base_bytes) const {
  const GLsizei stride = static_cast<GLsizei>(sizeof(SpriteInstance));
  auto ptr = [base_bytes](size_t off) noexcept {
    return glByteOffset(base_bytes + off);
  };
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, ptr(offsetof(SpriteInstance, x)));
  glVertexAttribDivisor(2, 1);
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, ptr(offsetof(SpriteInstance, u_min)));
  glVertexAttribDivisor(3, 1);
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride, ptr(offsetof(SpriteInstance, r)));
  glVertexAttribDivisor(4, 1);
  glEnableVertexAttribArray(5);
  glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, stride, ptr(offsetof(SpriteInstance, atlas_layer)));
  glVertexAttribDivisor(5, 1);
  glEnableVertexAttribArray(6);
  glVertexAttribIPointer(6, 1, GL_UNSIGNED_INT, stride, ptr(offsetof(SpriteInstance, flags)));
  glVertexAttribDivisor(6, 1);
  glEnableVertexAttribArray(7);
  glVertexAttribIPointer(7, 1, GL_UNSIGNED_INT, stride, ptr(offsetof(SpriteInstance, house_id)));
  glVertexAttribDivisor(7, 1);
}

void OverlayAtlasBatch::drawRange(const AtlasManager &atlas, const glm::mat4 &mvp,
                                  const glm::ivec4 &scissor_screen_px,
                                  const glm::vec2 &display_pos_px,
                                  const glm::vec2 &fb_scale,
                                  const glm::ivec2 &fb_size_px,
                                  size_t first_instance, size_t count,
                                  const glm::vec4 &global_tint) const {
  if (!initialized_ || first_instance >= instance_count_ || count == 0u ||
      atlas.getTextureId() == 0u) {
    return;
  }
  const size_t clamped = std::min(count, instance_count_ - first_instance);
  glm::ivec4 gl_scissor{};
  if (!OverlayGL::computeFramebufferScissor(scissor_screen_px, display_pos_px,
                                            fb_scale, fb_size_px,
                                            gl_scissor)) {
    return;
  }

  OverlayGL::applyOverlay2DGlState(fb_size_px, gl_scissor);

  // Critical for Dear ImGui v1.93.1: clear ImGui's GL sampler object on unit 0.
  glActiveTexture(GL_TEXTURE0);
  glBindSampler(0, 0);
  atlas.bind(0);

  shader_->use();
  glUniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
  glUniform4f(u_global_tint_, global_tint.r, global_tint.g, global_tint.b,
              global_tint.a);

  glBindVertexArray(vao_.get());
  if (first_instance > 0u) {
    glBindBuffer(GL_ARRAY_BUFFER, instance_vbo_.get());
    bindInstanceAttribs(first_instance * sizeof(SpriteInstance));
  }
  glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr,
                          static_cast<GLsizei>(clamped));
  if (first_instance > 0u) {
    bindInstanceAttribs(0u);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
  }
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
}

} // namespace MapEditor::Rendering
