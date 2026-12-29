#include "Rendering/Overlays/TileMaskGpuBuffer.h"

#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuStagingRing.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

constexpr uint32_t kInitialPoolSlots = 64u;
constexpr uint32_t kInitialPageTableUints = 1024u;

[[nodiscard]] uint32_t nextPow2AtLeast(uint32_t min_val,
                                       uint32_t initial) noexcept {
  uint32_t cap = std::max(initial, 1u);
  while (cap < min_val && cap < (1u << 30)) {
    cap <<= 1u;
  }
  return std::max(cap, min_val);
}

struct FloorChunkRange {
  int16_t z = 0;
  int32_t min_cx = std::numeric_limits<int32_t>::max();
  int32_t min_cy = std::numeric_limits<int32_t>::max();
  int32_t max_cx = std::numeric_limits<int32_t>::lowest();
  int32_t max_cy = std::numeric_limits<int32_t>::lowest();
};

} // namespace

void TileMaskGpuBuffer::shutdown() noexcept {
  chunk_pool_buf_.reset();
  page_table_buf_.reset();
  pool_capacity_slots_ = 0u;
  page_table_capacity_uints_ = 0u;
  chunk_slots_.clear();
  free_slots_.clear();
  next_slot_ = 0u;
  cpu_pool_mirror_.clear();
  floors_.clear();
  cpu_page_table_.clear();
  synced_mask_ptr_ = nullptr;
  synced_mask_id_ = 0u;
  synced_cursor_ = 0u;
  synced_generation_ = 0u;
  queued_cmd_ = nullptr;
  queued_pool_slots_.clear();
  queued_page_patches_.clear();
}

void TileMaskGpuBuffer::invalidateSyncState() noexcept {
  floors_.clear();
  synced_mask_id_ = 0u;
  synced_cursor_ = 0u;
  synced_generation_ = 0u;
}

bool TileMaskGpuBuffer::ensureStorageBuffer(SDL_GPUDevice *device,
                                            GpuBuffer &buffer,
                                            uint32_t &capacity_units,
                                            uint32_t required_units,
                                            uint32_t initial_units,
                                            uint32_t bytes_per_unit,
                                            const char *label, bool &out_grew) {
  out_grew = false;
  if (device == nullptr) {
    return false;
  }
  const uint32_t needed = std::max(required_units, 1u);
  if (buffer.isValid() && needed <= capacity_units) {
    return true;
  }

  const uint32_t new_units =
      nextPow2AtLeast(needed, std::max(initial_units, capacity_units));
  const uint64_t bytes64 =
      static_cast<uint64_t>(new_units) * static_cast<uint64_t>(bytes_per_unit);
  if (bytes64 == 0u || bytes64 > UINT32_MAX) {
    return false;
  }

  SDL_GPUBufferCreateInfo info{};
  info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
  info.size = static_cast<Uint32>(bytes64);
  GpuBuffer created(device, SDL_CreateGPUBuffer(device, &info));
  if (!created) {
    spdlog::error("TileMaskGpuBuffer: {} ({} B) failed: {}", label, bytes64,
                  SDL_GetError());
    return false;
  }
  buffer = std::move(created);
  capacity_units = new_units;
  out_grew = true;
  return true;
}

