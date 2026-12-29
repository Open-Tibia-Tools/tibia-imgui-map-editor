#include "Rendering/Backend/MultiDrawIndirectRenderer.h"

namespace MapEditor::Rendering {

MultiDrawIndirectRenderer::MultiDrawIndirectRenderer() {
  ranges_.reserve(MAX_COMMANDS);
}

void MultiDrawIndirectRenderer::clear() noexcept { ranges_.clear(); }

void MultiDrawIndirectRenderer::addDrawRange(uint32_t base_instance,
                                             uint32_t instance_count) {
  if (instance_count == 0u) {
    return;
  }
  ranges_.push_back(DrawRange{base_instance, instance_count});
}

uint32_t MultiDrawIndirectRenderer::drawBatches(
    SDL_GPURenderPass *render_pass, SDL_GPUBuffer *slab_buffer,
    std::span<const DrawRange> batches,
    uint32_t *out_instances) const noexcept {
  if (out_instances != nullptr) {
    *out_instances = 0u;
  }
  if (render_pass == nullptr || slab_buffer == nullptr || batches.empty()) {
    return 0u;
  }

  const SDL_GPUBufferBinding instance_binding{slab_buffer, 0u};
  SDL_BindGPUVertexBuffers(render_pass, 1u, &instance_binding, 1u);

  uint32_t draw_calls = 0u;
  uint32_t total_instances = 0u;
  for (const DrawRange &range : batches) {
    if (range.instance_count == 0u) {
      continue;
    }
    SDL_DrawGPUIndexedPrimitives(render_pass, 6u, range.instance_count, 0u, 0,
                                 range.base_instance);
    ++draw_calls;
    total_instances += range.instance_count;
  }

  if (out_instances != nullptr) {
    *out_instances = total_instances;
  }
  return draw_calls;
}

uint32_t MultiDrawIndirectRenderer::drawQueued(
    SDL_GPURenderPass *render_pass, SDL_GPUBuffer *slab_buffer,
    uint32_t *out_instances) noexcept {
  const uint32_t calls =
      drawBatches(render_pass, slab_buffer, ranges_, out_instances);
  ranges_.clear();
  return calls;
}

} // namespace MapEditor::Rendering
