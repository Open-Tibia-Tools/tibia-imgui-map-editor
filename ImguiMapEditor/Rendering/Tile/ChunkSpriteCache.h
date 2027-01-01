#pragma once

#include "Core/FlatHashMap.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Tile/AnimatedPatch.h"
#include <SDL3/SDL_gpu.h>
#include <array>
#include <cstdint>
#include <vector>

namespace MapEditor {

namespace Domain {
class Tile;
}

namespace Rendering {

class GpuDevice;
class GpuPipelineCache;
class GpuStagingRing;

/**
 * GPU Mega-Buffer Arena + O(1) LRU Chunk Cache.
 *
 * - Allocates geometrically growable GPU slabs (16 -> 64 -> 128 MiB at 32B
 *   TileInstance; up to 4 slabs = 512 MiB) via GPU-side copy-on-grow with
 *   spatial row-band slab affinity, coalescing free lists, and 3-frame
 *   deferred block/buffer recycling (zero mid-frame waitForIdle stalls).
 * - Stores ZERO CPU TileInstance copies after upload (uses one shared scratch
 *   buffer during generation).
 * - Batches animated sprite_id patches into a single copy-pass + compute flush.
 */
class ChunkSpriteCache {
public:
  static constexpr uint32_t INITIAL_SLAB_CAPACITY = 524288u;   // 16 MiB @ 32B
  static constexpr uint32_t MID_SLAB_CAPACITY = 2097152u;      // 64 MiB @ 32B
  static constexpr uint32_t MAX_SLAB_CAPACITY = 4194304u;      // 128 MiB @ 32B
  static constexpr uint32_t MAX_SLABS = 4u;                    // <= 512 MiB VRAM
  static constexpr size_t MAX_CACHED_CHUNKS = 8192u;
  static constexpr uint32_t INVALID_SLOT = UINT32_MAX;

  struct CachedChunk {
    uint64_t key = 0;
    int32_t chunk_x = 0;
    int32_t chunk_y = 0;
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
    CompiledAnimatedPatches compiled_item_patches;
    std::vector<CreatureAnimatedPatch> creature_animated_patches;
    std::vector<const Domain::Tile *> tooltip_tiles;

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

  void setGpuDevice(GpuDevice *device);
  [[nodiscard]] GpuDevice *getGpuDevice() const noexcept { return device_; }

  /**
   * Advance frame counter and recycle GPU blocks freed 3 frames ago.
   */
  void advanceFrame();

  CachedChunk *getOrCreate(int32_t chunk_x, int32_t chunk_y, int8_t floor);
  const CachedChunk *get(int32_t chunk_x, int32_t chunk_y, int8_t floor) const;

  void invalidate(int32_t chunk_x, int32_t chunk_y, int8_t floor);
  void invalidateAll();
  void clear();

  /**
   * Upload generated TileInstances from caller/scratch buffer into the GPU
   * mega-buffer arena.
   */
  bool uploadTiles(CachedChunk *chunk, const std::vector<TileInstance> &tiles,
                   SDL_GPUCopyPass *copy_pass = nullptr,
                   GpuStagingRing *staging = nullptr);

  /**
   * Queue a 4-byte sprite_id patch for animated items/creatures.
   */
  void queueSpriteIdPatch(const CachedChunk *chunk,
                          uint32_t local_instance_idx, uint32_t new_sprite_id);

  /**
   * Queue a 5-word in-place patch updating a TileInstance's rect (x, y, w, h)
   * and sprite_id via tile_patch.comp.hlsl without rebuilding the chunk.
   */
  void queueInstanceRectAndSpriteIdPatch(const CachedChunk *chunk,
                                         uint32_t local_instance_idx, float x,
                                         float y, float w, float h,
                                         uint32_t new_sprite_id);

  /**
   * Stage and upload all queued sprite_id patches into a single contiguous
   * GPU patch buffer during an active copy pass. Follow with
   * dispatchSpriteIdPatches() after ending the copy pass.
   */
  bool prepareSpriteIdPatches(SDL_GPUCopyPass *copy_pass,
                              GpuStagingRing &staging);

