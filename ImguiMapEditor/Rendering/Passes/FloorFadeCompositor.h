#pragma once

#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include <SDL3/SDL_gpu.h>

namespace MapEditor::Rendering {

class GpuDevice;
class GpuPipelineCache;

/**
 * Owns the offscreen GpuRenderTarget and full-screen quad used for uniform
 * per-floor alpha compositing in In-Game Preview via PipelineId::FloorFade.
 */
class FloorFadeCompositor {
public:
  FloorFadeCompositor() = default;
  ~FloorFadeCompositor() { shutdown(); }

  FloorFadeCompositor(const FloorFadeCompositor &) = delete;
  FloorFadeCompositor &operator=(const FloorFadeCompositor &) = delete;

  [[nodiscard]] bool initialize(GpuDevice &device, GpuPipelineCache &pipelines);
  void shutdown() noexcept;

  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

  [[nodiscard]] bool ensureLayerTarget(int width, int height);

  // Resizes the offscreen GpuRenderTarget to (width, height) and begins a
  // render pass cleared to transparent black (0, 0, 0, 0).
  [[nodiscard]] SDL_GPURenderPass *
  beginLayerRenderPass(SDL_GPUCommandBuffer *cmd, int width, int height);

  // Begins a render pass targeting the existing offscreen layer with LOADOP_LOAD.
  [[nodiscard]] SDL_GPURenderPass *
  resumeLayerRenderPass(SDL_GPUCommandBuffer *cmd);

  // Composites the offscreen floor texture onto `dest_target` using
  // SDL_GPU_LOADOP_LOAD and PipelineId::FloorFade scaled by uniform `alpha`.
  void compositeOntoCurrentTarget(SDL_GPUCommandBuffer *cmd,
                                  GpuRenderTarget &dest_target, float alpha);

  void recordComposite(SDL_GPUCommandBuffer *cmd,
                       SDL_GPURenderPass *render_pass,
                       SDL_GPUTextureFormat target_format, float alpha) const;

  [[nodiscard]] GpuRenderTarget &layerTarget() noexcept {
    return layer_target_;
  }
  [[nodiscard]] const GpuRenderTarget &layerTarget() const noexcept {
    return layer_target_;
  }

private:
  GpuDevice *device_ = nullptr;
  GpuPipelineCache *pipelines_ = nullptr;
  GpuRenderTarget layer_target_;
  GpuBuffer quad_vbo_;
  bool initialized_ = false;
};

} // namespace MapEditor::Rendering
