#include "Rendering/Tile/ChunkSpriteCache.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuStagingRing.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {
constexpr uint32_t kAllocGranularity = 64u;

uint32_t alignUp(uint32_t count) {
  return (count + kAllocGranularity - 1u) & ~(kAllocGranularity - 1u);
}
} // namespace

ChunkSpriteCache::~ChunkSpriteCache() { clear(); }

void ChunkSpriteCache::setGpuDevice(GpuDevice *device) {
  if (device_ != device) {
    clear();
    device_ = device;
  }
}

void ChunkSpriteCache::advanceFrame() {
  ++frame_counter_;
  const size_t recycle_slot = static_cast<size_t>(frame_counter_ % 3u);
  auto &bucket = deferred_frees_[recycle_slot];
  for (const auto &df : bucket) {
    returnBlockToSlab(df.slab_index, df.offset, df.size);
  }
  bucket.clear();
}

void ChunkSpriteCache::unlinkLRU(uint32_t idx) {
  CachedChunk &c = pool_[idx];
  if (c.lru_prev != INVALID_SLOT) {
    pool_[c.lru_prev].lru_next = c.lru_next;
  } else if (lru_head_ == idx) {
    lru_head_ = c.lru_next;
  }
  if (c.lru_next != INVALID_SLOT) {
    pool_[c.lru_next].lru_prev = c.lru_prev;
  } else if (lru_tail_ == idx) {
    lru_tail_ = c.lru_prev;
  }
  c.lru_prev = INVALID_SLOT;
  c.lru_next = INVALID_SLOT;
}

void ChunkSpriteCache::touchLRU(uint32_t idx) {
  if (lru_head_ == idx) {
    return;
  }
  unlinkLRU(idx);
  CachedChunk &c = pool_[idx];
  c.lru_prev = INVALID_SLOT;
  c.lru_next = lru_head_;
  if (lru_head_ != INVALID_SLOT) {
    pool_[lru_head_].lru_prev = idx;
  } else {
    lru_tail_ = idx;
  }
  lru_head_ = idx;
}

ChunkSpriteCache::CachedChunk *
ChunkSpriteCache::getOrCreate(int32_t chunk_x, int32_t chunk_y, int8_t floor) {
  const uint64_t key = makeKey(chunk_x, chunk_y, floor);
  if (uint32_t *existing = index_map_.find(key)) {
    const uint32_t idx = *existing;
    touchLRU(idx);
    return &pool_[idx];
  }

  uint32_t idx = INVALID_SLOT;
  if (!free_pool_indices_.empty()) {
    idx = free_pool_indices_.back();
    free_pool_indices_.pop_back();
  } else {
    idx = static_cast<uint32_t>(pool_.size());
    pool_.emplace_back();
  }

  CachedChunk &entry = pool_[idx];
  entry = CachedChunk{};
  entry.key = key;
  entry.z = floor;
  entry.pool_index = idx;
  entry.active = true;

  index_map_[key] = idx;
  touchLRU(idx);

  if (index_map_.size() > MAX_CACHED_CHUNKS) {
    evictLRUIfNeeded(idx);
  }
  return &pool_[idx];
}

const ChunkSpriteCache::CachedChunk *
ChunkSpriteCache::get(int32_t chunk_x, int32_t chunk_y, int8_t floor) const {
  const uint64_t key = makeKey(chunk_x, chunk_y, floor);
  if (const uint32_t *idx = index_map_.find(key)) {
    const CachedChunk &entry = pool_[*idx];
    return entry.valid ? &entry : nullptr;
  }
  return nullptr;
}

void ChunkSpriteCache::invalidate(int32_t chunk_x, int32_t chunk_y,
                                  int8_t floor) {
  const uint64_t key = makeKey(chunk_x, chunk_y, floor);
  if (uint32_t *idx = index_map_.find(key)) {
    CachedChunk &entry = pool_[*idx];
    entry.valid = false;
    entry.generation++;
  }
}

