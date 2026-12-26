#include "Rendering/Passes/FloorFadeCompositor.h"

#include "Rendering/Core/GLOffset.h"
#include <array>
#include <cstdint>
#include <glad/glad.h>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {
namespace {

constexpr const char *kFadeVert = R"(
#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
out vec2 vUV;
void main() {
  gl_Position = vec4(aPos, 0.0, 1.0);
  vUV = aUV;
}
)";

constexpr const char *kFadeFrag = R"(
#version 330 core
in vec2 vUV;
out vec4 FragColor;
uniform sampler2D uFloorTex;
uniform float uAlpha;
void main() {
  vec4 c = texture(uFloorTex, vUV);
  FragColor = vec4(c.rgb * uAlpha, c.a * uAlpha);
}
)";

} // namespace

bool FloorFadeCompositor::ensureInitialized() {
  if (init_failed_) return false;
  if (shader_ && shader_->isValid() && vao_.isValid()) return true;

  shader_ = std::make_unique<Shader>(kFadeVert, kFadeFrag);
  if (!shader_->isValid()) {
    spdlog::warn("FloorFadeCompositor: fade shader failed: {}", shader_->getError());
    init_failed_ = true;
    return false;
  }

  constexpr std::array<float, 24> kQuad = {
      -1.0f, -1.0f, 0.0f, 0.0f,
       1.0f, -1.0f, 1.0f, 0.0f,
       1.0f,  1.0f, 1.0f, 1.0f,
      -1.0f, -1.0f, 0.0f, 0.0f,
       1.0f,  1.0f, 1.0f, 1.0f,
      -1.0f,  1.0f, 0.0f, 1.0f,
  };
  vao_.create();
  vbo_.create();
  glBindVertexArray(vao_.get());
  glBindBuffer(GL_ARRAY_BUFFER, vbo_.get());
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(kQuad)),
               kQuad.data(), GL_STATIC_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                        glByteOffset(2 * sizeof(float)));
  glEnableVertexAttribArray(1);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindVertexArray(0);
  return true;
}

bool FloorFadeCompositor::beginLayer(int width, int height) {
  if (!ensureInitialized() || !fbo_.resize(width, height)) {
    return false;
  }
  fbo_.bind();
  glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  return true;
}

void FloorFadeCompositor::bindLayer() {
  fbo_.bind();
}

void FloorFadeCompositor::composite(float alpha) {
  const uint32_t texture_id = fbo_.getTextureId();
  if (!shader_ || !shader_->isValid() || !vao_.isValid() || texture_id == 0) {
    return;
  }
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  shader_->use();
  shader_->setFloat("uAlpha", alpha);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture_id);
  shader_->setInt("uFloorTex", 0);
  glBindVertexArray(vao_.get());
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  shader_->unbind();
}

} // namespace MapEditor::Rendering
