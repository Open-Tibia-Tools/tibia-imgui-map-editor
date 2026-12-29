#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/Spawn.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/MultiDrawIndirectRenderer.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "Tests/VisualParityGlCases.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class SyntheticSpriteSource final : public IO::ISpriteSource {
public:
  struct Entry {
    uint16_t w = 32, h = 32;
    uint8_t r = 0, g = 0, b = 0, a = 255;
  };
  void add(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    entries_[id] = Entry{32, 32, r, g, b, a};
    max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0xCAFEBABEu; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override {
    return {32, 32};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = entries_.find(id);
    if (it == entries_.end()) {
      return std::nullopt;
    }
    const Entry &e = it->second;
    IO::DecodedSprite s;
    s.width = e.w;
    s.height = e.h;
    s.rgba_data.resize(static_cast<size_t>(e.w) * e.h * 4u);
    for (size_t i = 0; i < static_cast<size_t>(e.w) * e.h; ++i) {
      s.rgba_data[i * 4 + 0] = e.r;
      s.rgba_data[i * 4 + 1] = e.g;
      s.rgba_data[i * 4 + 2] = e.b;
      s.rgba_data[i * 4 + 3] = e.a;
    }
    return s;
  }

private:
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

std::vector<uint8_t> readTarget(TestSupport::GpuTestContext &ctx,
                                const Rendering::GpuRenderTarget &t) {
  std::vector<uint8_t> out;
  require(t.isValid(), "Invalid GpuRenderTarget");
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), t.texture(), static_cast<uint32_t>(t.getWidth()),
              static_cast<uint32_t>(t.getHeight()), out),
          "GpuReadback failed");
  return out;
}

size_t countPixelDiffs(const std::vector<uint8_t> &a,
                       const std::vector<uint8_t> &b) {
  require(a.size() == b.size(), "Buffer size mismatch");
  size_t diffs = 0;
  for (size_t i = 0; i < a.size(); i += 4) {
    if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2] ||
        a[i + 3] != b[i + 3]) {
      ++diffs;
    }
  }
  return diffs;
}

Rendering::ChunkSpriteCache::CachedChunk *renderCachedChunk(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging,
    Rendering::ChunkRenderingStrategy &strategy, Rendering::SpriteBatch &batch,
    Services::SpriteManager &sm, Rendering::RenderState &state,
    const Domain::Chunk &chunk, int floor_z, uint64_t vkey,
    const Rendering::AnimationTicks &ticks, bool anim_items,
    bool anim_creatures, Rendering::GpuRenderTarget &rt,
    const glm::mat4 &mvp, std::vector<uint32_t> &missing, int &rendered) {
  Rendering::MultiDrawIndirectRenderer mdi;
  staging.reset();
  require(staging.mapBatch(true), "renderCachedChunk: mapBatch failed");
  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
  require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
  Rendering::ChunkRenderingStrategy::Context ctx_c(
      state, ticks, missing, rendered, floor_z, 0.0f, chunk, vkey, anim_items,
      anim_creatures);
  auto *cached = strategy.renderCached(chunk, ctx_c, cp, &staging);
  require(state.chunk_cache.prepareSpriteIdPatches(cp, staging),
          "prepareSpriteIdPatches failed");
  const bool has_draw =
      cached && cached->instance_count > 0u &&
      cached->slab_index != Rendering::ChunkSpriteCache::INVALID_SLOT;
  if (has_draw) {
    require(mdi.initialize(ctx.device()),
            "MultiDrawIndirectRenderer::initialize failed");
    mdi.addDrawRange(cached->base_instance, cached->instance_count);
    require(mdi.prepareIndirectDraws(cp, &staging),
            "prepareIndirectDraws failed");
  }
  SDL_EndGPUCopyPass(cp);
  staging.unmapAll();
  state.chunk_cache.dispatchSpriteIdPatches(cmd, pipelines);

  const SDL_GPUColorTargetInfo ct =
      rt.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
  require(rp != nullptr, "SDL_BeginGPURenderPass failed");
  if (has_draw) {
    batch.beginTiles(mvp);
    batch.recordTileSetup(cmd, rp, sm.getAtlasManager(), sm.getSpriteLUT(),
                          rt.format());
    mdi.drawIndirect(rp, state.chunk_cache.getSlabBuffer(cached->slab_index),
                     0u, static_cast<uint32_t>(mdi.getCommandCount()));
  }
  SDL_EndGPURenderPass(rp);
  ctx.submitAndWait(cmd);
  return cached;
}