void ChunkSpriteCache::invalidateAll() {
  global_generation_++;
  pending_patches_.clear();
  for (auto &entry : pool_) {
    if (entry.active) {
      entry.valid = false;
    }
  }
}

void ChunkSpriteCache::clear() {
  pending_patches_.clear();
  for (auto &slab : slabs_) {
    slab.buffer.reset();
    slab.free_blocks.clear();
  }
  slabs_.clear();
  for (auto &df : deferred_frees_) {
    df.clear();
  }
  pool_.clear();
  free_pool_indices_.clear();
  index_map_.clear();
  lru_head_ = INVALID_SLOT;
  lru_tail_ = INVALID_SLOT;
  total_cached_instances_ = 0;
  global_generation_++;
}

void ChunkSpriteCache::evictSlot(uint32_t idx) {
  CachedChunk &entry = pool_[idx];
  if (!entry.active) {
    return;
  }
  unlinkLRU(idx);
  releaseChunkAllocation(&entry);
  index_map_.erase(entry.key);
  entry.animated_patches.clear();
  entry.creature_animated_patches.clear();
  entry.tooltip_tiles.clear();
  entry.active = false;
  entry.valid = false;
  free_pool_indices_.push_back(idx);
}

void ChunkSpriteCache::evictLRUIfNeeded(uint32_t protect_idx) {
  while (index_map_.size() > MAX_CACHED_CHUNKS && lru_tail_ != INVALID_SLOT) {
    uint32_t victim = lru_tail_;
    if (victim == protect_idx) {
      victim = pool_[victim].lru_prev;
      if (victim == INVALID_SLOT) {
        break;
      }
    }
    evictSlot(victim);
  }
}

void ChunkSpriteCache::releaseChunkAllocation(CachedChunk *chunk) {
  if (!chunk || chunk->slab_index == INVALID_SLOT) {
    return;
  }

  if (!pending_patches_.empty()) {
    const uint32_t slab_idx = chunk->slab_index;
    const uint32_t start_byte =
        chunk->base_instance * static_cast<uint32_t>(sizeof(TileInstance));
    const uint32_t end_byte =
        (chunk->base_instance + chunk->allocated_capacity) *
        static_cast<uint32_t>(sizeof(TileInstance));
    std::erase_if(pending_patches_, [&](const PendingSpriteIdPatch &p) noexcept {
      return p.slab_index == slab_idx && p.byte_offset >= start_byte &&
             p.byte_offset < end_byte;
    });
  }

  if (total_cached_instances_ >= chunk->instance_count) {
    total_cached_instances_ -= chunk->instance_count;
  } else {
    total_cached_instances_ = 0;
  }

  if (chunk->allocated_capacity > 0 && chunk->slab_index < slabs_.size()) {
    const size_t defer_slot = static_cast<size_t>(frame_counter_ % 3u);
    deferred_frees_[defer_slot].push_back(DeferredFree{
        chunk->slab_index, chunk->base_instance, chunk->allocated_capacity});
  }

  chunk->slab_index = INVALID_SLOT;
  chunk->base_instance = 0;
  chunk->instance_count = 0;
  chunk->allocated_capacity = 0;
}

void ChunkSpriteCache::returnBlockToSlab(uint32_t slab_index, uint32_t offset,
                                         uint32_t size) {
  if (slab_index >= slabs_.size() || size == 0) {
    return;
  }
  GpuSlab &slab = slabs_[slab_index];
  slab.used = (slab.used >= size) ? (slab.used - size) : 0u;

  auto &blocks = slab.free_blocks;
  auto it = std::lower_bound(
      blocks.begin(), blocks.end(), offset,
      [](const FreeBlock &b, uint32_t off) { return b.offset < off; });
  it = blocks.insert(it, FreeBlock{offset, size});

  if (it + 1 != blocks.end() && it->offset + it->size == (it + 1)->offset) {
    it->size += (it + 1)->size;
    blocks.erase(it + 1);
  }
  if (it != blocks.begin() && (it - 1)->offset + (it - 1)->size == it->offset) {
    (it - 1)->size += it->size;
    blocks.erase(it);
  }
}

