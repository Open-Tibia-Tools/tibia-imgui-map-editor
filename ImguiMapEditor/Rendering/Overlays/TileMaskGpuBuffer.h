#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace MapEditor::Rendering {

class GpuFrameContext;

/**
 * Per-floor slice within TileMaskGpuBuffer's packed page table buffer.
 * Coordinates are in mask space (relative to mask origin).
 */
struct TileMaskFloorSlice {
  int16_t mask_floor_z = 0;
  int32_t page_min_cx = 0;
  int32_t page_min_cy = 0;
  int32_t page_grid_w = 0;
  int32_t page_grid_h = 0;
  uint32_t page_table_offset = 0;
  int32_t mask_min_x = 0;
  int32_t mask_min_y = 0;
  int32_t mask_max_x = -1;
  int32_t mask_max_y = -1;

  [[nodiscard]] bool isValid() const noexcept {
    return page_grid_w > 0 && page_grid_h > 0 && mask_max_x >= mask_min_x &&
           mask_max_y >= mask_min_y;
  }
};

/**
 * Pure SDL_GPU (100% ImGui-free) GPU buffer manager for Domain::ChunkTileMask.
 *
 * Maintains:
 * - A pooled StructuredBuffer<uint> of 128 B (32 x uint32_t) chunk bitmasks.
 * - A packed per-floor uint32_t page table (0 = EMPTY, 0xFFFFFFFF = SOLID,
 *   else 1 + pool_slot) enabling O(1) lookup and 0-slot solid chunks.
 * - Incremental dirty-chunk uploads via ChunkTileMask::collectDirtyChunksSince
 *   inside GpuFrameContext's existing CopyPass with zero per-frame heap allocs.
 */
class TileMaskGpuBuffer {
public:
  static constexpr uint32_t kEmptyPageEntry = 0u;
  static constexpr uint32_t kSolidPageEntry = 0xFFFFFFFFu;
  static constexpr uint32_t kWordsPerChunk = 32u;
  static constexpr uint32_t kBytesPerChunk = kWordsPerChunk * sizeof(uint32_t);

  TileMaskGpuBuffer() = default;
  ~TileMaskGpuBuffer() = default;

  TileMaskGpuBuffer(const TileMaskGpuBuffer &) = delete;
  TileMaskGpuBuffer &operator=(const TileMaskGpuBuffer &) = delete;
  TileMaskGpuBuffer(TileMaskGpuBuffer &&) noexcept = default;
  TileMaskGpuBuffer &operator=(TileMaskGpuBuffer &&) noexcept = default;

  /**
   * Synchronizes GPU buffers with `mask` by enqueuing direct CopyPass uploads
   * on `frame_ctx`. Returns queued upload byte count (0 on unchanged / rigid
   * origin skip, empty mask, or error). On error, clears active floors so
   * `hasActiveFloors()` is false.
   */
  [[nodiscard]] size_t sync(GpuFrameContext &frame_ctx,
                            const Domain::ChunkTileMask &mask);

  void shutdown() noexcept;

  [[nodiscard]] bool hasGpuBuffers() const noexcept {
    return chunk_pool_buf_.isValid() && page_table_buf_.isValid() &&
           pool_capacity_slots_ > 0u && page_table_capacity_uints_ > 0u;
  }
  [[nodiscard]] bool hasActiveFloors() const noexcept {
    return !floors_.empty() && hasGpuBuffers();
  }
  [[nodiscard]] std::span<const TileMaskFloorSlice> floors() const noexcept {
    return floors_;
  }
  [[nodiscard]] SDL_GPUBuffer *chunkPoolHandle() const noexcept {
    return chunk_pool_buf_.get();
  }
  [[nodiscard]] SDL_GPUBuffer *pageTableHandle() const noexcept {
    return page_table_buf_.get();
  }
  [[nodiscard]] uint32_t poolSlotCount() const noexcept {
    return pool_capacity_slots_;
  }

private:
  struct PagePatch {
    uint32_t index = 0;
    uint32_t value = 0;
  };

  struct FloorChunkRange {
    int16_t z = 0;
    int32_t min_cx = std::numeric_limits<int32_t>::max();
    int32_t min_cy = std::numeric_limits<int32_t>::max();
    int32_t max_cx = std::numeric_limits<int32_t>::lowest();
    int32_t max_cy = std::numeric_limits<int32_t>::lowest();
  };

  struct SyncPlan {
    bool full_pool_upload = false;
    bool full_page_upload = false;
    uint32_t full_pool_slots = 0u;
    uint32_t full_page_uints = 0u;
  };

  [[nodiscard]] bool ensureStorageBuffer(SDL_GPUDevice *device,
                                         GpuBuffer &buffer,
                                         uint32_t &capacity_units,
                                         uint32_t required_units,
                                         uint32_t initial_units,
                                         uint32_t bytes_per_unit,
                                         const char *label, bool &out_grew);
  void rebuildPageTable(const Domain::ChunkTileMask &mask);
  [[nodiscard]] bool prepareSyncPlan(SDL_GPUDevice *device,
                                     const Domain::ChunkTileMask &mask,
                                     SyncPlan &plan);
  void invalidateSyncState() noexcept;

  GpuBuffer chunk_pool_buf_;
  GpuBuffer page_table_buf_;
  uint32_t pool_capacity_slots_ = 0u;
  uint32_t page_table_capacity_uints_ = 0u;

  Core::FlatHashMap<uint64_t, uint32_t> chunk_slots_;
  std::vector<uint32_t> free_slots_;
  uint32_t next_slot_ = 0u;
  std::vector<uint32_t> cpu_pool_mirror_;

  std::vector<TileMaskFloorSlice> floors_;
  std::vector<uint32_t> cpu_page_table_;

  const Domain::ChunkTileMask *synced_mask_ptr_ = nullptr;
  uint64_t synced_mask_id_ = 0u;
  uint64_t synced_cursor_ = 0u;
  uint64_t synced_generation_ = 0u;

  // Hoisted scratch & frame-upload queues (zero per-frame heap allocations)
  std::vector<FloorChunkRange> floor_ranges_scratch_;
  std::vector<Domain::DirtyChunkDelta> dirty_scratch_;
  std::vector<uint32_t> dirty_pool_slots_scratch_;
  std::vector<PagePatch> dirty_page_patches_scratch_;
  SDL_GPUCommandBuffer *queued_cmd_ = nullptr;
  std::vector<uint32_t> queued_pool_slots_;
  std::vector<PagePatch> queued_page_patches_;
};

} // namespace MapEditor::Rendering