void TileMaskGpuBuffer::rebuildPageTable(const Domain::ChunkTileMask &mask) {
  floors_.clear();
  cpu_page_table_.clear();

  std::vector<FloorChunkRange> ranges;
  chunk_slots_.forEach([&](uint64_t key, uint32_t /*slot*/) {
    const Domain::ChunkCoord c = Domain::unpackChunkKey(key);
    auto it = std::find_if(ranges.begin(), ranges.end(),
                           [z = c.z](const FloorChunkRange &r) noexcept {
                             return r.z == z;
                           });
    if (it == ranges.end()) {
      ranges.push_back(FloorChunkRange{c.z, c.x, c.y, c.x, c.y});
    } else {
      it->min_cx = std::min(it->min_cx, c.x);
      it->min_cy = std::min(it->min_cy, c.y);
      it->max_cx = std::max(it->max_cx, c.x);
      it->max_cy = std::max(it->max_cy, c.y);
    }
  });

  if (ranges.empty()) {
    return;
  }

  // Sort descending by floor z (deepest -> highest, back-to-front painter order).
  std::sort(ranges.begin(), ranges.end(),
            [](const FloorChunkRange &a, const FloorChunkRange &b) noexcept {
              return a.z > b.z;
            });

  const bool single_floor = (ranges.size() == 1u);
  const Domain::Position global_min = mask.getMinTile();
  const Domain::Position global_max = mask.getMaxTile();

  for (const FloorChunkRange &r : ranges) {
    const int64_t grid_w64 = static_cast<int64_t>(r.max_cx) - r.min_cx + 1;
    const int64_t grid_h64 = static_cast<int64_t>(r.max_cy) - r.min_cy + 1;
    if (grid_w64 <= 0 || grid_h64 <= 0 || grid_w64 > 4096 || grid_h64 > 4096) {
      continue;
    }

    const int32_t grid_w = static_cast<int32_t>(grid_w64);
    const int32_t grid_h = static_cast<int32_t>(grid_h64);
    const uint32_t offset = static_cast<uint32_t>(cpu_page_table_.size());
    cpu_page_table_.resize(
        static_cast<size_t>(offset) +
            static_cast<size_t>(grid_w) * static_cast<size_t>(grid_h),
        kEmptyPageEntry);

    for (int32_t cy = r.min_cy; cy <= r.max_cy; ++cy) {
      for (int32_t cx = r.min_cx; cx <= r.max_cx; ++cx) {
        if (const uint32_t *slot =
                chunk_slots_.find(Domain::packChunkKey(cx, cy, r.z))) {
          const uint32_t entry =
              (*slot == kSolidPageEntry) ? kSolidPageEntry : (*slot + 1u);
          const size_t idx =
              static_cast<size_t>(offset) +
              static_cast<size_t>(cy - r.min_cy) * static_cast<size_t>(grid_w) +
              static_cast<size_t>(cx - r.min_cx);
          cpu_page_table_[idx] = entry;
        }
      }
    }

    int32_t t_min_x = r.min_cx * Domain::Chunk::SIZE;
    int32_t t_min_y = r.min_cy * Domain::Chunk::SIZE;
    int32_t t_max_x = r.max_cx * Domain::Chunk::SIZE + (Domain::Chunk::SIZE - 1);
    int32_t t_max_y = r.max_cy * Domain::Chunk::SIZE + (Domain::Chunk::SIZE - 1);
    if (single_floor) {
      t_min_x = std::max(t_min_x, global_min.x);
      t_min_y = std::max(t_min_y, global_min.y);
      t_max_x = std::min(t_max_x, global_max.x);
      t_max_y = std::min(t_max_y, global_max.y);
    }

    floors_.push_back(TileMaskFloorSlice{
        .mask_floor_z = r.z,
        .page_min_cx = r.min_cx,
        .page_min_cy = r.min_cy,
        .page_grid_w = grid_w,
        .page_grid_h = grid_h,
        .page_table_offset = offset,
        .mask_min_x = t_min_x,
        .mask_min_y = t_min_y,
        .mask_max_x = t_max_x,
        .mask_max_y = t_max_y,
    });
  }
}