bool ChunkSpriteCache::createNewSlab() {
  if (slabs_.size() >= MAX_SLABS || device_ == nullptr || !device_->isValid()) {
    return false;
  }

  constexpr uint32_t kSlabBytes =
      static_cast<uint32_t>(SLAB_CAPACITY * sizeof(TileInstance));

  SDL_GPUBufferCreateInfo info{};
  info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  info.size = kSlabBytes;

  GpuBuffer buffer(device_->handle(),
                   SDL_CreateGPUBuffer(device_->handle(), &info));
  if (!buffer) {
    spdlog::error("ChunkSpriteCache: SDL_CreateGPUBuffer ({} MiB) failed: {}",
                  kSlabBytes / (1024u * 1024u), SDL_GetError());
    return false;
  }

  GpuSlab slab;
  slab.buffer = std::move(buffer);
  slab.capacity = SLAB_CAPACITY;
  slab.used = 0;
  slab.free_blocks.push_back(FreeBlock{0u, SLAB_CAPACITY});
  slabs_.push_back(std::move(slab));
  return true;
}

bool ChunkSpriteCache::allocateInArena(uint32_t required_count,
                                       uint32_t protect_idx, uint32_t &out_slab,
                                       uint32_t &out_offset,
                                       uint32_t &out_capacity) {
  const uint32_t aligned = alignUp(required_count);
  if (aligned > SLAB_CAPACITY) {
    return false;
  }

  auto tryFind = [&]() -> bool {
    for (uint32_t s = 0; s < slabs_.size(); ++s) {
      auto &slab = slabs_[s];
      for (auto it = slab.free_blocks.begin(); it != slab.free_blocks.end();
           ++it) {
        if (it->size >= aligned) {
          out_slab = s;
          out_offset = it->offset;
          out_capacity = aligned;
          if (it->size == aligned) {
            slab.free_blocks.erase(it);
          } else {
            it->offset += aligned;
            it->size -= aligned;
          }
          slab.used += aligned;
          return true;
        }
      }
    }
    return false;
  };

  if (tryFind()) {
    return true;
  }

  if (createNewSlab() && tryFind()) {
    return true;
  }

  bool gpu_synced = false;
  auto drainDeferredSafe = [&]() {
    if (!gpu_synced && device_ != nullptr && device_->isValid()) {
      (void)device_->waitForIdle();
      gpu_synced = true;
    }
    for (auto &df_bucket : deferred_frees_) {
      for (const auto &df : df_bucket) {
        returnBlockToSlab(df.slab_index, df.offset, df.size);
      }
      df_bucket.clear();
    }
  };

  drainDeferredSafe();
  if (tryFind()) {
    return true;
  }

  int evicted = 0;
  while (lru_tail_ != INVALID_SLOT && evicted < 256) {
    uint32_t victim = lru_tail_;
    if (victim == protect_idx) {
      victim = pool_[victim].lru_prev;
      if (victim == INVALID_SLOT) {
        break;
      }
    }
    evictSlot(victim);
    ++evicted;
    if ((evicted & 15) == 0) {
      drainDeferredSafe();
      if (tryFind()) {
        return true;
      }
    }
  }
  drainDeferredSafe();
  return tryFind();
}

