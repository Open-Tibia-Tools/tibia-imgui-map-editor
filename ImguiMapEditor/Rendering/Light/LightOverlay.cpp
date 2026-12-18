#include "LightOverlay.h"
#include <glad/glad.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Rendering {

static const char *VERTEX_SHADER = R"(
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

static const char *FRAGMENT_SHADER = R"(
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

LightOverlay::LightOverlay() = default;

LightOverlay::~LightOverlay() {
  if (shader_program_ != 0) {
    glDeleteProgram(shader_program_);
  }
  if (vao_ != 0) {
    glDeleteVertexArrays(1, &vao_);
  }
  if (vbo_ != 0) {
    glDeleteBuffers(1, &vbo_);
  }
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
  GLuint vertex_shader = glCreateShader(GL_VERTEX_SHADER);
  glShaderSource(vertex_shader, 1, &VERTEX_SHADER, nullptr);
  glCompileShader(vertex_shader);

  GLint success = 0;
  glGetShaderiv(vertex_shader, GL_COMPILE_STATUS, &success);
  if (!success) {
    char info_log[512];
    glGetShaderInfoLog(vertex_shader, 512, nullptr, info_log);
    spdlog::error("LightOverlay vertex shader error: {}", info_log);
    glDeleteShader(vertex_shader);
    return false;
  }

  GLuint fragment_shader = glCreateShader(GL_FRAGMENT_SHADER);
  glShaderSource(fragment_shader, 1, &FRAGMENT_SHADER, nullptr);
  glCompileShader(fragment_shader);

  glGetShaderiv(fragment_shader, GL_COMPILE_STATUS, &success);
  if (!success) {
    char info_log[512];
    glGetShaderInfoLog(fragment_shader, 512, nullptr, info_log);
    spdlog::error("LightOverlay fragment shader error: {}", info_log);
    glDeleteShader(vertex_shader);
    glDeleteShader(fragment_shader);
    return false;
  }

  shader_program_ = glCreateProgram();
  glAttachShader(shader_program_, vertex_shader);
  glAttachShader(shader_program_, fragment_shader);
  glLinkProgram(shader_program_);

  glGetProgramiv(shader_program_, GL_LINK_STATUS, &success);
  if (!success) {
    char info_log[512];
    glGetProgramInfoLog(shader_program_, 512, nullptr, info_log);
    spdlog::error("LightOverlay shader link error: {}", info_log);
    glDeleteShader(vertex_shader);
    glDeleteShader(fragment_shader);
    glDeleteProgram(shader_program_);
    shader_program_ = 0;
    return false;
  }

  glDeleteShader(vertex_shader);
  glDeleteShader(fragment_shader);

  uniform_texture_ = glGetUniformLocation(shader_program_, "uLightTexture");
  uniform_mvp_ = glGetUniformLocation(shader_program_, "uMVP");
  uniform_uv_scale_ = glGetUniformLocation(shader_program_, "uUvScale");
  uniform_uv_min_ = glGetUniformLocation(shader_program_, "uUvMin");
  uniform_uv_max_ = glGetUniformLocation(shader_program_, "uUvMax");

  return true;
}

bool LightOverlay::createQuad() {
  float vertices[] = {
      0.0f, 0.0f, 0.0f, 0.0f,
      1.0f, 0.0f, 1.0f, 0.0f,
      1.0f, 1.0f, 1.0f, 1.0f,
      0.0f, 0.0f, 0.0f, 0.0f,
      1.0f, 1.0f, 1.0f, 1.0f,
      0.0f, 1.0f, 0.0f, 1.0f,
  };

  glGenVertexArrays(1, &vao_);
  glGenBuffers(1, &vbo_);

  glBindVertexArray(vao_);

  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);

  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                        (void *)(2 * sizeof(float)));
  glEnableVertexAttribArray(1);

  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindVertexArray(0);

  return vao_ != 0 && vbo_ != 0;
}

void LightOverlay::apply(uint32_t light_texture_id, const glm::vec4 &dest_rect,
                         const glm::vec2 &viewport_size,
                         const glm::vec2 &uv_scale, const glm::vec2 &uv_min,
                         const glm::vec2 &uv_max) {
  if (!initialized_ || shader_program_ == 0 || light_texture_id == 0) {
    return;
  }

  glEnable(GL_BLEND);
  glBlendFunc(GL_DST_COLOR, GL_ZERO);

  glUseProgram(shader_program_);

  glm::mat4 projection =
      glm::ortho(0.0f, viewport_size.x, viewport_size.y, 0.0f);
  glm::mat4 model = glm::mat4(1.0f);
  model = glm::translate(model, glm::vec3(dest_rect.x, dest_rect.y, 0.0f));
  model = glm::scale(model, glm::vec3(dest_rect.z, dest_rect.w, 1.0f));
  glm::mat4 mvp = projection * model;

  if (uniform_mvp_ >= 0) {
    glUniformMatrix4fv(uniform_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
  }
  if (uniform_uv_scale_ >= 0) {
    glUniform2f(uniform_uv_scale_, uv_scale.x, uv_scale.y);
  }
  if (uniform_uv_min_ >= 0) {
    glUniform2f(uniform_uv_min_, uv_min.x, uv_min.y);
  }
  if (uniform_uv_max_ >= 0) {
    glUniform2f(uniform_uv_max_, uv_max.x, uv_max.y);
  }

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, light_texture_id);
  if (uniform_texture_ >= 0) {
    glUniform1i(uniform_texture_, 0);
  }

  glBindVertexArray(vao_);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);

  glBindTexture(GL_TEXTURE_2D, 0);
  glUseProgram(0);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

} // namespace Rendering
} // namespace MapEditor
