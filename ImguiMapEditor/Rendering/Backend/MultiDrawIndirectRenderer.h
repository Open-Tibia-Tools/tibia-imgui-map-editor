#pragma once

#include "Core/Config.h"
#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Rendering {

class GpuDevice;
class GpuStagingRing;

/**
 * Pure SDL_GPU instanced slab drawer.
 *
 * Binds a chunk arena slab buffer to vertex slot 1 and issues indexed
 * instanced draw calls (either via SDL_DrawGPUIndexedPrimitivesIndirect when
 * prepared with a GPU indirect buffer, or direct DrawRange fallback).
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
  ~MultiDrawIndirectRenderer();

  MultiDrawIndirectRenderer(const MultiDrawIndirectRenderer &) = delete;
  MultiDrawIndirectRenderer &
  operator=(const MultiDrawIndirectRenderer &) = delete;
  MultiDrawIndirectRenderer(MultiDrawIndirectRenderer &&) noexcept = default;
  MultiDrawIndirectRenderer &
  operator=(MultiDrawIndirectRenderer &&) noexcept = default;

  [[nodiscard]] bool initialize(GpuDevice &device);
  void shutdown() noexcept;
  [[nodiscard]] bool isInitialized() const noexcept {
    return device_ != nullptr && indirect_buffer_.isValid();
  }

  void clear() noexcept;

  void addDrawRange(uint32_t base_instance, uint32_t instance_count);

  [[nodiscard]] bool prepareIndirectDraws(SDL_GPUCopyPass *copy_pass,
                                          GpuStagingRing *staging);

  uint32_t drawIndirect(SDL_GPURenderPass *render_pass,
                        SDL_GPUBuffer *slab_buffer, uint32_t offset_cmds,
                        uint32_t cmd_count) const noexcept;

  uint32_t drawBatches(SDL_GPURenderPass *render_pass,
                       SDL_GPUBuffer *slab_buffer,
                       std::span<const DrawRange> batches,
                       uint32_t *out_instances = nullptr) const noexcept;

  uint32_t drawQueued(SDL_GPURenderPass *render_pass,
                      SDL_GPUBuffer *slab_buffer,
                      uint32_t *out_instances = nullptr) noexcept;

  [[nodiscard]] uint32_t getTotalInstances(uint32_t offset_cmds,
                                           uint32_t cmd_count) const noexcept;

  [[nodiscard]] size_t getCommandCount() const noexcept {
    return ranges_.size();
  }
  [[nodiscard]] const std::vector<DrawRange> &getRanges() const noexcept {
    return ranges_;
  }

private:
  [[nodiscard]] bool ensureIndirectBufferCapacity(uint32_t needed_bytes);

  GpuDevice *device_ = nullptr;
  GpuBuffer indirect_buffer_;
  uint32_t indirect_buffer_bytes_ = 0u;
  bool indirect_prepared_ = false;
  std::vector<DrawRange> ranges_;
  std::vector<SDL_GPUIndexedIndirectDrawCommand> indirect_cmds_scratch_;
};

} // namespace MapEditor::Rendering
