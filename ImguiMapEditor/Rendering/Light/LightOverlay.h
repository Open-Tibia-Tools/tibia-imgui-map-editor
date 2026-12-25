#pragma once

#include "Rendering/Core/GLHandle.h"
#include "Rendering/Core/Shader.h"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <memory>

namespace MapEditor {
namespace Rendering {

class LightOverlay {
public:
  explicit LightOverlay(std::filesystem::path shader_directory = {});
  ~LightOverlay();

  LightOverlay(const LightOverlay &) = delete;
  LightOverlay &operator=(const LightOverlay &) = delete;

  void setShaderDirectory(std::filesystem::path shader_directory);

  bool initialize();

  void apply(uint32_t light_texture_id,
             const glm::vec4 &dest_rect, // x, y, width, height in pixels
             const glm::vec2 &viewport_size,
             const glm::vec2 &uv_scale = {1.0f, 1.0f},
             const glm::vec2 &uv_min = {0.0f, 0.0f},
             const glm::vec2 &uv_max = {1.0f, 1.0f});

  void applyNdc(uint32_t light_texture_id,
                const glm::vec2 &uv_scale = {1.0f, 1.0f},
                const glm::vec2 &uv_min = {0.0f, 0.0f},
                const glm::vec2 &uv_max = {1.0f, 1.0f});

  void applyWithMvp(uint32_t light_texture_id, const glm::mat4 &mvp,
                    const glm::vec2 &uv_scale = {1.0f, 1.0f},
                    const glm::vec2 &uv_min = {0.0f, 0.0f},
                    const glm::vec2 &uv_max = {1.0f, 1.0f});

private:
  bool createShader();
  bool createQuad();

  std::filesystem::path shader_directory_;
  std::unique_ptr<Shader> shader_;
  DeferredVAOHandle vao_;
  DeferredVBOHandle vbo_;
  bool initialized_ = false;
};

} // namespace Rendering
} // namespace MapEditor
