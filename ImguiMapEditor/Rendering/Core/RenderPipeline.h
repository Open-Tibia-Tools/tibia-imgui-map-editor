#pragma once

#include "Rendering/Core/IRenderPass.h"
#include <SDL3/SDL_gpu.h>
#include <memory>
#include <vector>

namespace MapEditor::Rendering {

/**
 * Manages the sequence of rendering passes.
 * Separates the orchestration of render passes from the MapRenderer.
 */
class RenderPipeline {
public:
  RenderPipeline() = default;
  ~RenderPipeline() = default;

  RenderPipeline(const RenderPipeline &) = delete;
  RenderPipeline &operator=(const RenderPipeline &) = delete;
  RenderPipeline(RenderPipeline &&) = default;
  RenderPipeline &operator=(RenderPipeline &&) = default;

  void addPass(std::unique_ptr<IRenderPass> pass);

  void prepare(SDL_GPUCopyPass *copy_pass, const RenderContext &context);
  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format, const RenderContext &context);

  void render(const RenderContext &context);

  void setLODMode(bool enabled);
  void clear();
  [[nodiscard]] size_t getPassCount() const;

private:
  std::vector<std::unique_ptr<IRenderPass>> passes_;
};

} // namespace MapEditor::Rendering
