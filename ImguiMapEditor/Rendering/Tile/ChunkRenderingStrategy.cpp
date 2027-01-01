#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Core/Config.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkAnimationPatcher.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace {
constexpr float TILE_SIZE = MapEditor::Config::Rendering::TILE_SIZE;
} // namespace

namespace MapEditor {
namespace Rendering {

ChunkRenderingStrategy::Context::Context(RenderState &s,
                                         const AnimationTicks &ticks,
                                         std::vector<uint32_t> &missing,
                                         int &rendered, int z, float offset,
                                         const Domain::Chunk &chunk,
                                         uint64_t vkey, bool anim_items,
                                         bool anim_creatures)
    : state(s), anim_ticks(ticks), missing_sprites(missing),
      tiles_rendered(rendered), floor_z(z), floor_offset(offset),
      view_key(vkey), animate_items(anim_items),
      animate_creatures(anim_creatures) {
  chunk_wx = chunk.world_x;
  chunk_wy = chunk.world_y;
  chunk_screen_x = chunk_wx * TILE_SIZE - floor_offset;
  chunk_screen_y = chunk_wy * TILE_SIZE - floor_offset;
}

struct ChunkRenderingStrategy::ParallelBuildPool {
  struct alignas(64) Job {
    const Domain::Chunk *chunk = nullptr;
    std::vector<TileInstance> tiles;
    std::vector<AnimatedPatch> patches;
    CompiledAnimatedPatches compiled_patches;
    std::vector<const Domain::Tile *> tooltips;
    std::vector<uint32_t> missing;
  };

  std::vector<std::thread> workers;
  std::mutex mtx;
  std::condition_variable cv_start;
  std::condition_variable cv_done;

  std::vector<Job> jobs;
  const TileRenderer *prototype = nullptr;
  AnimationTicks anim_ticks{};
  int floor_z = 7;

  std::atomic<size_t> next_job{0};
  size_t active_workers = 0;
  uint64_t batch_id = 0;
  bool stop = false;

  explicit ParallelBuildPool(size_t count) {
    workers.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      workers.emplace_back([this]() { workerLoop(); });
    }
  }

  ~ParallelBuildPool() {
    {
      std::lock_guard<std::mutex> lk(mtx);
      stop = true;
    }
    cv_start.notify_all();
    for (auto &w : workers) {
      if (w.joinable()) w.join();
    }
  }

  void runJobs(const TileRenderer &proto) {
    TileRenderer local = proto.createWorkerClone();
    const size_t total = jobs.size();
    const size_t grain = (total < 16u) ? 1u : 4u;
    while (true) {
      const size_t begin = next_job.fetch_add(grain, std::memory_order_relaxed);
      if (begin >= total) break;
      const size_t end = std::min(begin + grain, total);
      for (size_t idx = begin; idx < end; ++idx) {
        Job &job = jobs[idx];
        const Domain::Chunk &chunk = *job.chunk;
        job.tiles.clear();
        if (job.tiles.capacity() < static_cast<size_t>(chunk.getNonEmptyCount()) * 2u) {
          job.tiles.reserve(static_cast<size_t>(chunk.getNonEmptyCount()) * 2u);
        }
        job.patches.clear();
        job.compiled_patches.clear();
        job.tooltips.clear();
        job.missing.clear();

        const float base_x = static_cast<float>(chunk.world_x) * TILE_SIZE;
        const float base_y = static_cast<float>(chunk.world_y) * TILE_SIZE;
        chunk.forEachTileDiagonal([&](const Domain::Tile *tile, int lx, int ly) {
          const int tx = chunk.world_x + lx;
          const int ty = chunk.world_y + ly;
          local.queueTileToTileCache(
              *tile, tx, ty, floor_z, base_x + static_cast<float>(lx) * TILE_SIZE,
              base_y + static_cast<float>(ly) * TILE_SIZE, anim_ticks,
              job.missing, job.tiles, 1.0f, &job.patches, &job.tooltips);
        });
        compileAnimatedPatches(job.patches, anim_ticks.global_ms,
                               !job.missing.empty(), job.compiled_patches);
      }
    }
  }

