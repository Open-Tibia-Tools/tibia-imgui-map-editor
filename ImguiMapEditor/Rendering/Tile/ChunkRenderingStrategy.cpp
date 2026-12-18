#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Core/Config.h"
#include "IO/Readers/DatReaderBase.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ViewSettings.h"
#include "Utils/SpriteUtils.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace {
constexpr float TILE_SIZE = MapEditor::Config::Rendering::TILE_SIZE;
}

namespace MapEditor {
namespace Rendering {

ChunkRenderingStrategy::Context::Context(RenderState &s,
                                         const AnimationTicks &ticks,
                                         std::vector<uint32_t> &missing,
                                         int &rendered, int z, float offset,
                                         const Domain::Chunk &chunk,
                                         uint64_t vkey, bool animate)
    : state(s), anim_ticks(ticks), missing_sprites(missing),
      tiles_rendered(rendered), floor_z(z), floor_offset(offset),
      view_key(vkey), animate_items(animate) {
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
    constexpr size_t kGrain = 4u;
    while (true) {
      const size_t begin = next_job.fetch_add(kGrain, std::memory_order_relaxed);
      if (begin >= total) break;
      const size_t end = std::min(begin + kGrain, total);
      for (size_t idx = begin; idx < end; ++idx) {
        Job &job = jobs[idx];
        const Domain::Chunk &chunk = *job.chunk;
        job.tiles.clear();
        if (job.tiles.capacity() < static_cast<size_t>(chunk.getNonEmptyCount()) * 2u) {
          job.tiles.reserve(static_cast<size_t>(chunk.getNonEmptyCount()) * 2u);
        }
        job.patches.clear();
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
    const Services::ViewSettings &s, bool secondary_active) noexcept {
  uint64_t key = 0;
  key |= (static_cast<uint64_t>(s.ghost_items) << 0);
  key |= (static_cast<uint64_t>(s.show_creatures) << 1);
  key |= (static_cast<uint64_t>(s.show_blocking) << 2);
  key |= (static_cast<uint64_t>(s.show_special_tiles) << 3);
  key |= (static_cast<uint64_t>(s.show_houses) << 4);
  key |= (static_cast<uint64_t>(s.highlight_items) << 5);
  key |= (static_cast<uint64_t>(s.highlight_locked_doors) << 6);
  key |= (static_cast<uint64_t>(s.show_invalid_items) << 7);
  key |= (static_cast<uint64_t>(s.show_wall_outline) << 8);
  key |= (static_cast<uint64_t>(secondary_active) << 9);
  return key;
}

void ChunkRenderingStrategy::prewarmColdChunks(
    const std::vector<VisibleChunk> &visible_chunks, RenderState &state,
    const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
    int floor_z, uint64_t view_key, bool animate_items) {
  const AnimationTicks effective_ticks =
      animate_items ? anim_ticks : AnimationTicks{};
  if (visible_chunks.size() < 16u || !tile_renderer_.canParallelPrewarm() ||
      !sprite_manager_.isAsyncEnabled()) {
    return;
  }

  auto &cache = state.chunk_cache;
  const uint64_t global_gen = cache.getGlobalGeneration();
  const size_t current_atlas_count = sprite_manager_.getAtlasSpriteCount();

  // First count eligible cold chunks without allocating pool unless needed
  size_t cold_count = 0;
  for (const VisibleChunk &vc : visible_chunks) {
    const Domain::Chunk *c = vc.chunk;
    if (!c || c->getCreatureCount() > 0 ||
        tile_renderer_.hasSelectionOverlap(c->world_x, c->world_y, floor_z)) {
      continue;
    }
    const auto *existing =
        cache.get(c->world_x >> 5, c->world_y >> 5, static_cast<int8_t>(floor_z));
    const bool valid =
        existing && existing->generation >= global_gen &&
        existing->chunk_version == c->getContentVersion() &&
        existing->view_key == view_key &&
        (!existing->has_pending_sprites ||
         existing->atlas_sprite_count == current_atlas_count);
    if (!valid) {
      ++cold_count;
    }
  }
  if (cold_count < 16u) {
    return;
  }

  if (!build_pool_) {
    const size_t hw = std::max<size_t>(2u, std::thread::hardware_concurrency());
    const size_t num_workers = std::clamp<size_t>(hw / 2u, 2u, 7u);
    build_pool_ = std::make_unique<ParallelBuildPool>(num_workers);
  }

  auto &jobs = build_pool_->jobs;
  jobs.resize(cold_count);
  size_t k = 0;
  for (const VisibleChunk &vc : visible_chunks) {
    const Domain::Chunk *c = vc.chunk;
    if (!c || c->getCreatureCount() > 0 ||
        tile_renderer_.hasSelectionOverlap(c->world_x, c->world_y, floor_z)) {
      continue;
    }
    const auto *existing =
        cache.get(c->world_x >> 5, c->world_y >> 5, static_cast<int8_t>(floor_z));
    const bool valid =
        existing && existing->generation >= global_gen &&
        existing->chunk_version == c->getContentVersion() &&
        existing->view_key == view_key &&
        (!existing->has_pending_sprites ||
         existing->atlas_sprite_count == current_atlas_count);
    if (!valid && k < cold_count) {
      jobs[k].chunk = c;
      ++k;
    }
  }
  jobs.resize(k);
  if (jobs.empty()) {
    return;
  }

  // Fork-join build on immutable ChunkedMap + AtlasManager (zero GL calls)
  build_pool_->execute(tile_renderer_, effective_ticks, floor_z);

  // Main-thread commit to persistent-mapped GPU arena
  for (auto &job : jobs) {
    const Domain::Chunk *c = job.chunk;
    auto *cached = cache.getOrCreate(c->world_x >> 5, c->world_y >> 5,
                                     static_cast<int8_t>(floor_z));
    if (!cached) continue;
    const bool uploaded = cache.uploadTiles(cached, job.tiles);
    cached->animated_patches.swap(job.patches);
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
    cached->generation = global_gen;
    cached->last_anim_ms = effective_ticks.global_ms;
    cached->valid = uploaded;
  }
}

void ChunkRenderingStrategy::renderFromCache(
    ChunkSpriteCache::CachedChunk *cached, const ChunkSpriteCache &cache) {
  if (!cached || cached->instance_count == 0 ||
      cached->slab_index == ChunkSpriteCache::INVALID_SLOT) {
    return;
  }
  const GLuint slab_vbo = cache.getSlabVBO(cached->slab_index);
  if (slab_vbo != 0) {
    cached->last_drawn_frame = cache.getFrameCounter();
    sprite_batch_.queueArenaChunk(slab_vbo, cached->base_instance,
                                  cached->instance_count);
  }
}

ChunkSpriteCache::CachedChunk *
ChunkRenderingStrategy::renderCached(const Domain::Chunk &chunk,
                                     const Context &ctx) {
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
      (!cached->has_pending_sprites ||
       cached->atlas_sprite_count == current_atlas_count);

  if (!cache_valid) {
    generateCachedChunk(chunk, ctx, cached);
  } else {
    ctx.tiles_rendered += chunk.getNonEmptyCount();
    const bool has_anim = !cached->animated_patches.empty() ||
                          !cached->creature_animated_patches.empty();
    if (ctx.animate_items && has_anim &&
        (ctx.anim_ticks.global_ms != cached->last_anim_ms ||
         (cached->has_pending_anim_sprites &&
          cached->atlas_sprite_count != current_atlas_count))) {
      updateAnimatedPatches(cached, ctx);
    }
  }

  renderFromCache(cached, cache);
  return cached;
}

void ChunkRenderingStrategy::generateCachedChunk(
    const Domain::Chunk &chunk, const Context &ctx,
    ChunkSpriteCache::CachedChunk *cached) {
  auto &cache = ctx.state.chunk_cache;
  auto &scratch = cache.getBuildScratch();
  scratch.clear();
  scratch.reserve(static_cast<size_t>(chunk.getNonEmptyCount()) * 2u);

  cached->animated_patches.clear();
  cached->creature_animated_patches.clear();
  cached->tooltip_tiles.clear();

  const size_t missing_before = ctx.missing_sprites.size();

  // Store UNSHIFTED world pixel coordinates (floor_offset is applied on GPU
  // via floor_mvp translation in beginTileBatch).
  const AnimationTicks effective_ticks =
      ctx.animate_items ? ctx.anim_ticks : AnimationTicks{};
  const float base_world_px_x = static_cast<float>(ctx.chunk_wx) * TILE_SIZE;
  const float base_world_px_y = static_cast<float>(ctx.chunk_wy) * TILE_SIZE;

  // ISOMETRIC DIAGONAL ITERATION (OTClient Painter's Algorithm parity)
  chunk.forEachTileDiagonal([&](const Domain::Tile *tile, int lx, int ly) {
    const int tile_x = ctx.chunk_wx + lx;
    const int tile_y = ctx.chunk_wy + ly;
    const float world_x = base_world_px_x + static_cast<float>(lx) * TILE_SIZE;
    const float world_y = base_world_px_y + static_cast<float>(ly) * TILE_SIZE;

    tile_renderer_.queueTileToTileCache(
        *tile, tile_x, tile_y, ctx.floor_z, world_x, world_y, effective_ticks,
        ctx.missing_sprites, scratch, 1.0f, &cached->animated_patches,
        &cached->tooltip_tiles, &cached->creature_animated_patches);
    ctx.tiles_rendered++;
  });

  const bool uploaded = cache.uploadTiles(cached, scratch);

  cached->has_pending_sprites = (ctx.missing_sprites.size() > missing_before);
  cached->has_pending_anim_sprites = false;
  cached->atlas_sprite_count = sprite_manager_.getAtlasSpriteCount();
  cached->chunk_version = chunk.getContentVersion();
  cached->view_key = ctx.view_key;
  cached->generation = cache.getGlobalGeneration();
  cached->last_anim_ms = effective_ticks.global_ms;
  cached->valid = uploaded;
}

void ChunkRenderingStrategy::updateAnimatedPatches(
    ChunkSpriteCache::CachedChunk *cached, const Context &ctx) {
  auto &cache = ctx.state.chunk_cache;
  bool any_missing = false;
  for (auto &patch : cached->animated_patches) {
    const Domain::ItemType *t = patch.item_type;
    if (!t || t->sprite_ids.empty()) continue;
    const int frames = std::max<int>(1, t->frames);
    const int frame = ItemAnimation::getPhase(
        *t, ctx.anim_ticks.global_ms, patch.tile_x, patch.tile_y, patch.tile_z);
    const int pat_x = std::max<int>(1, t->pattern_x);
    const int pat_y = std::max<int>(1, t->pattern_y);
    const int pat_z = std::max<int>(1, t->pattern_z);
    const int layers = std::max<int>(1, t->layers);
    const int width = std::max<int>(1, t->width);
    const int height = std::max<int>(1, t->height);
    const size_t frame_stride =
        static_cast<size_t>(pat_z) * pat_y * pat_x * layers;
    size_t sprite_index =
        (static_cast<size_t>(frame % frames) * frame_stride +
         patch.pattern_layer_base) *
            static_cast<size_t>(height) * width +
        patch.cell_index;
    if (sprite_index >= t->sprite_ids.size()) sprite_index %= t->sprite_ids.size();

    uint32_t new_id = t->sprite_ids[sprite_index];
    if (new_id > 0 && patch.sprite_id_offset > 0) new_id += patch.sprite_id_offset;
    if (new_id != 0 && new_id != patch.current_sprite_id) {
      if (sprite_manager_.getSpriteRegion(new_id) != nullptr) {
        cache.patchSpriteId(cached, patch.local_instance_index, new_id);
        patch.current_sprite_id = new_id;
      } else if (!sprite_manager_.isFailed(new_id)) {
        ctx.missing_sprites.push_back(new_id);
        any_missing = true;
      }
    }
  }
  for (auto &cp : cached->creature_animated_patches) {
    if (!cp.outfit_data || !cp.sprites || cp.sprites->empty()) continue;
    const int frame = ItemAnimation::getPhaseFromFrames(
        cp.frame_count, ctx.anim_ticks.global_ms,
        cp.outfit_data->has_animation_data ? &cp.outfit_data->frame_durations
                                           : nullptr,
        cp.outfit_data->total_duration);
    const uint32_t base_idx = Utils::SpriteUtils::getSpriteIndex(
        cp.outfit_data, cp.cx, cp.cy, 0, cp.dir, cp.y_pattern, cp.z_pattern,
        frame);
    if (base_idx >= cp.sprites->size()) continue;
    const uint32_t base_id = (*cp.sprites)[base_idx];
    if (base_id == 0) continue;
    uint32_t template_id = 0;
    if (cp.outfit_data->layers >= 2) {
      const uint32_t t_idx = Utils::SpriteUtils::getSpriteIndex(
          cp.outfit_data, cp.cx, cp.cy, 1, cp.dir, cp.y_pattern, cp.z_pattern,
          frame);
      if (t_idx < cp.sprites->size()) template_id = (*cp.sprites)[t_idx];
    }
    const auto [region, lut_id] =
        sprite_manager_.getCreatureSpriteService()
            .getColorizedOutfitRegionWithId(base_id, template_id, cp.head,
                                            cp.body, cp.legs, cp.feet);
    if (region) {
      if (lut_id != cp.current_lut_id) {
        cache.patchSpriteId(cached, cp.local_instance_index, lut_id);
        cp.current_lut_id = lut_id;
      }
    } else {
      if (!sprite_manager_.isFailed(base_id)) {
        ctx.missing_sprites.push_back(base_id);
        any_missing = true;
      }
      if (template_id != 0 && !sprite_manager_.isFailed(template_id)) {
        ctx.missing_sprites.push_back(template_id);
        any_missing = true;
      }
    }
  }
  cached->has_pending_anim_sprites = any_missing;
  cached->atlas_sprite_count = sprite_manager_.getAtlasSpriteCount();
  cached->last_anim_ms = ctx.anim_ticks.global_ms;
}

void ChunkRenderingStrategy::renderDynamic(const Domain::Chunk &chunk,
                                           const Context &ctx) {
  const AnimationTicks effective_ticks =
      ctx.animate_items ? ctx.anim_ticks : AnimationTicks{};
  chunk.forEachTileDiagonal([&](const Domain::Tile *tile, int lx, int ly) {
    const int tile_x = ctx.chunk_wx + lx;
    const int tile_y = ctx.chunk_wy + ly;
    const float screen_x =
        ctx.chunk_screen_x + static_cast<float>(lx) * TILE_SIZE;
    const float screen_y =
        ctx.chunk_screen_y + static_cast<float>(ly) * TILE_SIZE;

    tile_renderer_.queueTile(*tile, tile_x, tile_y, ctx.floor_z, screen_x,
                             screen_y, 1.0f, effective_ticks,
                             ctx.missing_sprites, &ctx.state.overlay_collector);
    ctx.tiles_rendered++;
  });
}

void ChunkRenderingStrategy::renderEdge(const Domain::Chunk & /*chunk*/,
                                        const Context & /*ctx*/,
                                        const VisibleBounds & /*bounds*/) {}

} // namespace Rendering
} // namespace MapEditor
