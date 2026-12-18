#include "Rendering/Tile/ChunkSpriteCache.h"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <glad/glad.h>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Rendering {

namespace {
constexpr uint32_t kAllocGranularity = 64u;

uint32_t alignUp(uint32_t count) {
  return (count + kAllocGranularity - 1u) & ~(kAllocGranularity - 1u);
}
} // namespace

ChunkSpriteCache::~ChunkSpriteCache() { clear(); }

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
  if (lru_head_ == idx)
    return;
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
  for (auto &entry : pool_) {
    if (entry.active) {
      entry.valid = false;
    }
  }
}

void ChunkSpriteCache::clear() {
  for (auto &slab : slabs_) {
    if (slab.mapped_ptr && slab.vbo.isValid()) {
      glBindBuffer(GL_ARRAY_BUFFER, slab.vbo.get());
      glUnmapBuffer(GL_ARRAY_BUFFER);
      glBindBuffer(GL_ARRAY_BUFFER, 0);
      slab.mapped_ptr = nullptr;
    }
    slab.vbo.reset();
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

void ChunkSpriteCache::prune(int8_t /*min_z*/, int8_t /*max_z*/) {
  // Intentionally non-destructive: LRU eviction manages VRAM budget smoothly
  // while keeping recently visited floors hot for instant floor switching.
}

void ChunkSpriteCache::evictSlot(uint32_t idx) {
  CachedChunk &entry = pool_[idx];
  if (!entry.active)
    return;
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
      if (victim == INVALID_SLOT)
        break;
    }
    evictSlot(victim);
  }
}

void ChunkSpriteCache::releaseChunkAllocation(CachedChunk *chunk) {
  if (!chunk || chunk->slab_index == INVALID_SLOT)
    return;

  if (total_cached_instances_ >= chunk->instance_count) {
    total_cached_instances_ -= chunk->instance_count;
  } else {
    total_cached_instances_ = 0;
  }

  if (chunk->allocated_capacity > 0 && chunk->slab_index < slabs_.size()) {
    const size_t defer_slot = static_cast<size_t>(frame_counter_ % 3u);
    deferred_frees_[defer_slot].push_back(
        DeferredFree{chunk->slab_index, chunk->base_instance,
                     chunk->allocated_capacity});
  }

  chunk->slab_index = INVALID_SLOT;
  chunk->base_instance = 0;
  chunk->instance_count = 0;
  chunk->allocated_capacity = 0;
}

void ChunkSpriteCache::returnBlockToSlab(uint32_t slab_index, uint32_t offset,
                                         uint32_t size) {
  if (slab_index >= slabs_.size() || size == 0)
    return;
  GpuSlab &slab = slabs_[slab_index];
  slab.used = (slab.used >= size) ? (slab.used - size) : 0u;

  auto &blocks = slab.free_blocks;
  auto it = std::lower_bound(
      blocks.begin(), blocks.end(), offset,
      [](const FreeBlock &b, uint32_t off) { return b.offset < off; });
  it = blocks.insert(it, FreeBlock{offset, size});

  // Coalesce with next block
  if (it + 1 != blocks.end() && it->offset + it->size == (it + 1)->offset) {
    it->size += (it + 1)->size;
    blocks.erase(it + 1);
  }
  // Coalesce with previous block
  if (it != blocks.begin() && (it - 1)->offset + (it - 1)->size == it->offset) {
    (it - 1)->size += it->size;
    blocks.erase(it);
  }
}

bool ChunkSpriteCache::createNewSlab() {
  if (slabs_.size() >= MAX_SLABS)
    return false;

  GpuSlab slab;
  slab.vbo.create();
  if (!slab.vbo.isValid())
    return false;

  slab.capacity = SLAB_CAPACITY;
  slab.used = 0;
  const size_t bytes = static_cast<size_t>(SLAB_CAPACITY) * sizeof(TileInstance);

  glBindBuffer(GL_ARRAY_BUFFER, slab.vbo.get());
  if (use_persistent_mapping_ && glBufferStorage != nullptr &&
      glMapBufferRange != nullptr) {
    constexpr GLbitfield kFlags =
        GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glBufferStorage(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr,
                    kFlags);
    if (glGetError() == GL_NO_ERROR) {
      slab.mapped_ptr = static_cast<TileInstance *>(glMapBufferRange(
          GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(bytes), kFlags));
    }
    if (!slab.mapped_ptr) {
      // Drain any error from glBufferStorage/glMapBufferRange before falling
      // back to mutable glBufferData storage.
      while (glGetError() != GL_NO_ERROR) {
      }
      glBindBuffer(GL_ARRAY_BUFFER, 0);
      slab.vbo.reset();
      slab.vbo.create();
      glBindBuffer(GL_ARRAY_BUFFER, slab.vbo.get());
      glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr,
                   GL_DYNAMIC_DRAW);
    }
  } else {
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr,
                 GL_DYNAMIC_DRAW);
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  if (glGetError() != GL_NO_ERROR) {
    if (slab.mapped_ptr && slab.vbo.isValid()) {
      glBindBuffer(GL_ARRAY_BUFFER, slab.vbo.get());
      glUnmapBuffer(GL_ARRAY_BUFFER);
      glBindBuffer(GL_ARRAY_BUFFER, 0);
      slab.mapped_ptr = nullptr;
    }
    slab.vbo.reset();
    return false;
  }

  slab.free_blocks.push_back(FreeBlock{0u, SLAB_CAPACITY});
  slabs_.push_back(std::move(slab));
  return true;
}