  /**
   * Scatter prepared sprite_id patches into slab vertex buffers via compute
   * shader (1 compute pass per touched slab instead of per-patch copy barriers).
   */
  void dispatchSpriteIdPatches(SDL_GPUCommandBuffer *cmd,
                               GpuPipelineCache &pipelines);

  [[nodiscard]] bool hasPreparedSpriteIdPatches() const noexcept {
    return !prepared_patch_runs_.empty();
  }

  [[nodiscard]] size_t getPendingPatchCount() const noexcept {
    return pending_patches_.size();
  }

  /**
   * Get SDL_GPUBuffer handle for a chunk's backing arena slab (nullptr if
   * empty/invalid).
   */
  [[nodiscard]] SDL_GPUBuffer *
  getSlabBuffer(uint32_t slab_index) const noexcept {
    return (slab_index < slabs_.size() && slabs_[slab_index].buffer.isValid())
               ? slabs_[slab_index].buffer.get()
               : nullptr;
  }

  std::vector<TileInstance> &getBuildScratch() { return build_scratch_; }
  std::vector<AnimatedPatch> &getAnimPatchBuildScratch() {
    return anim_patch_build_scratch_;
  }

  [[nodiscard]] uint64_t getGlobalGeneration() const noexcept {
    return global_generation_;
  }
  [[nodiscard]] uint64_t getFrameCounter() const noexcept {
    return frame_counter_;
  }
  [[nodiscard]] size_t getCacheSize() const noexcept {
    return index_map_.size();
  }
  [[nodiscard]] size_t getTotalSprites() const noexcept {
    return total_cached_instances_;
  }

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

  struct PendingSpriteIdPatch {
    uint32_t slab_index = 0;
    uint32_t byte_offset = 0;
    uint32_t new_sprite_id = 0;
  };

  struct PreparedPatchRun {
    uint32_t slab_index = 0;
    uint32_t first_patch = 0;
    uint32_t count = 0;
  };

  struct GpuSlab {
    GpuBuffer buffer;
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
  void evictSlot(uint32_t idx, bool defer_free = true);

  void releaseChunkAllocation(CachedChunk *chunk, bool defer_free = true);
  bool allocateInArena(uint32_t required_count, uint32_t protect_idx,
                       int32_t chunk_y, SDL_GPUCopyPass *copy_pass,
                       uint32_t &out_slab, uint32_t &out_offset,
                       uint32_t &out_capacity);
  bool createNewSlab(uint32_t min_instances);
  bool growSlab(uint32_t slab_index, uint32_t min_total_capacity,
                SDL_GPUCopyPass *copy_pass);
  bool ensurePatchBufferCapacity(uint32_t required_bytes);
  void returnBlockToSlab(uint32_t slab_index, uint32_t offset, uint32_t size);

  GpuDevice *device_ = nullptr;
  std::vector<GpuSlab> slabs_;
  std::array<std::vector<DeferredFree>, 3> deferred_frees_;
  std::array<std::vector<GpuBuffer>, 3> retired_buffers_;
  std::vector<PendingSpriteIdPatch> pending_patches_;
  std::vector<PreparedPatchRun> prepared_patch_runs_;
  GpuBuffer patch_buffer_;
  uint32_t patch_buffer_bytes_ = 0;
  uint64_t frame_counter_ = 0;

  std::vector<CachedChunk> pool_;
  std::vector<uint32_t> free_pool_indices_;
  Core::FlatHashMap<uint64_t, uint32_t> index_map_;

  uint32_t lru_head_ = INVALID_SLOT;
  uint32_t lru_tail_ = INVALID_SLOT;

  std::vector<TileInstance> build_scratch_;
  std::vector<AnimatedPatch> anim_patch_build_scratch_;
  uint64_t global_generation_ = 0;
  size_t total_cached_instances_ = 0;
};

} // namespace Rendering
} // namespace MapEditor
