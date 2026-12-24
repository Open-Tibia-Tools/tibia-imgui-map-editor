#pragma once
#include "Core/FlatHashMap.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/GLHandle.h"
#include "Rendering/Tile/AnimatedPatch.h"
#include <array>
#include <cstdint>
#include <vector>

namespace MapEditor {

namespace Domain {
class Tile;
}

namespace Rendering {

/**
 * GPU Mega-Buffer Arena + O(1) LRU Chunk Cache.
 *
 * ARCHITECTURE:
 * - Allocates fixed-size GPU slabs (24 MB = 524,288 TileInstances each) with
 *   a coalescing free-list allocator and 3-frame deferred block recycling.
 * - Eliminates per-chunk VBO creation/destruction and per-chunk GL state
 *   changes; all visible chunks in a slab render in ONE glMultiDrawElementsIndirect
 *   draw call while preserving strict Painter's Algorithm chunk order.
 * - Stores ZERO CPU TileInstance copies after upload (uses one shared scratch
 *   buffer during generation), cutting RAM footprint from gigabytes to ~2 MB.
 * - Keeps recently visited floors warm via LRU instead of destructive floor
 *   pruning, eliminating floor-switch stutter.
 */
class ChunkSpriteCache {
public:
  static constexpr uint32_t SLAB_CAPACITY = 524288u;  // 512k instances = 24 MB/slab
  static constexpr uint32_t MAX_SLABS = 12u;          // ~288 MB VRAM budget
  static constexpr size_t MAX_CACHED_CHUNKS = 8192u;
  static constexpr uint32_t INVALID_SLOT = UINT32_MAX;

  struct CachedChunk {
    uint64_t key = 0;
    uint32_t slab_index = INVALID_SLOT;
    uint32_t base_instance = 0;
    uint32_t instance_count = 0;
    uint32_t allocated_capacity = 0;

    uint64_t generation = 0;
    uint64_t view_key = 0;
    uint64_t selection_revision = 0;
    uint64_t last_drawn_frame = 0;
    uint32_t chunk_version = 0;
    size_t atlas_sprite_count = 0;
    int64_t last_anim_ms = -1;
    int64_t last_creature_anim_ms = -1;
    int8_t z = 0;
    bool valid = false;
    bool has_pending_sprites = false;
    bool has_pending_anim_sprites = false;

    std::vector<AnimatedPatch> animated_patches;
    std::vector<CreatureAnimatedPatch> creature_animated_patches;
    std::vector<const Domain::Tile *> tooltip_tiles;

    // Intrusive doubly-linked LRU pointers (indices into pool_)
    uint32_t lru_prev = INVALID_SLOT;
    uint32_t lru_next = INVALID_SLOT;
    uint32_t pool_index = INVALID_SLOT;
    bool active = false;
  };

  ChunkSpriteCache() = default;
  ~ChunkSpriteCache();

  ChunkSpriteCache(const ChunkSpriteCache &) = delete;
  ChunkSpriteCache &operator=(const ChunkSpriteCache &) = delete;
  ChunkSpriteCache(ChunkSpriteCache &&) noexcept = default;
  ChunkSpriteCache &operator=(ChunkSpriteCache &&) noexcept = default;

  /**
   * Advance frame counter and recycle GPU blocks freed 3 frames ago.
   * Call once per frame before rendering chunks.
   */
  void advanceFrame();

  CachedChunk *getOrCreate(int32_t chunk_x, int32_t chunk_y, int8_t floor);
  const CachedChunk *get(int32_t chunk_x, int32_t chunk_y, int8_t floor) const;

  void invalidate(int32_t chunk_x, int32_t chunk_y, int8_t floor);
  void invalidateAll();
  void clear();

  /**
   * Retained for API compatibility. Eviction is now driven smoothly by the
   * O(1) LRU budget so rapid floor switching keeps recently visited floors hot.
   */
  void prune(int8_t min_z, int8_t max_z);