void renderDynamicChunk(TestSupport::GpuTestContext &ctx,
                        Rendering::GpuStagingRing &staging,
                        Rendering::ChunkRenderingStrategy &strategy,
                        Rendering::SpriteBatch &batch,
                        Services::SpriteManager &sm,
                        Rendering::RenderState &state,
                        const Domain::Chunk &chunk, int floor_z, uint64_t vkey,
                        const Rendering::AnimationTicks &ticks, bool anim_items,
                        bool anim_creatures, Rendering::GpuRenderTarget &rt,
                        const glm::mat4 &mvp, std::vector<uint32_t> &missing,
                        int &rendered) {
  staging.reset();
  require(staging.mapBatch(true), "renderDynamicChunk: mapBatch failed");
  batch.begin(mvp);
  Rendering::ChunkRenderingStrategy::Context ctx_d(
      state, ticks, missing, rendered, floor_z, 0.0f, chunk, vkey, anim_items,
      anim_creatures);
  strategy.renderDynamic(chunk, ctx_d);
  staging.unmapAll();

  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
  require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
  batch.prepare(cp);
  SDL_EndGPUCopyPass(cp);

  const SDL_GPUColorTargetInfo ct =
      rt.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
  require(rp != nullptr, "SDL_BeginGPURenderPass failed");
  batch.record(cmd, rp, sm.getAtlasManager(), rt.format());
  SDL_EndGPURenderPass(rp);
  ctx.submitAndWait(cmd);
}