bool ChunkSpriteCache::allocateInArena(uint32_t required_count,
                                       uint32_t protect_idx, uint32_t &out_slab,
                                       uint32_t &out_offset,
                                       uint32_t &out_capacity) {
  const uint32_t aligned = alignUp(required_count);
  if (aligned > SLAB_CAPACITY)
    return false;

  auto tryFind = [&]() -> bool {
    for (uint32_t s = 0; s < slabs_.size(); ++s) {
      auto &slab = slabs_[s];
      // Best-fit / first-fit scan over coalesced free blocks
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

  if (tryFind())
    return true;

  if (createNewSlab() && tryFind())
    return true;

  // Emergency arena reclaim: synchronize GPU before reclaiming blocks from
  // persistently mapped slabs that may still be in flight.
  bool gpu_synced = false;
  auto drainDeferredSafe = [&]() {
    if (!gpu_synced) {
      for (const auto &slab : slabs_) {
        if (slab.mapped_ptr != nullptr) {
          glFinish();
          gpu_synced = true;
          break;
        }
      }
    }
    for (auto &df_bucket : deferred_frees_) {
      for (const auto &df : df_bucket) {
        returnBlockToSlab(df.slab_index, df.offset, df.size);
      }
      df_bucket.clear();
    }
  };

  drainDeferredSafe();
  if (tryFind())
    return true;

  int evicted = 0;
  while (lru_tail_ != INVALID_SLOT && evicted < 256) {
    uint32_t victim = lru_tail_;
    if (victim == protect_idx) {
      victim = pool_[victim].lru_prev;
      if (victim == INVALID_SLOT)
        break;
    }
    evictSlot(victim);
    ++evicted;
    if ((evicted & 15) == 0) {
      drainDeferredSafe();
      if (tryFind())
        return true;
    }
  }
  drainDeferredSafe();
  return tryFind();
}

bool ChunkSpriteCache::uploadTiles(CachedChunk *chunk,
                                   const std::vector<TileInstance> &tiles) {
  if (!chunk)
    return false;

  const uint32_t count = static_cast<uint32_t>(tiles.size());
  if (count == 0) {
    releaseChunkAllocation(chunk);
    return true;
  }

  // Reuse existing GPU slice if it fits, isn't grossly oversized, and is not
  // potentially in-flight on the GPU (persistent mapped buffers).
  bool can_reuse =
      chunk->slab_index != INVALID_SLOT && count <= chunk->allocated_capacity &&
      chunk->allocated_capacity <= std::max<uint32_t>(count * 2u, 256u);
  if (can_reuse && chunk->slab_index < slabs_.size() &&
      slabs_[chunk->slab_index].mapped_ptr != nullptr &&
      chunk->last_drawn_frame + 2u >= frame_counter_) {
    can_reuse = false;
  }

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
  if (slab.mapped_ptr != nullptr) {
    std::memcpy(slab.mapped_ptr + chunk->base_instance, tiles.data(),
                static_cast<size_t>(count) * sizeof(TileInstance));
    return true;
  }

  const GLuint vbo = slab.vbo.get();
  const GLintptr byte_offset =
      static_cast<GLintptr>(chunk->base_instance) * sizeof(TileInstance);
  const GLsizeiptr byte_size =
      static_cast<GLsizeiptr>(count) * sizeof(TileInstance);

  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glBufferSubData(GL_ARRAY_BUFFER, byte_offset, byte_size, tiles.data());
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  return true;
}

void ChunkSpriteCache::patchSpriteId(const CachedChunk *chunk,
                                     uint32_t local_instance_index,
                                     uint32_t new_sprite_id) {
  if (!chunk || chunk->slab_index == INVALID_SLOT ||
      chunk->slab_index >= slabs_.size() ||
      local_instance_index >= chunk->instance_count) {
    return;
  }
  GpuSlab &slab = slabs_[chunk->slab_index];
  if (slab.mapped_ptr != nullptr) {
    slab.mapped_ptr[chunk->base_instance + local_instance_index].sprite_id =
        new_sprite_id;
    return;
  }
  const GLuint vbo = slab.vbo.get();
  const GLintptr byte_offset =
      static_cast<GLintptr>(chunk->base_instance + local_instance_index) *
          sizeof(TileInstance) +
      static_cast<GLintptr>(offsetof(TileInstance, sprite_id));
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glBufferSubData(GL_ARRAY_BUFFER, byte_offset, sizeof(uint32_t),
                  &new_sprite_id);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

} // namespace Rendering
} // namespace MapEditor