  /**
   * Upload generated TileInstances from caller/scratch buffer into the GPU
   * mega-buffer arena. Frees CPU scratch automatically (none retained per chunk).
   * @return true if empty or uploaded successfully; false if arena allocation failed.
   */
  bool uploadTiles(CachedChunk *chunk, const std::vector<TileInstance> &tiles);

  /**
   * Patch a single sprite_id field inside a cached chunk's GPU allocation
   * (4-byte targeted glBufferSubData for animated items).
   */
  void patchSpriteId(const CachedChunk *chunk, uint32_t local_instance_index,
                     uint32_t new_sprite_id);

  /**
   * Get OpenGL VBO handle for a chunk's backing arena slab (0 if empty/invalid).
   */
  GLuint getSlabVBO(uint32_t slab_index) const {
    return (slab_index < slabs_.size() && slabs_[slab_index].vbo.isValid())
               ? slabs_[slab_index].vbo.get()
               : 0u;
  }

  /**
   * Reusable scratch vector for building a chunk's TileInstances with zero
   * per-chunk heap allocations.
   */
  std::vector<TileInstance> &getBuildScratch() { return build_scratch_; }

  void setUsePersistentMapping(bool enabled) {
    use_persistent_mapping_ = enabled;
  }

  bool isSlabPersistentlyMapped(uint32_t slab_index) const {
    return slab_index < slabs_.size() && slabs_[slab_index].mapped_ptr != nullptr;
  }

  uint64_t getGlobalGeneration() const { return global_generation_; }
  uint64_t getFrameCounter() const { return frame_counter_; }
  size_t getCacheSize() const { return index_map_.size(); }
  size_t getTotalSprites() const { return total_cached_instances_; }

private:
  struct FreeBlock {
    uint32_t offset = 0;
    uint32_t size = 0;
  };

  struct DeferredFree {
    uint32_t slab_index = 0;
    uint32_t offset = 0;
    uint32_t size = 0;
  };

  struct GpuSlab {
    DeferredVBOHandle vbo;
    TileInstance *mapped_ptr = nullptr;
    uint32_t capacity = 0;
    uint32_t used = 0;
    std::vector<FreeBlock> free_blocks;
  };

  static uint64_t makeKey(int32_t chunk_x, int32_t chunk_y, int8_t floor) {
    uint64_t key = 0;
    key |= (static_cast<uint64_t>(chunk_x + 0x800000) & 0xFFFFFFu) << 32;
    key |= (static_cast<uint64_t>(chunk_y + 0x800000) & 0xFFFFFFu) << 8;
    key |= static_cast<uint64_t>(static_cast<uint8_t>(floor));
    return key;
  }

  void touchLRU(uint32_t idx);
  void unlinkLRU(uint32_t idx);
  void evictLRUIfNeeded(uint32_t protect_idx);
  void evictSlot(uint32_t idx);

  void releaseChunkAllocation(CachedChunk *chunk);
  bool allocateInArena(uint32_t required_count, uint32_t protect_idx,
                       uint32_t &out_slab, uint32_t &out_offset,
                       uint32_t &out_capacity);
  bool createNewSlab();
  void returnBlockToSlab(uint32_t slab_index, uint32_t offset, uint32_t size);

  std::vector<GpuSlab> slabs_;
  std::array<std::vector<DeferredFree>, 3> deferred_frees_;
  uint64_t frame_counter_ = 0;

  std::vector<CachedChunk> pool_;
  std::vector<uint32_t> free_pool_indices_;
  Core::FlatHashMap<uint64_t, uint32_t> index_map_;

  uint32_t lru_head_ = INVALID_SLOT; // Most recently used
  uint32_t lru_tail_ = INVALID_SLOT; // Least recently used

  std::vector<TileInstance> build_scratch_;
  uint64_t global_generation_ = 0;
  size_t total_cached_instances_ = 0;
  bool use_persistent_mapping_ = true;
};

} // namespace Rendering
} // namespace MapEditor
