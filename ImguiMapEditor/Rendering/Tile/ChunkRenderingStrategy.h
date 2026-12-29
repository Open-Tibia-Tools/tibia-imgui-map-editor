#pragma once
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Tile.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/MultiDrawIndirectRenderer.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Tile/ChunkSpriteCache.h"
#include "Rendering/Visibility/ChunkVisibilityManager.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace MapEditor {

namespace Services {
class SpriteManager;
struct ViewSettings;
}

namespace Rendering {
class TileRenderer;
class SpriteBatch;
class AtlasManager;
class GpuStagingRing;

/**
 * Strategy for rendering a map chunk via either the unified GPU mega-buffer
 * arena (cached + MDI + in-place animated sprite patching) or immediate
 * dynamic sprite batching.
 */
class ChunkRenderingStrategy {
public:
  struct Context {
    RenderState &state;
    const AnimationTicks &anim_ticks;
    std::vector<uint32_t> &missing_sprites;
    int &tiles_rendered;
    int floor_z;
    float floor_offset;
    int32_t chunk_wx;
    int32_t chunk_wy;
    float chunk_screen_x;
    float chunk_screen_y;
    uint64_t view_key = 0;
    uint64_t selection_revision = 0;
    bool animate_items = false;
    bool animate_creatures = false;

    Context(RenderState &s, const AnimationTicks &ticks,
            std::vector<uint32_t> &missing, int &rendered, int z, float offset,
            const Domain::Chunk &chunk, uint64_t vkey = 0,
            bool anim_items = false, bool anim_creatures = false);
  };

  ChunkRenderingStrategy(TileRenderer &tile_renderer, SpriteBatch &batch,
                         Services::SpriteManager &sprites);
  ~ChunkRenderingStrategy();

  static uint64_t computeViewKey(
      const Services::ViewSettings &settings,
      bool secondary_active = false,
      uint64_t catalog_epoch = 0,
      const Domain::RenderParityFlags &parity_flags = {},
      std::optional<bool> effective_animate_items = std::nullopt,
      std::optional<bool> effective_animate_creatures = std::nullopt) noexcept;

  /**
   * Build cold creature-free chunks in parallel (fork-join on immutable map
   * snapshots, then main-thread upload into the persistently mapped GPU arena)
   * when many chunks miss cache in a single frame (e.g. cold 10% zoom or rapid
   * floor jumps). Strictly preserves diagonal Painter's Algorithm order.
   */
  void prewarmColdChunks(const std::vector<VisibleChunk> &visible_chunks,
                         RenderState &state, const AnimationTicks &anim_ticks,
                         std::vector<uint32_t> &missing_sprites, int floor_z,
                         uint64_t view_key, bool animate_items = true,
                         SDL_GPUCopyPass *copy_pass = nullptr,
                         GpuStagingRing *staging = nullptr);

  /**
   * Render a chunk using the cached GPU arena + MDI path.
   * Returns pointer to the CachedChunk (for tooltip metadata access).
   */
  ChunkSpriteCache::CachedChunk *
  renderCached(const Domain::Chunk &chunk, const Context &ctx,
               SDL_GPUCopyPass *copy_pass = nullptr,
               GpuStagingRing *staging = nullptr);

  /**
   * Mark a previously generated cached chunk as drawn this frame.
   */
  void renderFromCache(ChunkSpriteCache::CachedChunk *cached,
                       const ChunkSpriteCache &cache);

  /**
   * Render a chunk using the dynamic immediate path.
   * Assumes SpriteBatch is in Sprite mode (begin called).
   */
  void renderDynamic(const Domain::Chunk &chunk, const Context &ctx);

  [[nodiscard]] MultiDrawIndirectRenderer &getIndirectRenderer() noexcept {
    return mdi_;
  }
  [[nodiscard]] const MultiDrawIndirectRenderer &
  getIndirectRenderer() const noexcept {
    return mdi_;
  }

private:
  void generateCachedChunk(const Domain::Chunk &chunk, const Context &ctx,
                           ChunkSpriteCache::CachedChunk *cached,
                           SDL_GPUCopyPass *copy_pass = nullptr,
                           GpuStagingRing *staging = nullptr);

  void updateAnimatedPatches(ChunkSpriteCache::CachedChunk *cached,
                             const Context &ctx, bool patch_items,
                             bool patch_creatures, const Domain::Chunk &chunk,
                             SDL_GPUCopyPass *copy_pass = nullptr,
                             GpuStagingRing *staging = nullptr);

  TileRenderer &tile_renderer_;
  SpriteBatch &sprite_batch_;
  Services::SpriteManager &sprite_manager_;
  std::vector<const Domain::Chunk *> prewarm_candidates_;
  MultiDrawIndirectRenderer mdi_;

  struct ParallelBuildPool;
  std::unique_ptr<ParallelBuildPool> build_pool_;
};

} // namespace Rendering
} // namespace MapEditor