bool TileMaskGpuBuffer::prepareSyncPlan(SDL_GPUDevice *device,
                                        const Domain::ChunkTileMask &mask,
                                        SyncPlan &plan) {
  plan = {};
  dirty_pool_slots_scratch_.clear();
  dirty_page_patches_scratch_.clear();

  if (mask.empty()) {
    floors_.clear();
    chunk_slots_.clear();
    free_slots_.clear();
    next_slot_ = 0u;
    cpu_pool_mirror_.clear();
    cpu_page_table_.clear();
    synced_mask_ptr_ = &mask;
    synced_mask_id_ = 0u;
    synced_cursor_ = 0u;
    synced_generation_ = mask.getGeneration();
    return true;
  }

  const bool same_mask_gen = (synced_mask_ptr_ == &mask) &&
                             (synced_mask_id_ == mask.getMaskId()) &&
                             (synced_generation_ == mask.getGeneration());
  if (same_mask_gen && hasActiveFloors()) {
    return true;
  }

  uint64_t next_mask_id = (synced_mask_ptr_ == &mask) ? synced_mask_id_ : 0u;
  uint64_t next_cursor = (synced_mask_ptr_ == &mask) ? synced_cursor_ : 0u;

  dirty_scratch_.clear();
  const bool incremental_ok =
      mask.collectDirtyChunksSince(next_mask_id, next_cursor, dirty_scratch_) &&
      (synced_mask_ptr_ == &mask) && hasActiveFloors();

  bool need_page_rebuild = !incremental_ok;
  if (!incremental_ok) {
    chunk_slots_.clear();
    free_slots_.clear();
    next_slot_ = 0u;
    cpu_pool_mirror_.clear();

    mask.forEachChunk([&](const Domain::ChunkCoord &coord,
                          const Domain::ChunkBitmask32 &bm) {
      if (bm.empty()) return;
      const uint64_t key = coord.pack();
      if (bm.isFull()) {
        chunk_slots_[key] = kSolidPageEntry;
        return;
      }
      const uint32_t slot = next_slot_++;
      chunk_slots_[key] = slot;
      const size_t base = static_cast<size_t>(slot) * kWordsPerChunk;
      cpu_pool_mirror_.resize(base + kWordsPerChunk);
      std::memcpy(cpu_pool_mirror_.data() + base, bm.rows.data(),
                  kBytesPerChunk);
    });
  } else {
    for (const Domain::DirtyChunkDelta &delta : dirty_scratch_) {
      const uint64_t key = delta.coord.pack();
      const Domain::ChunkBitmask32 *bm =
          delta.removed ? nullptr : mask.findChunk(delta.coord);
      uint32_t new_page_entry = kEmptyPageEntry;

      if (!bm || bm->empty()) {
        if (uint32_t *existing = chunk_slots_.find(key)) {
          if (*existing != kSolidPageEntry) free_slots_.push_back(*existing);
          chunk_slots_.erase(key);
        }
      } else if (bm->isFull()) {
        if (uint32_t *existing = chunk_slots_.find(key)) {
          if (*existing != kSolidPageEntry) {
            free_slots_.push_back(*existing);
            *existing = kSolidPageEntry;
          }
        } else {
          chunk_slots_[key] = kSolidPageEntry;
        }
        new_page_entry = kSolidPageEntry;
      } else {
        uint32_t slot = 0u;
        if (uint32_t *existing = chunk_slots_.find(key);
            existing && *existing != kSolidPageEntry) {
          slot = *existing;
        } else if (!free_slots_.empty()) {
          slot = free_slots_.back();
          free_slots_.pop_back();
          chunk_slots_[key] = slot;
        } else {
          slot = next_slot_++;
          chunk_slots_[key] = slot;
        }
        const size_t base = static_cast<size_t>(slot) * kWordsPerChunk;
        if (cpu_pool_mirror_.size() < base + kWordsPerChunk) {
          cpu_pool_mirror_.resize(base + kWordsPerChunk, 0u);
        }
        std::memcpy(cpu_pool_mirror_.data() + base, bm->rows.data(),
                    kBytesPerChunk);
        dirty_pool_slots_scratch_.push_back(slot);
        new_page_entry = slot + 1u;
      }

      if (need_page_rebuild) continue;
      auto fl_it = std::find_if(
          floors_.begin(), floors_.end(),
          [z = delta.coord.z](const TileMaskFloorSlice &s) noexcept {
            return s.mask_floor_z == z;
          });
      if (fl_it == floors_.end()) {
        if (new_page_entry != kEmptyPageEntry) need_page_rebuild = true;
        continue;
      }
      const int32_t lx = delta.coord.x - fl_it->page_min_cx;
      const int32_t ly = delta.coord.y - fl_it->page_min_cy;
      if (lx < 0 || ly < 0 || lx >= fl_it->page_grid_w ||
          ly >= fl_it->page_grid_h) {
        if (new_page_entry != kEmptyPageEntry) need_page_rebuild = true;
        continue;
      }
      const uint32_t pt_idx =
          fl_it->page_table_offset +
          static_cast<uint32_t>(ly * fl_it->page_grid_w + lx);
      if (cpu_page_table_[pt_idx] != new_page_entry) {
        cpu_page_table_[pt_idx] = new_page_entry;
        dirty_page_patches_scratch_.push_back(PagePatch{pt_idx, new_page_entry});
      }
      if (new_page_entry != kEmptyPageEntry) {
        fl_it->mask_min_x = std::min(fl_it->mask_min_x, delta.coord.x * 32);
        fl_it->mask_min_y = std::min(fl_it->mask_min_y, delta.coord.y * 32);
        fl_it->mask_max_x = std::max(fl_it->mask_max_x, delta.coord.x * 32 + 31);
        fl_it->mask_max_y = std::max(fl_it->mask_max_y, delta.coord.y * 32 + 31);
      }
    }
  }

  bool pool_grew = false;
  if (!ensureStorageBuffer(device, chunk_pool_buf_, pool_capacity_slots_,
                           next_slot_, kInitialPoolSlots, kBytesPerChunk,
                           "pool buffer", pool_grew)) {
    return false;
  }
  if (!incremental_ok && next_slot_ == 0u && pool_grew) {
    cpu_pool_mirror_.assign(kWordsPerChunk, 0u);
    plan.full_pool_upload = true;
    plan.full_pool_slots = 1u;
  } else if ((!incremental_ok || pool_grew) && next_slot_ > 0u) {
    plan.full_pool_upload = true;
    plan.full_pool_slots = next_slot_;
    dirty_pool_slots_scratch_.clear();
  }

  if (need_page_rebuild) {
    dirty_page_patches_scratch_.clear();
    rebuildPageTable(mask);
  }
  bool page_grew = false;
  if (!ensureStorageBuffer(
          device, page_table_buf_, page_table_capacity_uints_,
          static_cast<uint32_t>(cpu_page_table_.size()), kInitialPageTableUints,
          sizeof(uint32_t), "page table buffer", page_grew)) {
    return false;
  }
  if ((need_page_rebuild || page_grew) && !cpu_page_table_.empty()) {
    dirty_page_patches_scratch_.clear();
    plan.full_page_upload = true;
    plan.full_page_uints = static_cast<uint32_t>(cpu_page_table_.size());
  }

  synced_mask_ptr_ = &mask;
  synced_mask_id_ = next_mask_id;
  synced_cursor_ = next_cursor;
  synced_generation_ = mask.getGeneration();
  return true;
}

