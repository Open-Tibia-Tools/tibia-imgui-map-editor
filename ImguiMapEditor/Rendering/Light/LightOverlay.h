#pragma once

#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_gpu.h>
#include <glm/glm.hpp>

namespace MapEditor::Rendering {

class GpuDevice;
class GpuPipelineCache;

class LightOverlay {
public:
  LightOverlay() noexcept = default;
  ~LightOverlay() = default;

  LightOverlay(const LightOverlay &) = delete;
  LightOverlay &operator=(const LightOverlay &) = delete;
  LightOverlay(LightOverlay &&) noexcept = default;
  LightOverlay &operator=(LightOverlay &&) noexcept = default;

  [[nodiscard]] bool initialize(GpuDevice &device, GpuPipelineCache &pipelines);
  void shutdown() noexcept;

  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

  void applyWithMvp(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
                    SDL_GPUTexture *light_tex,
                    SDL_GPUTextureFormat target_format, const glm::mat4 &mvp,
                    const glm::vec2 &uv_scale = {1.0f, 1.0f},
                    const glm::vec2 &uv_min = {0.0f, 0.0f},
                    const glm::vec2 &uv_max = {1.0f, 1.0f}) const;

private:
  [[nodiscard]] bool createQuad();

  GpuDevice *device_ = nullptr;
  GpuPipelineCache *pipelines_ = nullptr;
  GpuBuffer quad_buffer_;
  bool initialized_ = false;
};

} // namespace MapEditor::Rendering
