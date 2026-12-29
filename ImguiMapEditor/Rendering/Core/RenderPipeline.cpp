#include "Rendering/Core/RenderPipeline.h"

namespace MapEditor::Rendering {

void RenderPipeline::addPass(std::unique_ptr<IRenderPass> pass) {
  if (pass) {
    passes_.push_back(std::move(pass));
  }
}

void RenderPipeline::prepare(SDL_GPUCopyPass *copy_pass,
                             const RenderContext &context) {
  for (const auto &pass : passes_) {
    pass->prepare(copy_pass, context);
  }
}

void RenderPipeline::record(SDL_GPUCommandBuffer *cmd,
                            SDL_GPURenderPass *render_pass,
                            SDL_GPUTextureFormat target_format,
                            const RenderContext &context) {
  for (const auto &pass : passes_) {
    pass->record(cmd, render_pass, target_format, context);
  }
}

void RenderPipeline::render(const RenderContext &context) {
  for (const auto &pass : passes_) {
    pass->render(context);
  }
}

void RenderPipeline::setLODMode(bool enabled) {
  for (const auto &pass : passes_) {
    pass->setLODMode(enabled);
  }
}

void RenderPipeline::clear() { passes_.clear(); }

size_t RenderPipeline::getPassCount() const { return passes_.size(); }

} // namespace MapEditor::Rendering
