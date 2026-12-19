#include "LightOverlay.h"
#include "Rendering/Resources/ShaderLoader.h"
#include <filesystem>
#include <glad/glad.h>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Rendering {

namespace {

constexpr const char *kFallbackVertexShader = R"(
#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aTexCoord;

uniform mat4 uMVP;

out vec2 TexCoord;

void main() {
    gl_Position = uMVP * vec4(aPos, 0.0, 1.0);
    TexCoord = aTexCoord;
}
)";

constexpr const char *kFallbackFragmentShader = R"(
#version 330 core
in vec2 TexCoord;
out vec4 FragColor;

uniform sampler2D uLightTexture;
uniform vec2 uUvScale;
uniform vec2 uUvMin;
uniform vec2 uUvMax;

void main() {
    vec2 uv = clamp(TexCoord * uUvScale, uUvMin, uUvMax);
    FragColor = texture(uLightTexture, uv);
}
)";

} // namespace

LightOverlay::LightOverlay() = default;

LightOverlay::~LightOverlay() = default;

bool LightOverlay::initialize() {
  if (initialized_) {
    return true;
  }

  if (!createShader()) {
    spdlog::error("LightOverlay: Failed to create shader");
    return false;
  }

  if (!createQuad()) {
    spdlog::error("LightOverlay: Failed to create quad");
    return false;
  }

  initialized_ = true;
  return true;
}

bool LightOverlay::createShader() {
  const auto &shader_dir = ShaderLoader::getShaderDirectory();
  const auto vert_path = shader_dir / "light_overlay.vert";
  const auto frag_path = shader_dir / "light_overlay.frag";

  std::error_code ec;
  if (std::filesystem::exists(vert_path, ec) &&
      std::filesystem::exists(frag_path, ec)) {
    if (auto loaded = ShaderLoader::load("light_overlay");
        loaded && loaded->isValid()) {
      shader_ = std::move(loaded);
      return true;
    }
  }

  spdlog::warn(
      "LightOverlay: shader files unavailable in '{}', using inline GLSL fallback",
      shader_dir.string());
  auto fallback =
      std::make_unique<Shader>(kFallbackVertexShader, kFallbackFragmentShader);
  if (!fallback->isValid()) {
    spdlog::error("LightOverlay fallback shader error: {}",
                  fallback->getError());
    return false;
  }

  shader_ = std::move(fallback);
  return true;
}

bool LightOverlay::createQuad() {
  constexpr float vertices[] = {
      0.0f, 0.0f, 0.0f, 0.0f,
      1.0f, 0.0f, 1.0f, 0.0f,
      1.0f, 1.0f, 1.0f, 1.0f,
      0.0f, 0.0f, 0.0f, 0.0f,
      1.0f, 1.0f, 1.0f, 1.0f,
      0.0f, 1.0f, 0.0f, 1.0f,
  };

  vao_.create();
  vbo_.create();
  if (!vao_.isValid() || !vbo_.isValid()) {
    return false;
  }

  glBindVertexArray(vao_.get());

  glBindBuffer(GL_ARRAY_BUFFER, vbo_.get());
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);

  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                        (void *)(2 * sizeof(float)));
  glEnableVertexAttribArray(1);

  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindVertexArray(0);

  return true;
}

void LightOverlay::apply(uint32_t light_texture_id, const glm::vec4 &dest_rect,
                         const glm::vec2 &viewport_size,
                         const glm::vec2 &uv_scale, const glm::vec2 &uv_min,
                         const glm::vec2 &uv_max) {
  if (viewport_size.x <= 0.0f || viewport_size.y <= 0.0f ||
      dest_rect.z <= 0.0f || dest_rect.w <= 0.0f) {
    return;
  }

  const glm::mat4 projection =
      glm::ortho(0.0f, viewport_size.x, viewport_size.y, 0.0f);
  glm::mat4 model(1.0f);
  model = glm::translate(model, glm::vec3(dest_rect.x, dest_rect.y, 0.0f));
  model = glm::scale(model, glm::vec3(dest_rect.z, dest_rect.w, 1.0f));
  applyWithMvp(light_texture_id, projection * model, uv_scale, uv_min, uv_max);
}

void LightOverlay::applyNdc(uint32_t light_texture_id,
                            const glm::vec2 &uv_scale, const glm::vec2 &uv_min,
                            const glm::vec2 &uv_max) {
  const glm::mat4 mvp = glm::ortho(0.0f, 1.0f, 1.0f, 0.0f);
  applyWithMvp(light_texture_id, mvp, uv_scale, uv_min, uv_max);
}

void LightOverlay::applyWithMvp(uint32_t light_texture_id, const glm::mat4 &mvp,
                                const glm::vec2 &uv_scale,
                                const glm::vec2 &uv_min,
                                const glm::vec2 &uv_max) {
  if (!initialized_ || !shader_ || !shader_->isValid() ||
      light_texture_id == 0) {
    return;
  }

  glEnable(GL_BLEND);
  glBlendFunc(GL_DST_COLOR, GL_ZERO);

  shader_->use();
  shader_->setMat4("uMVP", mvp);
  shader_->setVec2("uUvScale", uv_scale);
  shader_->setVec2("uUvMin", uv_min);
  shader_->setVec2("uUvMax", uv_max);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, light_texture_id);
  shader_->setInt("uLightTexture", 0);

  glBindVertexArray(vao_.get());
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);

  glBindTexture(GL_TEXTURE_2D, 0);
  shader_->unbind();
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

} // namespace Rendering
} // namespace MapEditor
