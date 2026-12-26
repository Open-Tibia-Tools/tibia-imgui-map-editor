#include "LightOverlay.h"
#include "Rendering/Core/GLOffset.h"
#include "Rendering/Resources/ShaderLoader.h"
#include "Utils/PathUtf8.h"
#include <array>
#include <filesystem>
#include <glad/glad.h>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>
#include <utility>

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

LightOverlay::LightOverlay(std::filesystem::path shader_directory)
    : shader_directory_(std::move(shader_directory)) {}

LightOverlay::~LightOverlay() = default;

void LightOverlay::setShaderDirectory(std::filesystem::path shader_directory) {
  shader_directory_ = std::move(shader_directory);
}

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
  const auto effective_dir =
      ShaderLoader::resolveEffectiveDirectory(shader_directory_);
  if (const auto resolved =
          ShaderLoader::resolveShaderPaths("light_overlay", effective_dir)) {
    if (auto loaded =
            ShaderLoader::loadFromFiles(resolved->vertex, resolved->fragment);
        loaded && loaded->isValid()) {
      shader_ = std::move(loaded);
      return true;
    }
  }

  spdlog::warn(
      "LightOverlay: shader files unavailable in '{}', using inline GLSL fallback",
      Utils::fromUtf8Path(effective_dir));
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
  constexpr std::array<float, 24> vertices = {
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
  glBufferData(GL_ARRAY_BUFFER,
               static_cast<GLsizeiptr>(vertices.size() * sizeof(float)),
               vertices.data(), GL_STATIC_DRAW);

  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);

  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                        glByteOffset(2 * sizeof(float)));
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

  struct BlendStateGuard {
    GLboolean blend_enabled = GL_FALSE;
    GLint src_rgb = GL_SRC_ALPHA;
    GLint dst_rgb = GL_ONE_MINUS_SRC_ALPHA;
    GLint src_alpha = GL_ONE;
    GLint dst_alpha = GL_ZERO;
    BlendStateGuard() {
      blend_enabled = glIsEnabled(GL_BLEND);
      glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
      glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
      glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_alpha);
      glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_alpha);
    }
    ~BlendStateGuard() {
      glBlendFuncSeparate(static_cast<GLenum>(src_rgb),
                          static_cast<GLenum>(dst_rgb),
                          static_cast<GLenum>(src_alpha),
                          static_cast<GLenum>(dst_alpha));
      if (blend_enabled == GL_TRUE) {
        glEnable(GL_BLEND);
      } else {
        glDisable(GL_BLEND);
      }
    }
  } blend_guard;

  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_DST_COLOR, GL_ZERO, GL_ZERO, GL_ONE);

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
}

} // namespace Rendering
} // namespace MapEditor