bool ChunkSpriteCache::uploadTiles(CachedChunk *chunk,
                                   const std::vector<TileInstance> &tiles,
                                   SDL_GPUCopyPass *copy_pass,
                                   GpuStagingRing *staging) {
  if (!chunk) {
    return false;
  }

  const uint32_t count = static_cast<uint32_t>(tiles.size());
  if (count == 0) {
    releaseChunkAllocation(chunk);
    return true;
  }
  if (device_ == nullptr || !device_->isValid()) {
    return false;
  }

  // Avoid overwriting a slice drawn within the last 2 frames while GPU
  // command buffers may still reference it.
  bool can_reuse =
      chunk->slab_index != INVALID_SLOT && count <= chunk->allocated_capacity &&
      chunk->allocated_capacity <= std::max<uint32_t>(count * 2u, 256u) &&
      chunk->last_drawn_frame + 2u < frame_counter_;

  if (can_reuse) {
    total_cached_instances_ -= chunk->instance_count;
    chunk->instance_count = count;
    total_cached_instances_ += count;
  } else {
    releaseChunkAllocation(chunk);
    uint32_t slab_idx = 0, base_inst = 0, alloc_cap = 0;
    if (!allocateInArena(count, chunk->pool_index, slab_idx, base_inst,
                         alloc_cap)) {
      spdlog::warn("ChunkSpriteCache: Arena allocation failed for {} instances",
                   count);
      return false;
    }
    chunk->slab_index = slab_idx;
    chunk->base_instance = base_inst;
    chunk->instance_count = count;
    chunk->allocated_capacity = alloc_cap;
    total_cached_instances_ += count;
  }

  GpuSlab &slab = slabs_[chunk->slab_index];
  const uint32_t byte_offset =
      chunk->base_instance * static_cast<uint32_t>(sizeof(TileInstance));
  const uint32_t byte_size =
      count * static_cast<uint32_t>(sizeof(TileInstance));

  if (copy_pass == nullptr) {
    return device_->uploadBufferImmediate(slab.buffer.get(), tiles.data(),
                                          byte_size, byte_offset);
  }

  SDL_GPUTransferBuffer *transfer_buf = nullptr;
  uint32_t transfer_offset = 0u;
  GpuTransferBuffer owned_transfer;

  if (staging != nullptr && staging->isInitialized()) {
    const auto alloc = staging->allocate(byte_size, 16u);
    if (!alloc.isValid()) {
      return false;
    }
    std::memcpy(alloc.cpu_ptr, tiles.data(), byte_size);
    staging->unmapAll();
    transfer_buf = alloc.transfer_buffer;
    transfer_offset = alloc.offset;
  } else {
    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = byte_size;
    owned_transfer.reset(
        device_->handle(),
        SDL_CreateGPUTransferBuffer(device_->handle(), &tb_info));
    if (!owned_transfer) {
      return false;
    }
    void *mapped =
        SDL_MapGPUTransferBuffer(device_->handle(), owned_transfer.get(), false);
    if (mapped == nullptr) {
      return false;
    }
    std::memcpy(mapped, tiles.data(), byte_size);
    SDL_UnmapGPUTransferBuffer(device_->handle(), owned_transfer.get());
    transfer_buf = owned_transfer.get();
  }

  SDL_GPUTransferBufferLocation src{transfer_buf, transfer_offset};
  SDL_GPUBufferRegion dst{slab.buffer.get(), byte_offset, byte_size};
  SDL_UploadToGPUBuffer(copy_pass, &src, &dst, false);
  return true;
}

void ChunkSpriteCache::queueSpriteIdPatch(const CachedChunk *chunk,
                                            uint32_t local_instance_idx,
                                            uint32_t new_sprite_id) {
  if (!chunk || chunk->slab_index == INVALID_SLOT ||
      chunk->slab_index >= slabs_.size() ||
      local_instance_idx >= chunk->instance_count) {
    return;
  }

  const uint32_t byte_offset =
      (chunk->base_instance + local_instance_idx) *
          static_cast<uint32_t>(sizeof(TileInstance)) +
      static_cast<uint32_t>(offsetof(TileInstance, sprite_id));

  pending_patches_.push_back(PendingSpriteIdPatch{
      .slab_index = chunk->slab_index,
      .byte_offset = byte_offset,
      .new_sprite_id = new_sprite_id,
  });
}

