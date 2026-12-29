#pragma once

#include "Rendering/Core/IRenderPass.h"
#include <SDL3/SDL_gpu.h>

namespace MapEditor::Rendering {

/**
 * Renders the lighting layer/overlay using two-phase SDL_GPU execution.
 */
class LightingPass : public IRenderPass {
public:
  LightingPass() = default;
  ~LightingPass() override = default;

  void prepare(SDL_GPUCopyPass *copy_pass,
               const RenderContext &context) override;

  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format,
              const RenderContext &context) override;

  void render(const RenderContext & /*context*/) override {}

private:
  bool lighting_active_this_frame_ = false;
};

} // namespace MapEditor::Rendering