size_t TileMaskGpuBuffer::sync(GpuFrameContext &frame_ctx,
                               const Domain::ChunkTileMask &mask) {
  if (frame_ctx.device() == nullptr || frame_ctx.commandBuffer() == nullptr ||
      frame_ctx.stagingRing() == nullptr) {
    invalidateSyncState();
    return 0u;
  }

  SyncPlan plan{};
  if (!prepareSyncPlan(frame_ctx.device(), mask, plan)) {
    invalidateSyncState();
    return 0u;
  }

  if (queued_cmd_ != frame_ctx.commandBuffer()) {
    queued_pool_slots_.clear();
    queued_page_patches_.clear();
    queued_cmd_ = frame_ctx.commandBuffer();
  }

  GpuStagingRing *ring = frame_ctx.stagingRing();
  size_t uploaded_bytes = 0u;

  auto enqueueFull = [&](SDL_GPUBuffer *dst_buf, const void *src_data,
                         uint32_t bytes) -> bool {
    const auto alloc = ring->allocate(bytes, 16u);
    if (!alloc.isValid()) {
      return false;
    }
    std::memcpy(alloc.cpu_ptr, src_data, bytes);
    SDL_GPUTransferBuffer *src_buf = alloc.transfer_buffer;
    const uint32_t src_off = alloc.offset;
    frame_ctx.enqueueOverlayUpload(
        [dst_buf, src_buf, src_off, bytes](SDL_GPUCopyPass *cp,
                                           GpuStagingRing &) {
          const SDL_GPUTransferBufferLocation src{src_buf, src_off};
          const SDL_GPUBufferRegion dst{dst_buf, 0u, bytes};
          SDL_UploadToGPUBuffer(cp, &src, &dst, true);
        });
    uploaded_bytes += bytes;
    return true;
  };

  if (plan.full_pool_upload && plan.full_pool_slots > 0u) {
    if (!enqueueFull(chunk_pool_buf_.get(), cpu_pool_mirror_.data(),
                     plan.full_pool_slots * kBytesPerChunk)) {
      invalidateSyncState();
      return 0u;
    }
  } else if (!dirty_pool_slots_scratch_.empty()) {
    const uint32_t count =
        static_cast<uint32_t>(dirty_pool_slots_scratch_.size());
    const uint32_t bytes = count * kBytesPerChunk;
    const auto alloc = ring->allocate(bytes, 16u);
    if (!alloc.isValid()) {
      invalidateSyncState();
      return 0u;
    }
    auto *dst_bytes = static_cast<uint8_t *>(alloc.cpu_ptr);
    const uint32_t slot_begin = static_cast<uint32_t>(queued_pool_slots_.size());
    queued_pool_slots_.insert(queued_pool_slots_.end(),
                              dirty_pool_slots_scratch_.begin(),
                              dirty_pool_slots_scratch_.end());
    for (uint32_t i = 0u; i < count; ++i) {
      const uint32_t slot = queued_pool_slots_[slot_begin + i];
      std::memcpy(dst_bytes + static_cast<size_t>(i) * kBytesPerChunk,
                  cpu_pool_mirror_.data() +
                      static_cast<size_t>(slot) * kWordsPerChunk,
                  kBytesPerChunk);
    }
    SDL_GPUBuffer *dst_buf = chunk_pool_buf_.get();
    SDL_GPUTransferBuffer *src_buf = alloc.transfer_buffer;
    const uint32_t src_off = alloc.offset;
    frame_ctx.enqueueOverlayUpload(
        [this, dst_buf, src_buf, src_off, slot_begin, count](
            SDL_GPUCopyPass *cp, GpuStagingRing &) {
          for (uint32_t i = 0u; i < count; ++i) {
            const uint32_t slot = queued_pool_slots_[slot_begin + i];
            const SDL_GPUTransferBufferLocation src{
                src_buf, src_off + i * kBytesPerChunk};
            const SDL_GPUBufferRegion dst{dst_buf, slot * kBytesPerChunk,
                                          kBytesPerChunk};
            SDL_UploadToGPUBuffer(cp, &src, &dst, false);
          }
        });
    uploaded_bytes += bytes;
  }

  if (plan.full_page_upload && plan.full_page_uints > 0u) {
    if (!enqueueFull(page_table_buf_.get(), cpu_page_table_.data(),
                     plan.full_page_uints * sizeof(uint32_t))) {
      invalidateSyncState();
      return 0u;
    }
  } else if (!dirty_page_patches_scratch_.empty()) {
    const uint32_t count =
        static_cast<uint32_t>(dirty_page_patches_scratch_.size());
    const uint32_t bytes = count * sizeof(uint32_t);
    const auto alloc = ring->allocate(bytes, 4u);
    if (!alloc.isValid()) {
      invalidateSyncState();
      return 0u;
    }
    auto *dst_vals = static_cast<uint32_t *>(alloc.cpu_ptr);
    const uint32_t patch_begin =
        static_cast<uint32_t>(queued_page_patches_.size());
    queued_page_patches_.insert(queued_page_patches_.end(),
                                dirty_page_patches_scratch_.begin(),
                                dirty_page_patches_scratch_.end());
    for (uint32_t i = 0u; i < count; ++i) {
      dst_vals[i] = queued_page_patches_[patch_begin + i].value;
    }
    SDL_GPUBuffer *dst_buf = page_table_buf_.get();
    SDL_GPUTransferBuffer *src_buf = alloc.transfer_buffer;
    const uint32_t src_off = alloc.offset;
    frame_ctx.enqueueOverlayUpload(
        [this, dst_buf, src_buf, src_off, patch_begin, count](
            SDL_GPUCopyPass *cp, GpuStagingRing &) {
          for (uint32_t i = 0u; i < count; ++i) {
            const SDL_GPUTransferBufferLocation src{
                src_buf,
                src_off + i * static_cast<uint32_t>(sizeof(uint32_t))};
            const SDL_GPUBufferRegion dst{
                dst_buf,
                queued_page_patches_[patch_begin + i].index *
                    static_cast<uint32_t>(sizeof(uint32_t)),
                sizeof(uint32_t)};
            SDL_UploadToGPUBuffer(cp, &src, &dst, false);
          }
        });
    uploaded_bytes += bytes;
  }

  return uploaded_bytes;
}

} // namespace MapEditor::Rendering
