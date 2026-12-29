#include "Rendering/Core/GpuStagingRing.h"

#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cstdint>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

[[nodiscard]] uint32_t alignUp(uint32_t value, uint32_t alignment) noexcept {
  if (alignment <= 1u) {
    return value;
  }
  const uint32_t rem = value % alignment;
  return rem == 0u ? value : (value + (alignment - rem));
}

} // namespace

GpuStagingRing::~GpuStagingRing() { shutdown(); }

bool GpuStagingRing::initialize(SDL_GPUDevice *device,
                                uint32_t chunk_size_bytes) {
  shutdown();
  if (device == nullptr || chunk_size_bytes == 0u) {
    return false;
  }
  device_ = device;
  chunk_size_bytes_ = chunk_size_bytes;
  return appendChunk(chunk_size_bytes_, false, false);
}

void GpuStagingRing::shutdown() noexcept {
  unmapAll();
  chunks_.clear();
  device_ = nullptr;
  batch_mapped_ = false;
  batch_cycle_ = true;
}

bool GpuStagingRing::appendChunk(uint32_t min_capacity, bool map_now,
                                 bool cycle) {
  if (device_ == nullptr || min_capacity == 0u) {
    return false;
  }

  const uint32_t capacity = std::max(chunk_size_bytes_, min_capacity);
  SDL_GPUTransferBufferCreateInfo info{};
  info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  info.size = capacity;

  GpuTransferBuffer buffer(device_, SDL_CreateGPUTransferBuffer(device_, &info));
  if (!buffer) {
    spdlog::error("GpuStagingRing: failed to create {} byte transfer buffer: {}",
                  capacity, SDL_GetError());
    return false;
  }

  Chunk chunk;
  chunk.buffer = std::move(buffer);
  chunk.capacity = capacity;
  chunk.used = 0u;
  chunk.mapped_ptr = nullptr;

  if (map_now && !ensureChunkMapped(chunk, cycle)) {
    return false;
  }

  chunks_.push_back(std::move(chunk));
  return true;
}

bool GpuStagingRing::ensureChunkMapped(Chunk &chunk, bool cycle) {
  if (chunk.mapped_ptr != nullptr) {
    return true;
  }
  const bool effective_cycle = cycle && !chunk.cycled_in_batch;
  void *ptr =
      SDL_MapGPUTransferBuffer(device_, chunk.buffer.get(), effective_cycle);
  if (ptr == nullptr) {
    spdlog::error("GpuStagingRing: SDL_MapGPUTransferBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  chunk.mapped_ptr = ptr;
  chunk.cycled_in_batch = true;
  return true;
}

bool GpuStagingRing::mapBatch(bool cycle) {
  if (device_ == nullptr) {
    return false;
  }

  batch_cycle_ = cycle;
  batch_mapped_ = true;
  if (chunks_.empty()) {
    return appendChunk(chunk_size_bytes_, false, false);
  }

  for (Chunk &chunk : chunks_) {
    if (chunk.mapped_ptr == nullptr) {
      chunk.cycled_in_batch = false;
    }
  }
  return true;
}

void GpuStagingRing::unmapAll() noexcept {
  if (device_ == nullptr) {
    return;
  }
  for (Chunk &chunk : chunks_) {
    if (chunk.mapped_ptr != nullptr && chunk.buffer) {
      SDL_UnmapGPUTransferBuffer(device_, chunk.buffer.get());
      chunk.mapped_ptr = nullptr;
    }
  }
  batch_mapped_ = false;
}

void GpuStagingRing::reset() noexcept {
  unmapAll();
  batch_cycle_ = true;
  if (chunks_.empty()) {
    return;
  }
  if (chunks_.size() > 1u) {
    chunks_.erase(chunks_.begin() + 1, chunks_.end());
  }
  if (chunks_.front().capacity > chunk_size_bytes_) {
    chunks_.clear();
    (void)appendChunk(chunk_size_bytes_, false, false);
    return;
  }
  chunks_.front().used = 0u;
  chunks_.front().cycled_in_batch = false;
}

GpuStagingRing::Allocation GpuStagingRing::allocate(uint32_t size,
                                                    uint32_t alignment) {
  if (device_ == nullptr || size == 0u) {
    return {};
  }

  if (chunks_.empty()) {
    if (!appendChunk(std::max(chunk_size_bytes_, size), true, false)) {
      return {};
    }
    batch_mapped_ = true;
  }

  const uint32_t effective_align = std::max(1u, alignment);
  for (Chunk &chunk : chunks_) {
    const uint32_t aligned_offset = alignUp(chunk.used, effective_align);
    if (static_cast<uint64_t>(aligned_offset) + size <= chunk.capacity) {
      if (!ensureChunkMapped(chunk, batch_cycle_)) {
        return {};
      }
      chunk.used = aligned_offset + size;
      return Allocation{
          .transfer_buffer = chunk.buffer.get(),
          .offset = aligned_offset,
          .cpu_ptr = static_cast<uint8_t *>(chunk.mapped_ptr) + aligned_offset,
      };
    }
  }

  if (!appendChunk(size, true, false)) {
    return {};
  }
  Chunk &new_chunk = chunks_.back();
  new_chunk.used = size;
  return Allocation{
      .transfer_buffer = new_chunk.buffer.get(),
      .offset = 0u,
      .cpu_ptr = new_chunk.mapped_ptr,
  };
}

uint64_t GpuStagingRing::totalCapacity() const noexcept {
  uint64_t total = 0;
  for (const Chunk &chunk : chunks_) {
    total += chunk.capacity;
  }
  return total;
}

uint64_t GpuStagingRing::totalUsed() const noexcept {
  uint64_t total = 0;
  for (const Chunk &chunk : chunks_) {
    total += chunk.used;
  }
  return total;
}

} // namespace MapEditor::Rendering