void testAnimatedItemsFlagsGhostClearAndTabs(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging) {
  auto source = std::make_shared<SyntheticSpriteSource>();
  source->add(120001, 200, 40, 40);  // ground
  source->add(120010, 255, 100, 0);  // anim frame 0 (orange)
  source->add(120011, 255, 220, 0);  // anim frame 1 (yellow)
  source->add(120012, 80, 180, 255); // anim frame 2 (blue)

  Services::SpriteManager sm(source, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {120001u, 120010u, 120011u, 120012u}) {
    require(sm.preloadSprite(id) != nullptr, "preload failed");
  }
  sm.syncLUTWithAtlas();

  Domain::ItemType ground_t, anim_t;
  ground_t.server_id = 100; ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground;
  ground_t.sprite_ids = {120001};

  anim_t.server_id = 200; anim_t.client_id = 200; anim_t.frames = 3;
  anim_t.has_animation_data = true;
  anim_t.frame_durations = {{300, 300}, {300, 300}, {300, 300}};
  anim_t.total_duration = 900;
  anim_t.sprite_ids = {120010, 120011, 120012};

  Domain::ChunkedMap map;
  for (int16_t z : {int16_t(6), int16_t(7), int16_t(8)}) {
    auto *t = map.getOrCreateTile(2, 2, z);
    t->emplaceGround(100, &ground_t);
    if (z == 7) {
      auto it = std::make_unique<Domain::Item>(200);
      it->setType(&anim_t);
      t->addItem(std::move(it));
      auto *t_ground = map.getOrCreateTile(3, 2, 7);
      t_ground->emplaceGround(100, &ground_t);
    }
  }

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");
  Services::ViewSettings settings;
  settings.show_special_tiles = true;
  settings.show_houses = true;
  settings.show_invalid_items = true;
  settings.show_creatures = true;
  settings.show_all_floors = true;

  Rendering::TileRenderer tile_renderer(batch, sm, nullptr, &settings);
  Rendering::ChunkRenderingStrategy strategy(tile_renderer, batch, sm);
  Rendering::RenderState state(nullptr);
  require(state.ensureGpuInitialized(ctx.device(), pipelines),
          "RenderState::ensureGpuInitialized failed");

  constexpr int W = 128, H = 128;
  Rendering::GpuRenderTarget rt_c(ctx.device().handle());
  Rendering::GpuRenderTarget rt_d(ctx.device().handle());
  require(rt_c.resize(W, H) && rt_d.resize(W, H),
          "GpuRenderTarget::resize failed");
  const glm::mat4 mvp =
      glm::ortho(0.0f, float(W), float(H), 0.0f, -1.0f, 1.0f);
  const uint64_t vkey =
      Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  const Domain::Chunk *chunk7 = map.getChunk(0, 0, 7);
  std::vector<uint32_t> missing;
  int rendered = 0;

  // 1. Animated item in-place patchSpriteId parity across 3 phases
  std::vector<std::vector<uint8_t>> phase_images;
  uint32_t initial_slab = Rendering::ChunkSpriteCache::INVALID_SLOT;
  uint32_t initial_base = 0;
  for (int64_t ms : {int64_t(0), int64_t(350), int64_t(700)}) {
    Rendering::AnimationTicks ticks{};
    ticks.global_ms = ms;

    auto *cached = renderCachedChunk(ctx, pipelines, staging, strategy, batch,
                                     sm, state, *chunk7, 7, vkey, ticks, true,
                                     false, rt_c, mvp, missing, rendered);
    require(cached && !cached->animated_patches.empty(),
            "Expected animated_patches");
    if (ms == 0) {
      initial_slab = cached->slab_index;
      initial_base = cached->base_instance;
    } else {
      require(cached->slab_index == initial_slab &&
                  cached->base_instance == initial_base,
              "Animated patch triggered full chunk rebuild");
    }

    renderDynamicChunk(ctx, staging, strategy, batch, sm, state, *chunk7, 7,
                       vkey, ticks, true, false, rt_d, mvp, missing, rendered);
    auto px_c = readTarget(ctx, rt_c);
    auto px_d = readTarget(ctx, rt_d);
    require(countPixelDiffs(px_c, px_d) == 0,
            "Animated item cached vs dynamic parity failed at ms=" +
                std::to_string(ms));
    phase_images.push_back(std::move(px_c));
  }
  require(countPixelDiffs(phase_images[0], phase_images[1]) > 0 &&
              countPixelDiffs(phase_images[1], phase_images[2]) > 0,
          "Animated item pixels did not advance across animation phases");
  std::cout << "[PASS] Animated item in-place dispatchSpriteIdPatches parity\n";

  // 1b. Multi-chunk split + distinct slab switching across c_left and c_right
  Domain::ItemType ground_b;
  ground_b.server_id = 101; ground_b.client_id = 101;
  ground_b.group = Domain::ItemGroup::Ground;
  ground_b.sprite_ids = {120012};
  auto *t_split_l = map.getOrCreateTile(31, 1, 7);
  t_split_l->emplaceGround(100, &ground_t);
  {
    auto anim_it = std::make_unique<Domain::Item>(200);
    anim_it->setType(&anim_t);
    t_split_l->addItem(std::move(anim_it));
  }
  map.getOrCreateTile(32, 1, 7)->emplaceGround(101, &ground_b);
  const Domain::Chunk *c_left = map.getChunk(0, 0, 7);
  const Domain::Chunk *c_right = map.getChunk(1, 0, 7);
  const glm::mat4 mvp_split =
      glm::ortho(960.0f, 1088.0f, 128.0f, 0.0f, -1.0f, 1.0f);
  Rendering::AnimationTicks ticks0{}, ticks1{};
  ticks1.global_ms = 350;

  auto renderSplitDyn = [&](const Rendering::AnimationTicks &tk) {
    staging.reset();
    require(staging.mapBatch(true), "split dyn mapBatch failed");
    batch.begin(mvp_split);
    Rendering::ChunkRenderingStrategy::Context dl(state, tk, missing, rendered,
                                                  7, 0.0f, *c_left, vkey, true);
    Rendering::ChunkRenderingStrategy::Context dr(
        state, tk, missing, rendered, 7, 0.0f, *c_right, vkey, true);
    strategy.renderDynamic(*c_left, dl);
    strategy.renderDynamic(*c_right, dr);
    staging.unmapAll();

    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    batch.prepare(cp);
    SDL_EndGPUCopyPass(cp);
    const SDL_GPUColorTargetInfo ct =
        rt_d.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    batch.record(cmd, rp, sm.getAtlasManager(), rt_d.format());
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);
    return readTarget(ctx, rt_d);
  };
  const auto px_split_dyn0 = renderSplitDyn(ticks0);
  const auto px_split_dyn1 = renderSplitDyn(ticks1);
  require(countPixelDiffs(px_split_dyn0, px_split_dyn1) > 0,
          "Expected animated split tile diff");

  Rendering::RenderState sub_state(nullptr);
  require(sub_state.ensureGpuInitialized(ctx.device(), pipelines),
          "sub_state init failed");
  Rendering::MultiDrawIndirectRenderer split_mdi;
  require(split_mdi.initialize(ctx.device()), "split_mdi init failed");
  for (int step = 0; step < 2; ++step) {
    const auto &tk = (step == 0) ? ticks0 : ticks1;
    staging.reset();
    require(staging.mapBatch(true), "split cached mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    Rendering::ChunkRenderingStrategy::Context cl_ctx(
        sub_state, tk, missing, rendered, 7, 0.0f, *c_left, vkey, true);
    Rendering::ChunkRenderingStrategy::Context cr_ctx(
        sub_state, tk, missing, rendered, 7, 0.0f, *c_right, vkey, true);
    (void)strategy.renderCached(*c_left, cl_ctx, cp, &staging);
    (void)strategy.renderCached(*c_right, cr_ctx, cp, &staging);
    require(sub_state.chunk_cache.prepareSpriteIdPatches(cp, staging),
            "split prepareSpriteIdPatches failed");
    const auto *cl = sub_state.chunk_cache.get(0, 0, 7);
    const auto *cr = sub_state.chunk_cache.get(1, 0, 7);
    require(cl && cr && cr->base_instance > 0 && cl->slab_index == cr->slab_index,
            "Expected multi-chunk cache allocation with base_instance > 0 in shared slab");
    split_mdi.clear();
    split_mdi.addDrawRange(cl->base_instance, cl->instance_count);
    split_mdi.addDrawRange(cr->base_instance, cr->instance_count);
    require(split_mdi.prepareIndirectDraws(cp, &staging),
            "split prepareIndirectDraws failed");
    SDL_EndGPUCopyPass(cp);
    staging.unmapAll();
    sub_state.chunk_cache.dispatchSpriteIdPatches(cmd, pipelines);

    const SDL_GPUColorTargetInfo ct =
        rt_c.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    batch.beginTiles(mvp_split);
    batch.recordTileSetup(cmd, rp, sm.getAtlasManager(), sm.getSpriteLUT(),
                          rt_c.format());
    split_mdi.drawIndirect(rp, sub_state.chunk_cache.getSlabBuffer(cl->slab_index),
                           0u, static_cast<uint32_t>(split_mdi.getCommandCount()));
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);
    const auto actual = readTarget(ctx, rt_c);
    const auto &expected = (step == 0) ? px_split_dyn0 : px_split_dyn1;
    require(countPixelDiffs(actual, expected) == 0,
            "Multi-chunk cached + animated patch parity failed at step=" +
                std::to_string(step));
  }
  split_mdi.shutdown();
  sub_state.releaseGpuResources();
  std::cout << "[PASS] Multi-chunk ChunkSpriteCache + MDI + dispatchSpriteIdPatches parity\n";

  // 2. Tile flag / house / spawn dirty invalidation (no baked PZ tint)
  Domain::Tile *t7 = map.getTile(3, 2, 7);
  uint32_t v0 = chunk7->getContentVersion();
  t7->addFlag(Domain::TileFlag::ProtectionZone);
  require(chunk7->getContentVersion() > v0,
          "addFlag did not bump content_version");
  v0 = chunk7->getContentVersion();
  t7->setHouseId(42);
  require(chunk7->getContentVersion() > v0,
          "setHouseId did not bump content_version");
  v0 = chunk7->getContentVersion();
  t7->setSpawn(std::make_unique<Domain::Spawn>(Domain::Position(2, 2, 7), 3));
  require(chunk7->getContentVersion() > v0,
          "setSpawn did not bump content_version");
  v0 = chunk7->getContentVersion();
  t7->removeSpawn();
  require(chunk7->getContentVersion() > v0,
          "removeSpawn did not bump content_version");

  (void)renderCachedChunk(ctx, pipelines, staging, strategy, batch, sm, state,
                          *chunk7, 7, vkey, ticks0, false, false, rt_c, mvp,
                          missing, rendered);
  require(countPixelDiffs(phase_images[0], readTarget(ctx, rt_c)) == 0,
          "Legacy PZ/house tint leaked into cached chunk pixels");
  std::cout << "[PASS] Tile flag / house / spawn dirty invalidation (no baked PZ tint)\n";

  // 3. GhostFloorRenderer + TerrainPass shared view_key zero-thrashing check
  Rendering::MapRenderer map_renderer(nullptr, &sm);
  require(map_renderer.initialize(ctx.device(), pipelines, staging),
          "MapRenderer::initialize failed");
  settings.ghost_higher_floors = true;
  settings.ghost_lower_floors = true;
  settings.show_all_floors = true;
  settings.show_creatures = true;
  settings.current_floor = 7;
  map_renderer.setViewSettings(&settings);
  map_renderer.setCameraPosition(2.0f, 2.0f);
  map_renderer.setZoom(1.0f);
  map_renderer.setFloor(7);

  auto runMapRender = [&](Rendering::RenderState &rs, int w, int h) {
    staging.reset();
    require(staging.mapBatch(true), "MapRenderer mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    map_renderer.render(frame, map, rs, w, h, ticks0);
    frame.endFrame();
    staging.unmapAll();
    ctx.submitAndWait(cmd);
  };

  Rendering::RenderState ghost_state(nullptr);
  runMapRender(ghost_state, 256, 256);
  const auto *g6_before = ghost_state.chunk_cache.get(0, 0, 6);
  const auto *g8_before = ghost_state.chunk_cache.get(0, 0, 8);
  require(g6_before && g6_before->valid && g8_before && g8_before->valid,
          "Ghost floors 6 & 8 should be cached");
  const uint32_t g6_base = g6_before->base_instance;
  const uint32_t g8_base = g8_before->base_instance;
  const auto map_parity =
      Domain::resolveFormatRules(map.getFormatProfile(), nullptr,
                                 map.getVersion().items_major_version,
                                 map.getVersion().items_minor_version)
          .toRenderParityFlags();
  require(g6_before->view_key ==
              Rendering::ChunkRenderingStrategy::computeViewKey(
                  settings, false, 0, map_parity),
          "GhostFloorRenderer view_key mismatch");
  runMapRender(ghost_state, 256, 256);
  require(ghost_state.chunk_cache.get(0, 0, 6)->base_instance == g6_base &&
              ghost_state.chunk_cache.get(0, 0, 8)->base_instance == g8_base,
          "GhostFloorRenderer thrashed chunk cache across frames");
  ghost_state.releaseGpuResources();
  std::cout << "[PASS] GhostFloorRenderer zero-thrashing shared view_key\n";

  // 4. SpriteManager::clearCache() restores LUT sentinels cleanly
  sm.clearCache();
  t7->addItem(std::make_unique<Domain::Item>(9999));
  state.chunk_cache.invalidateAll();
  (void)renderCachedChunk(ctx, pipelines, staging, strategy, batch, sm, state,
                          *chunk7, 7, vkey, ticks0, false, false, rt_c, mvp,
                          missing, rendered);
  auto cleared_px = readTarget(ctx, rt_c);
  size_t non_black = 0;
  for (size_t i = 0; i < cleared_px.size(); i += 4) {
    if (cleared_px[i] || cleared_px[i + 1] || cleared_px[i + 2]) {
      ++non_black;
    }
  }
  require(non_black > 0, "Invalid placeholder invisible after clearCache()");
  std::cout << "[PASS] SpriteManager::clearCache() LUT sentinel restoration\n";

  // 5. Per-tab RenderState::last_show_all_floors isolation
  Rendering::RenderState tab_a(nullptr), tab_b(nullptr);
  settings.map_lighting_enabled = true;
  settings.show_all_floors = true;
  runMapRender(tab_a, 128, 128);
  runMapRender(tab_b, 128, 128);
  require(tab_a.last_show_all_floors == 1 && tab_b.last_show_all_floors == 1,
          "Expected per-tab last_show_all_floors == 1");
  settings.show_all_floors = false;
  runMapRender(tab_b, 128, 128);
  require(tab_b.last_show_all_floors == 0 && tab_a.last_show_all_floors == 1,
          "Tab B toggle corrupted Tab A");
  runMapRender(tab_a, 128, 128);
  require(tab_a.last_show_all_floors == 0, "Tab A missed toggle");
  tab_a.releaseGpuResources();
  tab_b.releaseGpuResources();
  map_renderer.releaseGpuResources();
  state.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] Per-tab LightingPass show_all_floors isolation\n";
}

