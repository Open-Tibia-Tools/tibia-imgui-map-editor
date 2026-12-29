#pragma once

#include "Core/Config.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Rendering {

/**
 * Pure SDL_GPU instanced slab drawer.
 *
 * Binds a chunk arena slab buffer to vertex slot 1 and issues indexed
 * instanced draw calls for each contiguous DrawRange (expecting unit quad
 * VB slot 0, index buffer, pipeline, LUT, and atlas already bound via
 * SpriteBatch::recordTileSetup).
 */
class MultiDrawIndirectRenderer {
public:
  struct DrawRange {
    uint32_t base_instance = 0;
    uint32_t instance_count = 0;
  };

  static constexpr size_t MAX_COMMANDS =
      static_cast<size_t>(Config::Performance::MAX_DRAW_COMMANDS);

  MultiDrawIndirectRenderer();
  ~MultiDrawIndirectRenderer() = default;

  MultiDrawIndirectRenderer(const MultiDrawIndirectRenderer &) = delete;
  MultiDrawIndirectRenderer &
  operator=(const MultiDrawIndirectRenderer &) = delete;
  MultiDrawIndirectRenderer(MultiDrawIndirectRenderer &&) noexcept = default;
  MultiDrawIndirectRenderer &
  operator=(MultiDrawIndirectRenderer &&) noexcept = default;

  void clear() noexcept;

  void addDrawRange(uint32_t base_instance, uint32_t instance_count);

  uint32_t drawBatches(SDL_GPURenderPass *render_pass,
                       SDL_GPUBuffer *slab_buffer,
                       std::span<const DrawRange> batches,
                       uint32_t *out_instances = nullptr) const noexcept;

  uint32_t drawQueued(SDL_GPURenderPass *render_pass,
                      SDL_GPUBuffer *slab_buffer,
                      uint32_t *out_instances = nullptr) noexcept;

  [[nodiscard]] size_t getCommandCount() const noexcept {
    return ranges_.size();
  }
  [[nodiscard]] const std::vector<DrawRange> &getRanges() const noexcept {
    return ranges_;
  }

private:
  std::vector<DrawRange> ranges_;
};

} // namespace MapEditor::Rendering
