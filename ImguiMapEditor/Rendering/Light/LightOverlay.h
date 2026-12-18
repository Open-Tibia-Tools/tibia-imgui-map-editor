#pragma once

#include <cstdint>
#include <glad/glad.h>
#include <glm/glm.hpp>

namespace MapEditor {
namespace Rendering {

class LightOverlay {
public:
  LightOverlay();
  ~LightOverlay();

  LightOverlay(const LightOverlay &) = delete;
  LightOverlay &operator=(const LightOverlay &) = delete;

  bool initialize();

  void apply(uint32_t light_texture_id,
             const glm::vec4 &dest_rect, // x, y, width, height in pixels
             const glm::vec2 &viewport_size,
             const glm::vec2 &uv_scale = {1.0f, 1.0f},
             const glm::vec2 &uv_min = {0.0f, 0.0f},
             const glm::vec2 &uv_max = {1.0f, 1.0f});

private:
  bool createShader();
  bool createQuad();

  uint32_t shader_program_ = 0;
  uint32_t vao_ = 0;
  uint32_t vbo_ = 0;
  int uniform_texture_ = -1;
  int uniform_mvp_ = -1;
  int uniform_uv_scale_ = -1;
  int uniform_uv_min_ = -1;
  int uniform_uv_max_ = -1;
  bool initialized_ = false;
};

} // namespace Rendering
} // namespace MapEditor