void testReal1525IdleAnimatedCreatureParity(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging) {
  const std::filesystem::path client_dir =
      R"(C:\Users\karol\OneDrive\Desktop\Testy\tibia-client-15.25.0a00a0)";
  if (!std::filesystem::exists(client_dir / "assets" / "catalog-content.json")) {
    std::cout << "[SKIP] Real 15.25 idle creature parity (dataset not present)\n";
    return;
  }

  Services::ClientDataService cd;
  Domain::ClientVersion cv;
  cv.setVersion(1525);
  cv.setClientPath(client_dir);
  auto res = cd.load(client_dir, {}, cv, Domain::ItemDataSource::Protobuf,
                     nullptr, true);
  require(res.success, "Failed to load 15.25 client data: " + res.error);

  uint32_t anim_look = 0;
  for (uint32_t id = 1; id < 2000; ++id) {
    const auto *od = cd.getOutfitData(id);
    if (od && od->has_frame_groups && od->idle_frames > 1 &&
        !od->idle_sprite_ids.empty() && od->layers >= 2) {
      anim_look = id;
      break;
    }
  }
  require(anim_look != 0, "No idle-animated colorized outfit found in 15.25");

  const auto tmp_xml =
      std::filesystem::temp_directory_path() / "tme_test_creatures.xml";
  {
    std::ofstream out(tmp_xml);
    out << "<creatures><creature name=\"TestHero\" type=\"monster\" looktype=\""
        << anim_look
        << "\" lookhead=\"94\" lookbody=\"114\" looklegs=\"79\" lookfeet=\"95\" lookaddons=\"0\"/></creatures>\n";
  }
  require(cd.loadCreatureData(tmp_xml), "Failed to load temp creatures.xml");
  std::filesystem::remove(tmp_xml);

  Services::SpriteManager sm(cd.getSpriteSource(), true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");

  Domain::ChunkedMap map;
  auto *tile = map.getOrCreateTile(2, 2, 7);
  auto creature = std::make_unique<Domain::Creature>();
  creature->name = "TestHero";
  creature->direction = 2;
  tile->setCreature(std::move(creature));

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");
  Services::ViewSettings settings;
  settings.show_creatures = true;
  Rendering::TileRenderer tr(batch, sm, &cd, &settings);
  Rendering::ChunkRenderingStrategy strategy(tr, batch, sm);
  Rendering::RenderState state(&cd);
  require(state.ensureGpuInitialized(ctx.device(), pipelines),
          "RenderState::ensureGpuInitialized failed");

  constexpr int W = 128, H = 128;
  Rendering::GpuRenderTarget rt_c(ctx.device().handle());
  Rendering::GpuRenderTarget rt_d(ctx.device().handle());
  require(rt_c.resize(W, H) && rt_d.resize(W, H),
          "GpuRenderTarget::resize failed");
  const glm::mat4 mvp =
      glm::ortho(0.0f, float(W), float(H), 0.0f, -1.0f, 1.0f);
  const uint64_t vkey =
      Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  std::vector<uint32_t> missing;
  int rendered = 0;

  uint32_t orig_base = 0;
  std::vector<std::vector<uint8_t>> frames;
  for (int64_t ms : {int64_t(0), int64_t(450), int64_t(900)}) {
    Rendering::AnimationTicks ticks{};
    ticks.global_ms = ms;
    ticks.creature_ms = ms;

    auto *cached = renderCachedChunk(ctx, pipelines, staging, strategy, batch,
                                     sm, state, *chunk, 7, vkey, ticks, true,
                                     true, rt_c, mvp, missing, rendered);
    require(cached && !cached->creature_animated_patches.empty(),
            "Expected creature_animated_patches for lookType=" +
                std::to_string(anim_look));
    if (ms == 0) {
      orig_base = cached->base_instance;
    } else {
      require(cached->base_instance == orig_base, "Idle creature rebuilt chunk");
    }

    renderDynamicChunk(ctx, staging, strategy, batch, sm, state, *chunk, 7,
                       vkey, ticks, true, true, rt_d, mvp, missing, rendered);
    auto px_c = readTarget(ctx, rt_c);
    auto px_d = readTarget(ctx, rt_d);
    require(countPixelDiffs(px_c, px_d) == 0,
            "Idle creature parity failed at ms=" + std::to_string(ms));
    frames.push_back(std::move(px_c));
  }
  require(countPixelDiffs(frames[0], frames[1]) > 0 ||
              countPixelDiffs(frames[1], frames[2]) > 0,
          "Idle creature pixels did not change across timestamps");
  state.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] Real 15.25 idle-animated colorized creature parity (lookType="
            << anim_look << ")\n";
}

} // namespace

int main() {
  try {
    TestSupport::GpuTestContext ctx(true);
    Rendering::GpuPipelineCache pipelines;
    const auto shader_dir = Services::StoragePaths::findBundledShadersDir();
    require(pipelines.initialize(ctx.device().handle(), shader_dir),
            "GpuPipelineCache::initialize failed");
    Rendering::GpuStagingRing staging;
    require(staging.initialize(ctx.device().handle()),
            "GpuStagingRing::initialize failed");

    testAnimatedItemsFlagsGhostClearAndTabs(ctx, pipelines, staging);
    VisualParityGlCases::runVisualParityGlTests<SyntheticSpriteSource>(
        ctx, pipelines, staging, require, countPixelDiffs);
    testReal1525IdleAnimatedCreatureParity(ctx, pipelines, staging);

    staging.shutdown();
    pipelines.shutdown();
    ctx.assertZeroValidationErrors();
    std::cout << "ALL RenderCacheEdgeCaseTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
