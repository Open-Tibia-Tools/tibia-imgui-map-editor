#pragma once

#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Rendering {

class GpuStagingRing {
public:
  static constexpr uint32_t DEFAULT_CHUNK_SIZE = 8u * 1024u * 1024u; // 8 MiB

  struct Allocation {
    SDL_GPUTransferBuffer *transfer_buffer = nullptr;
    uint32_t offset = 0;
    void *cpu_ptr = nullptr;

    [[nodiscard]] bool isValid() const noexcept {
      return transfer_buffer != nullptr && cpu_ptr != nullptr;
    }
  };

  GpuStagingRing() noexcept = default;
  ~GpuStagingRing();

  GpuStagingRing(const GpuStagingRing &) = delete;
  GpuStagingRing &operator=(const GpuStagingRing &) = delete;
  GpuStagingRing(GpuStagingRing &&other) noexcept = default;
  GpuStagingRing &operator=(GpuStagingRing &&other) noexcept = default;

  [[nodiscard]] bool initialize(SDL_GPUDevice *device,
                                uint32_t chunk_size_bytes = DEFAULT_CHUNK_SIZE);
  void shutdown() noexcept;

  bool mapBatch(bool cycle = true);
  void unmapAll() noexcept;
  void reset() noexcept;

  [[nodiscard]] Allocation allocate(uint32_t size, uint32_t alignment = 16);

  [[nodiscard]] bool isInitialized() const noexcept {
    return device_ != nullptr;
  }
  [[nodiscard]] bool isBatchMapped() const noexcept { return batch_mapped_; }
  [[nodiscard]] size_t chunkCount() const noexcept { return chunks_.size(); }
  [[nodiscard]] uint64_t totalCapacity() const noexcept;
  [[nodiscard]] uint64_t totalUsed() const noexcept;

private:
  struct Chunk {
    GpuTransferBuffer buffer;
    uint32_t capacity = 0;
    uint32_t used = 0;
    void *mapped_ptr = nullptr;
    bool cycled_in_batch = false;
  };

  [[nodiscard]] bool appendChunk(uint32_t min_capacity, bool map_now,
                                 bool cycle);
  [[nodiscard]] bool ensureChunkMapped(Chunk &chunk, bool cycle);

  SDL_GPUDevice *device_ = nullptr;
  uint32_t chunk_size_bytes_ = DEFAULT_CHUNK_SIZE;
  bool batch_mapped_ = false;
  bool batch_cycle_ = true;
  std::vector<Chunk> chunks_;
};

} // namespace MapEditor::Rendering