  void workerLoop() {
    uint64_t seen_batch = 0;
    while (true) {
      const TileRenderer *proto = nullptr;
      {
        std::unique_lock<std::mutex> lk(mtx);
        cv_start.wait(lk, [&]() { return stop || batch_id != seen_batch; });
        if (stop) return;
        seen_batch = batch_id;
        proto = prototype;
      }
      runJobs(*proto);
      {
        std::lock_guard<std::mutex> lk(mtx);
        if (--active_workers == 0) {
          cv_done.notify_one();
        }
      }
    }
  }

  void execute(const TileRenderer &proto, const AnimationTicks &ticks, int z) {
    {
      std::lock_guard<std::mutex> lk(mtx);
      prototype = &proto;
      anim_ticks = ticks;
      floor_z = z;
      next_job.store(0u, std::memory_order_relaxed);
      active_workers = workers.size();
      ++batch_id;
    }
    cv_start.notify_all();
    runJobs(proto);
    std::unique_lock<std::mutex> lk(mtx);
    cv_done.wait(lk, [&]() { return active_workers == 0; });
  }
};

ChunkRenderingStrategy::ChunkRenderingStrategy(TileRenderer &tile_renderer,
                                               SpriteBatch &batch,
                                               Services::SpriteManager &sprites)
    : tile_renderer_(tile_renderer), sprite_batch_(batch),
      sprite_manager_(sprites) {}

ChunkRenderingStrategy::~ChunkRenderingStrategy() = default;

uint64_t ChunkRenderingStrategy::computeViewKey(
    const Services::ViewSettings &s, bool secondary_active,
    uint64_t catalog_epoch, const Domain::RenderParityFlags &parity_flags,
    std::optional<bool> effective_animate_items,
    std::optional<bool> effective_animate_creatures) noexcept {
  const bool zoom_allows_anim =
      s.zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const bool anim_items =
      effective_animate_items.value_or(s.animate_items && zoom_allows_anim);
  const bool anim_creatures = effective_animate_creatures.value_or(
      s.animate_creatures && zoom_allows_anim);

  uint64_t key = 0;
  key |= (static_cast<uint64_t>(s.ghost_items) << 0);
  key |= (static_cast<uint64_t>(s.show_creatures) << 1);
  // show_blocking, show_houses, show_special_tiles, ext shaders & tech/invalid
  // indicators are rendered outside chunk VBOs (zero chunk VBO rebuilds).
  key |= (static_cast<uint64_t>(s.highlight_items) << 5);
  key |= (static_cast<uint64_t>(s.highlight_locked_doors) << 6);
  key |= (static_cast<uint64_t>(secondary_active && s.show_invalid_items) << 7);
  key |= (static_cast<uint64_t>(s.show_wall_outline) << 8);
  key |= (static_cast<uint64_t>(secondary_active) << 9);
  key |= (static_cast<uint64_t>(anim_items) << 10);
  key |= (static_cast<uint64_t>(anim_creatures) << 11);
  key |= (static_cast<uint64_t>(s.show_as_minimap) << 12);

  // Pack RenderParityFlags into bits 16..31 (16 bits total) so fluid dialect,
  // deprecated item rendering, podium defaults, stack quirks, and visible-thing
  // cap invalidate cleanly. Saturate max_tile_visible_things to [0..15] so
  // values >= 16 never wrap around and alias 0 in the 4-bit field.
  constexpr uint8_t kMaxPackedVisibleThings = 0x0Fu;
  static_assert(kMaxPackedVisibleThings == 15u,
                "max_tile_visible_things occupies 4 bits [28..31] in view_key");
  const uint8_t clamped_visible_things =
      std::min<uint8_t>(parity_flags.max_tile_visible_things,
                        kMaxPackedVisibleThings);
  const uint64_t parity_bits =
      (static_cast<uint64_t>(static_cast<uint8_t>(parity_flags.fluid_mapping) & 0x3u) << 0) |
      (static_cast<uint64_t>(parity_flags.default_podium_direction & 0x3u) << 2) |
      (static_cast<uint64_t>(parity_flags.disallow_deprecated_items ? 1u : 0u) << 4) |
      (static_cast<uint64_t>(parity_flags.skip_zero_client_id ? 1u : 0u) << 5) |
      (static_cast<uint64_t>(static_cast<uint8_t>(parity_flags.stack_quirks) & 0x1Fu) << 6) |
      (static_cast<uint64_t>(clamped_visible_things) << 12);
  key |= (parity_bits << 16);
  key |= ((catalog_epoch & 0xFFFFFFFFULL) << 32);
  return key;
}

void ChunkRenderingStrategy::prewarmColdChunks(
    const std::vector<VisibleChunk> &visible_chunks, RenderState &state,
    const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
    int floor_z, uint64_t view_key, bool animate_items,
    SDL_GPUCopyPass *copy_pass, GpuStagingRing *staging) {
  const AnimationTicks effective_ticks =
      animate_items ? anim_ticks : AnimationTicks{};
  if (visible_chunks.size() < 4u || !tile_renderer_.canParallelPrewarm() ||
      !sprite_manager_.isAsyncEnabled()) {
    return;
  }

  auto &cache = state.chunk_cache;
  const uint64_t global_gen = cache.getGlobalGeneration();
  const size_t current_atlas_count = sprite_manager_.getAtlasSpriteCount();

  // Collect eligible cold chunks in a single pass (zero per-frame allocations).
  // Podium outfits use CreatureSpriteService (main-thread GPU uploads), so
  // chunks containing podium outfits bake on the main thread like creatures.
  prewarm_candidates_.clear();
  for (const VisibleChunk &vc : visible_chunks) {
    const Domain::Chunk *c = vc.chunk;
    if (!c || c->getCreatureCount() > 0 || c->hasPodiumOutfits() ||
        tile_renderer_.hasSelectionOverlap(c->world_x, c->world_y, floor_z)) {
      continue;
    }
    const auto *existing =
        cache.get(c->world_x >> 5, c->world_y >> 5, static_cast<int8_t>(floor_z));
    const bool valid =
        existing && existing->generation >= global_gen &&
        existing->chunk_version == c->getContentVersion() &&
        existing->view_key == view_key &&
        existing->selection_revision == 0 &&
        (!existing->has_pending_sprites ||
         existing->atlas_sprite_count == current_atlas_count);
    if (!valid) {
      prewarm_candidates_.push_back(c);
    }
  }
  if (prewarm_candidates_.size() < 4u) {
    return;
  }

  if (!build_pool_) {
    const size_t hw = std::max<size_t>(2u, std::thread::hardware_concurrency());
    const size_t num_workers = std::clamp<size_t>(hw / 2u, 2u, 7u);
    build_pool_ = std::make_unique<ParallelBuildPool>(num_workers);
  }

  auto &jobs = build_pool_->jobs;
  jobs.resize(prewarm_candidates_.size());
  for (size_t k = 0; k < prewarm_candidates_.size(); ++k) {
    jobs[k].chunk = prewarm_candidates_[k];
  }

  // Fork-join build on immutable ChunkedMap + AtlasManager (zero GL calls)
  build_pool_->execute(tile_renderer_, effective_ticks, floor_z);

  // Main-thread commit to persistent-mapped GPU arena
  for (auto &job : jobs) {
    const Domain::Chunk *c = job.chunk;
    auto *cached = cache.getOrCreate(c->world_x >> 5, c->world_y >> 5,
                                     static_cast<int8_t>(floor_z));
    if (!cached) continue;
    const bool uploaded =
        cache.uploadTiles(cached, job.tiles, copy_pass, staging);
    cached->animated_patches.swap(job.patches);
    std::swap(cached->compiled_item_patches, job.compiled_patches);
    cached->creature_animated_patches.clear();
    cached->tooltip_tiles.swap(job.tooltips);
    cached->has_pending_sprites = !job.missing.empty();
    cached->has_pending_anim_sprites = false;
    if (!job.missing.empty()) {
      missing_sprites.insert(missing_sprites.end(), job.missing.begin(),
                             job.missing.end());
    }
    cached->atlas_sprite_count = current_atlas_count;
    cached->chunk_version = c->getContentVersion();
    cached->view_key = view_key;
    cached->selection_revision = 0;
    cached->generation = global_gen;
    cached->last_anim_ms = effective_ticks.global_ms;
    cached->last_creature_anim_ms = effective_ticks.creature_ms;
    cached->valid = uploaded;
  }
}

void ChunkRenderingStrategy::renderFromCache(
    ChunkSpriteCache::CachedChunk *cached, const ChunkSpriteCache &cache) {
  if (!cached || cached->instance_count == 0 ||
      cached->slab_index == ChunkSpriteCache::INVALID_SLOT) {
    return;
  }
  if (cache.getSlabBuffer(cached->slab_index) != nullptr) {
    cached->last_drawn_frame = cache.getFrameCounter();
  }
}

ChunkSpriteCache::CachedChunk *
ChunkRenderingStrategy::renderCached(const Domain::Chunk &chunk,
                                     const Context &ctx,
                                     SDL_GPUCopyPass *copy_pass,
                                     GpuStagingRing *staging) {
  const int32_t chunk_x = chunk.world_x >> 5;
  const int32_t chunk_y = chunk.world_y >> 5;

  auto &cache = ctx.state.chunk_cache;
  auto *cached =
      cache.getOrCreate(chunk_x, chunk_y, static_cast<int8_t>(ctx.floor_z));

  const size_t current_atlas_count = sprite_manager_.getAtlasSpriteCount();

  // Floor offset is applied via uMVP matrix, NOT baked into TileInstance, so
  // switching floors NEVER invalidates cached chunk geometry!
  // Chunks with pending async sprites only rebuild when new sprites actually
  // finish uploading to the atlas (atlas_sprite_count changed).
  const bool cache_valid =
      cached && cached->valid &&
      cached->generation >= cache.getGlobalGeneration() &&
      cached->chunk_version == chunk.getContentVersion() &&
      cached->view_key == ctx.view_key &&
      cached->selection_revision == ctx.selection_revision &&
      (!cached->has_pending_sprites ||
       cached->atlas_sprite_count == current_atlas_count);

  if (!cache_valid) {
    generateCachedChunk(chunk, ctx, cached, copy_pass, staging);
  } else {
    ctx.tiles_rendered += chunk.getNonEmptyCount();
    const bool pending_anim_retry =
        cached->has_pending_anim_sprites &&
        cached->atlas_sprite_count != current_atlas_count;
    const bool need_item_patch =
        ctx.animate_items && !cached->compiled_item_patches.empty() &&
        (ctx.anim_ticks.global_ms != cached->last_anim_ms || pending_anim_retry);
    const bool need_creature_patch =
        ctx.animate_creatures && !cached->creature_animated_patches.empty() &&
        (ctx.anim_ticks.creature_ms != cached->last_creature_anim_ms ||
         pending_anim_retry);
    if (need_item_patch || need_creature_patch) {
      updateAnimatedPatches(cached, ctx, need_item_patch, need_creature_patch,
                            chunk, copy_pass, staging);
    }
  }

  renderFromCache(cached, cache);
  return cached;
}

void ChunkRenderingStrategy::generateCachedChunk(
    const Domain::Chunk &chunk, const Context &ctx,
    ChunkSpriteCache::CachedChunk *cached, SDL_GPUCopyPass *copy_pass,
    GpuStagingRing *staging) {
  auto &cache = ctx.state.chunk_cache;
  auto &scratch = cache.getBuildScratch();
  scratch.clear();
  scratch.reserve(static_cast<size_t>(chunk.getNonEmptyCount()) * 2u);
  auto &raw_patches = cache.getAnimPatchBuildScratch();
  raw_patches.clear();

  cached->animated_patches.clear();
  cached->compiled_item_patches.clear();
  cached->creature_animated_patches.clear();
  cached->tooltip_tiles.clear();

  const size_t missing_before = ctx.missing_sprites.size();

  // Store UNSHIFTED world pixel coordinates (floor_offset is applied on GPU
  // via floor_mvp translation in beginTileBatch).
  const AnimationTicks effective_ticks = AnimationTicks::calculate(
      ctx.animate_items ? ctx.anim_ticks.global_ms : 0,
      ctx.animate_creatures ? ctx.anim_ticks.creature_ms : 0);
  const float base_world_px_x = static_cast<float>(ctx.chunk_wx) * TILE_SIZE;
  const float base_world_px_y = static_cast<float>(ctx.chunk_wy) * TILE_SIZE;

  // ISOMETRIC DIAGONAL ITERATION (4-stage per-diagonal occlusion order)
  // Guard static chunk VBOs unless caching an explicit selection revision.
  {
    const bool include_selection = (ctx.selection_revision != 0u);
    std::optional<TileRenderer::ScopedSelectionClear> selection_guard;
    if (!include_selection) {
      selection_guard.emplace(tile_renderer_);
    }
    tile_renderer_.queueChunkToTileCache(
        chunk, ctx.floor_z, base_world_px_x, base_world_px_y, effective_ticks,
        ctx.missing_sprites, scratch, 1.0f, &raw_patches,
        &cached->tooltip_tiles, &cached->creature_animated_patches,
        include_selection);
  }
  ctx.tiles_rendered += chunk.getNonEmptyCount();

  const bool uploaded = cache.uploadTiles(cached, scratch, copy_pass, staging);

  cached->has_pending_sprites = (ctx.missing_sprites.size() > missing_before);
  compileAnimatedPatches(raw_patches, effective_ticks.global_ms,
                         cached->has_pending_sprites,
                         cached->compiled_item_patches);
  // RenderCacheEdgeCaseTests.cpp asserts !cached->animated_patches.empty().
  cached->animated_patches.swap(raw_patches);
  cached->has_pending_anim_sprites = false;
  cached->atlas_sprite_count = sprite_manager_.getAtlasSpriteCount();
  cached->chunk_version = chunk.getContentVersion();
  cached->view_key = ctx.view_key;
  cached->selection_revision = ctx.selection_revision;
  cached->generation = cache.getGlobalGeneration();
  cached->last_anim_ms = effective_ticks.global_ms;
  cached->last_creature_anim_ms = effective_ticks.creature_ms;
  cached->valid = uploaded;
}

void ChunkRenderingStrategy::updateAnimatedPatches(
    ChunkSpriteCache::CachedChunk *cached, const Context &ctx, bool patch_items,
    bool patch_creatures, const Domain::Chunk &chunk,
    SDL_GPUCopyPass *copy_pass, GpuStagingRing *staging) {
  if (!updateChunkAnimatedPatches(ctx.state.chunk_cache, cached, sprite_manager_,
                                  ctx.anim_ticks, patch_items, patch_creatures,
                                  ctx.missing_sprites)) {
    generateCachedChunk(chunk, ctx, cached, copy_pass, staging);
  }
}

void ChunkRenderingStrategy::renderDynamic(const Domain::Chunk &chunk,
                                           const Context &ctx) {
  const AnimationTicks effective_ticks = AnimationTicks::calculate(
      ctx.animate_items ? ctx.anim_ticks.global_ms : 0,
      ctx.animate_creatures ? ctx.anim_ticks.creature_ms : 0);
  tile_renderer_.queueChunk(chunk, ctx.floor_z, ctx.chunk_screen_x,
                            ctx.chunk_screen_y, 1.0f, effective_ticks,
                            ctx.missing_sprites, &ctx.state.overlay_collector,
                            1.0f);
  ctx.tiles_rendered += chunk.getNonEmptyCount();
}

} // namespace Rendering
} // namespace MapEditor