void ChunkSpriteCache::flushSpriteIdPatches(SDL_GPUCopyPass *copy_pass,
                                            GpuStagingRing &staging) {
  if (pending_patches_.empty() || copy_pass == nullptr ||
      !staging.isInitialized()) {
    return;
  }

  const uint64_t total_bytes_64 =
      static_cast<uint64_t>(pending_patches_.size()) * sizeof(uint32_t);
  if (total_bytes_64 == 0u || total_bytes_64 > UINT32_MAX) {
    pending_patches_.clear();
    return;
  }
  const uint32_t total_bytes = static_cast<uint32_t>(total_bytes_64);

  const auto alloc = staging.allocate(total_bytes, 4u);
  if (!alloc.isValid()) {
    spdlog::error("ChunkSpriteCache::flushSpriteIdPatches: staging alloc "
                  "failed");
    pending_patches_.clear();
    return;
  }

  auto *dst_ids = static_cast<uint32_t *>(alloc.cpu_ptr);
  for (size_t i = 0; i < pending_patches_.size(); ++i) {
    dst_ids[i] = pending_patches_[i].new_sprite_id;
  }
  staging.unmapAll();

  for (size_t i = 0; i < pending_patches_.size(); ++i) {
    const PendingSpriteIdPatch &p = pending_patches_[i];
    if (p.slab_index >= slabs_.size() || !slabs_[p.slab_index].buffer.isValid()) {
      continue;
    }
    SDL_GPUTransferBufferLocation src{
        alloc.transfer_buffer,
        alloc.offset + static_cast<uint32_t>(i * sizeof(uint32_t))};
    SDL_GPUBufferRegion dst{slabs_[p.slab_index].buffer.get(), p.byte_offset,
                            sizeof(uint32_t)};
    SDL_UploadToGPUBuffer(copy_pass, &src, &dst, false);
  }

  pending_patches_.clear();
}

void ChunkSpriteCache::flushSpriteIdPatches(GpuDevice &device) {
  if (pending_patches_.empty() || !device.isValid()) {
    pending_patches_.clear();
    return;
  }

  const uint64_t total_bytes_64 =
      static_cast<uint64_t>(pending_patches_.size()) * sizeof(uint32_t);
  if (total_bytes_64 == 0u || total_bytes_64 > UINT32_MAX) {
    pending_patches_.clear();
    return;
  }
  const uint32_t total_bytes = static_cast<uint32_t>(total_bytes_64);

  SDL_GPUTransferBufferCreateInfo tb_info{};
  tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  tb_info.size = total_bytes;
  GpuTransferBuffer staging(
      device.handle(),
      SDL_CreateGPUTransferBuffer(device.handle(), &tb_info));
  if (!staging) {
    pending_patches_.clear();
    return;
  }

  void *mapped = SDL_MapGPUTransferBuffer(device.handle(), staging.get(), false);
  if (mapped == nullptr) {
    pending_patches_.clear();
    return;
  }
  auto *dst_ids = static_cast<uint32_t *>(mapped);
  for (size_t i = 0; i < pending_patches_.size(); ++i) {
    dst_ids[i] = pending_patches_[i].new_sprite_id;
  }
  SDL_UnmapGPUTransferBuffer(device.handle(), staging.get());

  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device.handle());
  if (cmd == nullptr) {
    pending_patches_.clear();
    return;
  }
  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  if (copy_pass == nullptr) {
    SDL_CancelGPUCommandBuffer(cmd);
    pending_patches_.clear();
    return;
  }

  for (size_t i = 0; i < pending_patches_.size(); ++i) {
    const PendingSpriteIdPatch &p = pending_patches_[i];
    if (p.slab_index >= slabs_.size() || !slabs_[p.slab_index].buffer.isValid()) {
      continue;
    }
    SDL_GPUTransferBufferLocation src{
        staging.get(), static_cast<uint32_t>(i * sizeof(uint32_t))};
    SDL_GPUBufferRegion dst{slabs_[p.slab_index].buffer.get(), p.byte_offset,
                            sizeof(uint32_t)};
    SDL_UploadToGPUBuffer(copy_pass, &src, &dst, false);
  }

  SDL_EndGPUCopyPass(copy_pass);
  (void)SDL_SubmitGPUCommandBuffer(cmd);
  pending_patches_.clear();
}

} // namespace MapEditor::Rendering
