#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "IO/Loader/SourceFragments.h"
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
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkAnimationPatcher.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "Tests/TestTempDir.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cstdint>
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
    uint16_t w = 32;
    uint16_t h = 32;
    uint8_t r = 0, g = 0, b = 0, a = 255;
  };

  void add(uint32_t id, uint16_t w, uint16_t h, uint8_t r, uint8_t g, uint8_t b,
           uint8_t a = 255) {
    entries_[id] = Entry{w, h, r, g, b, a};
    max_id_ = std::max(max_id_, id);
  }

  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0xA11A710Cu; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
    auto it = entries_.find(id);
    if (it == entries_.end()) {
      return {32, 32};
    }
    return {it->second.w, it->second.h};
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
    for (size_t i = 0; i < s.rgba_data.size(); i += 4u) {
      s.rgba_data[i + 0] = e.r;
      s.rgba_data[i + 1] = e.g;
      s.rgba_data[i + 2] = e.b;
      s.rgba_data[i + 3] = e.a;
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

size_t diffCount(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
  require(a.size() == b.size(), "Pixel buffer size mismatch");
  size_t diffs = 0;
  for (size_t i = 0; i < a.size(); i += 4u) {
    if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2] ||
        a[i + 3] != b[i + 3]) {
      ++diffs;
    }
  }
  return diffs;
}

std::array<uint8_t, 4> pixelAt(const std::vector<uint8_t> &px, int w, int h,
                               int x, int y) {
  require(x >= 0 && x < w && y >= 0 && y < h, "pixelAt out of bounds");
  const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
  return {px[idx], px[idx + 1], px[idx + 2], px[idx + 3]};
}

constexpr int kFboW = 256;
constexpr int kFboH = 256;

std::vector<uint8_t> renderCachedAndCheckDynamic(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging,
    Rendering::ChunkRenderingStrategy &strat, Rendering::SpriteBatch &batch,
    Services::SpriteManager &sprite_mgr, Rendering::RenderState &state,
    const Domain::Chunk &chunk, uint64_t vkey,
    const Rendering::AnimationTicks &ticks, bool anim_items,
    bool anim_creatures, Rendering::GpuRenderTarget &rt_cached,
    Rendering::GpuRenderTarget &rt_dynamic, const glm::mat4 &mvp,
    std::vector<uint32_t> &missing, int &rendered, const std::string &label) {
  {
    Rendering::MultiDrawIndirectRenderer mdi;
    staging.reset();
    require(staging.mapBatch(true), "renderCached: mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
    Rendering::ChunkRenderingStrategy::Context ctx_c(
        state, ticks, missing, rendered, 7, 0.0f, chunk, vkey, anim_items,
        anim_creatures);
    auto *cached = strat.renderCached(chunk, ctx_c, cp, &staging);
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
        rt_cached.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed");
    if (has_draw) {
      batch.beginTiles(mvp);
      batch.recordTileSetup(cmd, rp, sprite_mgr.getAtlasManager(),
                            sprite_mgr.getSpriteLUT(), rt_cached.format());
      mdi.drawIndirect(rp, state.chunk_cache.getSlabBuffer(cached->slab_index),
                       0u, static_cast<uint32_t>(mdi.getCommandCount()));
    }
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);
  }

  {
    staging.reset();
    require(staging.mapBatch(true), "renderDynamic: mapBatch failed");
    batch.begin(mvp);
    Rendering::ChunkRenderingStrategy::Context ctx_d(
        state, ticks, missing, rendered, 7, 0.0f, chunk, vkey, anim_items,
        anim_creatures);
    strat.renderDynamic(chunk, ctx_d);
    staging.unmapAll();

    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "SDL_BeginGPUCopyPass dyn failed");
    batch.prepare(cp);
    SDL_EndGPUCopyPass(cp);

    const SDL_GPUColorTargetInfo ct =
        rt_dynamic.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass dyn failed");
    batch.record(cmd, rp, sprite_mgr.getAtlasManager(), rt_dynamic.format());
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);
  }

  auto px_c = readTarget(ctx, rt_cached);
  auto px_d = readTarget(ctx, rt_dynamic);
  require(diffCount(px_c, px_d) == 0, label);
  return px_c;
}

void testAnimatedItemsAndElevationParity(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging,
    Services::SpriteManager &sprite_mgr, Rendering::SpriteBatch &batch,
    Rendering::GpuRenderTarget &rt_cached,
    Rendering::GpuRenderTarget &rt_dynamic, const glm::mat4 &mvp,
    Rendering::RenderState &state) {
  Domain::ItemType ground_t, blink_t, stack_t, table_t, cup_t;
  ground_t.server_id = 100; ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground;
  ground_t.sprite_ids = {10};

  blink_t.server_id = 200; blink_t.client_id = 200; blink_t.frames = 2;
  blink_t.sprite_ids = {20, 0};

  stack_t.server_id = 201; stack_t.client_id = 201;
  stack_t.flags = Domain::ItemFlag::Stackable;
  stack_t.pattern_x = 4; stack_t.pattern_y = 2; stack_t.frames = 2;
  stack_t.sprite_ids.assign(16, 0);
  stack_t.sprite_ids[4] = 30;
  stack_t.sprite_ids[8 + 4] = 31;

  table_t.server_id = 202; table_t.client_id = 202;
  table_t.flags = Domain::ItemFlag::HasElevation;
  table_t.elevation = 10; table_t.sprite_ids = {40};

  cup_t.server_id = 203; cup_t.client_id = 203; cup_t.sprite_ids = {41};

  Domain::ChunkedMap map;
  auto *t_blink = map.getOrCreateTile(2, 2, 7);
  t_blink->emplaceGround(100, &ground_t);
  auto blink_item = std::make_unique<Domain::Item>(200);
  blink_item->setType(&blink_t);
  t_blink->addItem(std::move(blink_item));

  auto *t_stack = map.getOrCreateTile(4, 2, 7);
  t_stack->emplaceGround(100, &ground_t);
  auto stack_item = std::make_unique<Domain::Item>(201, 5);
  stack_item->setType(&stack_t);
  t_stack->addItem(std::move(stack_item));

  auto *t_elev = map.getOrCreateTile(3, 5, 7);
  t_elev->emplaceGround(100, &ground_t);
  for (int i = 0; i < 4; ++i) {
    auto tbl = std::make_unique<Domain::Item>(202);
    tbl->setType(&table_t);
    t_elev->addItem(std::move(tbl));
  }
  auto cup = std::make_unique<Domain::Item>(203);
  cup->setType(&cup_t);
  t_elev->addItem(std::move(cup));

  Services::ViewSettings settings;
  settings.animate_items = true;
  settings.animate_creatures = true;
  const uint64_t vk_on =
      Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  settings.animate_creatures = false;
  const uint64_t vk_c_off =
      Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  require(vk_on != vk_c_off, "computeViewKey must include animate_creatures");
  settings.animate_items = false;
  const uint64_t vk_both_off =
      Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  require(vk_c_off != vk_both_off, "computeViewKey must include animate_items");
  settings.animate_items = true;
  settings.animate_creatures = true;

  Rendering::TileRenderer tile_renderer(batch, sprite_mgr, nullptr, &settings);
  Rendering::ChunkRenderingStrategy strategy(tile_renderer, batch, sprite_mgr);
  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  require(chunk != nullptr, "Missing chunk");

  std::vector<uint32_t> missing;
  int rendered = 0;
  auto renderAt = [&](int64_t ms) {
    Rendering::AnimationTicks ticks =
        Rendering::AnimationTicks::calculate(ms, ms);
    return renderCachedAndCheckDynamic(
        ctx, pipelines, staging, strategy, batch, sprite_mgr, state, *chunk,
        vk_on, ticks, true, true, rt_cached, rt_dynamic, mvp, missing, rendered,
        "Cached vs Dynamic mismatch at t=" + std::to_string(ms) + "ms");
  };

  const auto f0 = renderAt(0);
  const auto f1 = renderAt(500);
  const auto f2 = renderAt(1000);

  const auto b0 = pixelAt(f0, kFboW, kFboH, 80, 80);
  const auto b1 = pixelAt(f1, kFboW, kFboH, 80, 80);
  const auto b2 = pixelAt(f2, kFboW, kFboH, 80, 80);
  require(b0[0] == 220 && b0[1] == 40, "Blink frame 0 should be red");
  require(b1[0] == 40 && b1[1] == 80 && b1[2] == 40,
          "Blink frame 1 (sprite_id=0) must clear to ground, not freeze or turn magenta");
  require(b2[0] == 220 && b2[1] == 40, "Blink frame 2 should restore red");

  const auto s0 = pixelAt(f0, kFboW, kFboH, 144, 80);
  const auto s1 = pixelAt(f1, kFboW, kFboH, 144, 80);
  require(s0[1] == 200 && s0[2] == 220, "Stackable frame 0 should be cyan");
  require(s1[0] == 240 && s1[1] == 200 && s1[2] == 30,
          "Stackable frame 1 should be yellow");

  const auto cup_clamped = pixelAt(f0, kFboW, kFboH, 74, 138);
  const auto cup_unclamped = pixelAt(f0, kFboW, kFboH, 58, 122);
  require(cup_clamped[0] == 30 && cup_clamped[1] == 220 && cup_clamped[2] == 60,
          "Elevated cup must render at 24px clamped offset");
  require(cup_unclamped[0] == 0 && cup_unclamped[1] == 0 &&
              cup_unclamped[2] == 0,
          "Elevated cup must NOT bleed to unclamped 40px offset");
}

void testCreaturePatchBlankFrame(Services::SpriteManager &sprite_mgr,
                                 Rendering::RenderState &state) {
  IO::DatItemFragment outfit;
  outfit.id = 777;
  outfit.has_frame_groups = true;
  outfit.idle_frames = 1;
  outfit.walk_width = 1;
  outfit.walk_height = 1;
  outfit.walk_layers = 1;
  outfit.walk_pattern_x = 1;
  outfit.walk_pattern_y = 1;
  outfit.walk_frames = 4;
  outfit.walk_sprite_ids = {50, 51, 0, 50};
  outfit.sprite_ids = {50};

  auto *cached = state.chunk_cache.getOrCreate(0, 0, 7);
  require(cached != nullptr, "CachedChunk missing");
  Rendering::CreatureAnimatedPatch cp;
  cp.local_instance_index = 0;
  cp.outfit_data = &outfit;
  cp.sprites = &outfit.walk_sprite_ids;
  cp.frame_count = 4;
  cp.use_walking_group = true;
  cp.current_lut_id = 50;
  cached->creature_animated_patches = {cp};

  std::vector<uint32_t> cmis;
  require(Rendering::updateChunkAnimatedPatches(
              state.chunk_cache, cached, sprite_mgr,
              Rendering::AnimationTicks::calculate(0, 80), false, true, cmis),
          "Creature patch t=80ms should succeed in-place");
  const uint32_t lut_f1 = cached->creature_animated_patches[0].current_lut_id;
  require(lut_f1 != 50 &&
              lut_f1 != Rendering::SpriteAtlasLUT::TRANSPARENT_LUT_ID,
          "Creature patch t=80ms should advance to frame 1");

  require(Rendering::updateChunkAnimatedPatches(
              state.chunk_cache, cached, sprite_mgr,
              Rendering::AnimationTicks::calculate(0, 160), false, true, cmis),
          "Creature patch t=160ms (blank frame) should succeed in-place");
  require(cached->creature_animated_patches[0].current_lut_id ==
              Rendering::SpriteAtlasLUT::TRANSPARENT_LUT_ID,
          "Creature blank frame must patch TRANSPARENT_LUT_ID");

  require(Rendering::updateChunkAnimatedPatches(
              state.chunk_cache, cached, sprite_mgr,
              Rendering::AnimationTicks::calculate(0, 240), false, true, cmis),
          "Creature patch t=240ms restore should succeed in-place");
  require(cached->creature_animated_patches[0].current_lut_id !=
              Rendering::SpriteAtlasLUT::TRANSPARENT_LUT_ID,
          "Creature frame 3 must restore non-transparent LUT ID");
}

void testMountedOutfitOffsetAndWalkParity(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging, SyntheticSpriteSource &source,
    Services::SpriteManager &sprite_mgr, Rendering::SpriteBatch &batch,
    Rendering::GpuRenderTarget &rt_cached,
    Rendering::GpuRenderTarget &rt_dynamic, const glm::mat4 &mvp) {
  source.add(60, 32, 32, 20, 220, 20, 255);  // mount idle green
  source.add(61, 32, 32, 220, 20, 20, 255);  // mount walk red
  source.add(62, 32, 32, 255, 0, 255, 255);  // rider magenta
  require(sprite_mgr.preloadSprite(60) && sprite_mgr.preloadSprite(61) &&
              sprite_mgr.preloadSprite(62),
          "Mount sprite preload failed");
  sprite_mgr.syncLUTWithAtlas();

  IO::ClientItem m_data;
  m_data.id = 370; m_data.has_offset = true; m_data.offset_x = 8; m_data.offset_y = 8;
  m_data.has_frame_groups = true; m_data.idle_frames = 1; m_data.idle_sprite_ids = {60};
  m_data.sprite_ids = {60}; m_data.walk_frames = 3; m_data.walk_sprite_ids = {61, 61, 61};
  IO::ClientItem r_data;
  r_data.id = 128; r_data.pattern_z = 2; r_data.has_offset = true; r_data.offset_x = 8; r_data.offset_y = 8;
  r_data.sprite_ids = {0, 62};
  Services::ClientDataService m_cd;
  m_cd.registerOutfitData(m_data);
  m_cd.registerOutfitData(r_data);

  Rendering::SpriteEmitter m_emitter(batch);
  Rendering::CreatureRenderer m_renderer(m_emitter, sprite_mgr, &m_cd, nullptr);
  Domain::Outfit m_outfit{.lookType = 128, .lookMount = 370};
  std::vector<uint32_t> missing;
  auto drawMountTest = [&](bool walking, int64_t step_ms, int64_t walk_ms,
                           int64_t g_ms) {
    staging.reset();
    require(staging.mapBatch(true), "drawMountTest: mapBatch failed");
    batch.begin(mvp);
    m_renderer.queueOutfit(m_outfit, 2, {false, 0, 1}, 64.0f, 64.0f, 32.0f,
                           Rendering::TileColor(1.0f, 1.0f, 1.0f), 1.0f, 0.0f,
                           Rendering::AnimationTicks::calculate(0, g_ms),
                           walking, 1098, step_ms, walk_ms, missing, false);
    staging.unmapAll();

    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    batch.prepare(cp);
    SDL_EndGPUCopyPass(cp);
    const SDL_GPUColorTargetInfo ct =
        rt_dynamic.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    batch.record(cmd, rp, sprite_mgr.getAtlasManager(), rt_dynamic.format());
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);
    return readTarget(ctx, rt_dynamic);
  };

  const auto px_idle = drawMountTest(false, 0, 0, 500);
  const auto m_idle_px = pixelAt(px_idle, kFboW, kFboH, 50, 50);
  const auto r_idle_px = pixelAt(px_idle, kFboW, kFboH, 70, 70);
  require(m_idle_px[0] == 20 && m_idle_px[1] == 220 && m_idle_px[2] == 20,
          "Standing mount must stay on idle frame at (50,50) with OTClient offset");
  require(r_idle_px[0] == 255 && r_idle_px[1] == 0 && r_idle_px[2] == 255,
          "Mounted rider must render shifted (+8,+8) at (70,70)");
  const auto px_walk = drawMountTest(true, 400, 250, 500);
  const auto m_walk_px = pixelAt(px_walk, kFboW, kFboH, 50, 50);
  require(m_walk_px[0] == 220 && m_walk_px[1] == 20 && m_walk_px[2] == 20,
          "Walking mount must switch to walking frame");

  Domain::ChunkedMap mount_map;
  auto *tile = mount_map.getOrCreateTile(2, 2, 7);
  auto rider = std::make_unique<Domain::Creature>("MountedHero", 60, 2, false);
  rider->outfit = m_outfit;
  tile->setCreature(std::move(rider));

  Services::ViewSettings vs;
  vs.show_creatures = true;
  vs.animate_creatures = false;
  const uint64_t vkey = Rendering::ChunkRenderingStrategy::computeViewKey(vs);
  Rendering::TileRenderer tr(batch, sprite_mgr, &m_cd, &vs);
  Rendering::ChunkRenderingStrategy strat(tr, batch, sprite_mgr);
  Rendering::RenderState rstate(&m_cd);
  require(rstate.ensureGpuInitialized(ctx.device(), pipelines),
          "rstate init failed");
  const Domain::Chunk *chunk = mount_map.getChunk(0, 0, 7);
  require(chunk != nullptr, "Mounted creature chunk missing");
  int rendered = 0;
  const auto ticks = Rendering::AnimationTicks::calculate(0, 0);

  const auto tile_cached = renderCachedAndCheckDynamic(
      ctx, pipelines, staging, strat, batch, sprite_mgr, rstate, *chunk, vkey,
      ticks, false, false, rt_cached, rt_dynamic, mvp, missing, rendered,
      "Mounted creature cached vs dynamic mismatch");
  const auto tile_m_px = pixelAt(tile_cached, kFboW, kFboH, 50, 50);
  const auto tile_r_px = pixelAt(tile_cached, kFboW, kFboH, 70, 70);
  require(tile_m_px[0] == 20 && tile_m_px[1] == 220 && tile_m_px[2] == 20 &&
              tile_r_px[0] == 255 && tile_r_px[1] == 0 && tile_r_px[2] == 255,
          "Mounted creature tile must keep (+8,+8) rider shift in cached and dynamic paths");

  // Also verify MapRenderer::render on the mounted creature map
  Rendering::MapRenderer mr(&m_cd, &sprite_mgr);
  require(mr.initialize(ctx.device(), pipelines, staging),
          "MapRenderer::initialize failed");
  vs.show_all_floors = false;
  vs.current_floor = 7;
  vs.zoom = 1.0f;
  mr.setViewSettings(&vs);
  mr.setCameraPosition(2.0f, 2.0f);
  mr.setZoom(1.0f);
  mr.setFloor(7);
  Rendering::RenderState mr_state(&m_cd);
  staging.reset();
  require(staging.mapBatch(true), "MapRenderer mapBatch failed");
  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  Rendering::GpuFrameContext frame;
  frame.beginFrame(ctx.device().handle(), cmd, &staging);
  mr.render(frame, mount_map, mr_state, kFboW, kFboH, ticks);
  frame.endFrame();
  staging.unmapAll();
  ctx.submitAndWait(cmd);
  const auto mr_px = readTarget(ctx, mr.getRenderTarget());
  require(!mr_px.empty(), "MapRenderer mounted readback failed");

  mr_state.releaseGpuResources();
  mr.releaseGpuResources();
  rstate.releaseGpuResources();
}

void testCreatureKindStrictLookupParity(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging, SyntheticSpriteSource &source,
    Services::SpriteManager &sprite_mgr, Rendering::SpriteBatch &batch,
    Rendering::GpuRenderTarget &rt_cached,
    Rendering::GpuRenderTarget &rt_dynamic, const glm::mat4 &mvp) {
  source.add(70, 32, 32, 220, 40, 40, 255); // Monster lookType=151 (red)
  source.add(71, 32, 32, 40, 90, 230, 255); // NPC lookType=130 (blue)
  source.add(72, 32, 32, 40, 210, 80, 255); // Fallback citizen lookType=128 (green)
  require(sprite_mgr.preloadSprite(70) && sprite_mgr.preloadSprite(71) &&
              sprite_mgr.preloadSprite(72),
          "Kind-strict creature sprite preload failed");
  sprite_mgr.syncLUTWithAtlas();

  TestHarness::ScopedTempDir tmp("tme_anim_kind_strict");
  const auto creatures_xml = tmp.path / "creatures.xml";
  {
    std::ofstream out(creatures_xml, std::ios::binary | std::ios::trunc);
    require(out.is_open(), "Failed to create temporary creatures.xml");
    out << R"(<?xml version="1.0"?>
<creatures>
  <creature name="Armenius" type="monster" looktype="151"/>
  <creature name="Armenius" type="npc" looktype="130"/>
  <creature name="OnlyMonster" type="monster" looktype="151"/>
</creatures>)";
  }

  Services::ClientDataService cd;
  require(cd.loadCreatureData(creatures_xml),
          "Failed loading kind-strict creatures.xml");
  IO::ClientItem mon_outfit;
  mon_outfit.id = 151;
  mon_outfit.sprite_ids = {70};
  IO::ClientItem npc_outfit;
  npc_outfit.id = 130;
  npc_outfit.sprite_ids = {71};
  IO::ClientItem fallback_outfit;
  fallback_outfit.id = 128;
  fallback_outfit.sprite_ids = {72};
  cd.registerOutfitData(mon_outfit);
  cd.registerOutfitData(npc_outfit);
  cd.registerOutfitData(fallback_outfit);

  Domain::ItemType ground_t;
  ground_t.server_id = 100;
  ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground;
  ground_t.sprite_ids = {10};

  Domain::ChunkedMap map;
  auto *t_mon = map.getOrCreateTile(2, 2, 7);
  t_mon->emplaceGround(100, &ground_t);
  t_mon->setCreature(std::make_unique<Domain::Creature>("Armenius", 60, 2, false));

  auto *t_npc = map.getOrCreateTile(4, 2, 7);
  t_npc->emplaceGround(100, &ground_t);
  t_npc->setCreature(std::make_unique<Domain::Creature>("Armenius", 60, 2, true));

  auto *t_missing_npc = map.getOrCreateTile(6, 2, 7);
  t_missing_npc->emplaceGround(100, &ground_t);
  t_missing_npc->setCreature(
      std::make_unique<Domain::Creature>("OnlyMonster", 60, 2, true));

  Services::ViewSettings vs;
  vs.show_creatures = true;
  vs.animate_creatures = false;
  const uint64_t vkey = Rendering::ChunkRenderingStrategy::computeViewKey(vs);
  Rendering::TileRenderer tr(batch, sprite_mgr, &cd, &vs);
  Rendering::ChunkRenderingStrategy strat(tr, batch, sprite_mgr);
  Rendering::RenderState rstate(&cd);
  require(rstate.ensureGpuInitialized(ctx.device(), pipelines),
          "rstate init failed");
  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  require(chunk != nullptr, "Kind-strict creature chunk missing");

  std::vector<uint32_t> missing;
  int rendered = 0;
  const auto ticks = Rendering::AnimationTicks::calculate(0, 0);

  const auto px_c = renderCachedAndCheckDynamic(
      ctx, pipelines, staging, strat, batch, sprite_mgr, rstate, *chunk, vkey,
      ticks, false, false, rt_cached, rt_dynamic, mvp, missing, rendered,
      "Kind-strict creature cached vs dynamic mismatch");

  const auto mon_px = pixelAt(px_c, kFboW, kFboH, 80, 80);
  require(mon_px[0] == 220 && mon_px[1] == 40 && mon_px[2] == 40,
          "Monster 'Armenius' (is_npc=false) must resolve Monster outfit (red)");

  const auto npc_px = pixelAt(px_c, kFboW, kFboH, 144, 80);
  require(npc_px[0] == 40 && npc_px[1] == 90 && npc_px[2] == 230,
          "NPC 'Armenius' (is_npc=true) must resolve NPC outfit (blue), not Monster outfit");

  const auto miss_px = pixelAt(px_c, kFboW, kFboH, 208, 80);
  require(miss_px[0] == 40 && miss_px[1] == 210 && miss_px[2] == 80,
          "NPC lookup for Monster-only creature must render fallback citizen outfit 128 (green), not Monster outfit");

  rstate.releaseGpuResources();
}

void testWaterChunkDedupAndAsyncTorchParity(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging, SyntheticSpriteSource &source,
    Services::SpriteManager &sprite_mgr, Rendering::SpriteBatch &batch,
    Rendering::GpuRenderTarget &rt_cached,
    Rendering::GpuRenderTarget &rt_dynamic, const glm::mat4 &mvp) {
  constexpr uint32_t kWaterBase = 1000u;
  constexpr uint32_t kTorchBase = 1100u;

  Domain::ItemType water_t;
  water_t.server_id = 300;
  water_t.client_id = 300;
  water_t.group = Domain::ItemGroup::Ground;
  water_t.pattern_x = 4;
  water_t.pattern_y = 4;
  water_t.frames = 3;
  water_t.has_animation_data = true;
  water_t.animation_mode = 1;
  water_t.frame_durations = {{200, 200}, {300, 300}, {500, 500}};
  water_t.total_duration = 1000;
  water_t.sprite_ids.resize(48u, 0u);
  for (uint32_t f = 0; f < 3; ++f) {
    for (uint32_t p = 0; p < 16; ++p) {
      const uint32_t sid = kWaterBase + f * 16u + p;
      const uint8_t r = static_cast<uint8_t>(20u + f * 70u);
      const uint8_t g = static_cast<uint8_t>(80u + p * 8u);
      const uint8_t b = static_cast<uint8_t>(200u - f * 40u);
      source.add(sid, 32, 32, r, g, b, 255);
      water_t.sprite_ids[f * 16u + p] = sid;
      require(sprite_mgr.preloadSprite(sid) != nullptr,
              "Failed to preload water sprite");
    }
  }

  Domain::ItemType torch_t;
  torch_t.server_id = 301;
  torch_t.client_id = 301;
  torch_t.frames = 3;
  torch_t.has_animation_data = true;
  torch_t.animation_mode = 0;
  torch_t.start_frame = 255;
  torch_t.frame_durations = {{150, 150}, {250, 250}, {400, 400}};
  torch_t.total_duration = 800;
  torch_t.sprite_ids = {kTorchBase, kTorchBase + 1u, kTorchBase + 2u};
  source.add(kTorchBase + 0u, 32, 32, 255, 80, 10, 255);
  source.add(kTorchBase + 1u, 32, 32, 255, 220, 40, 255);
  source.add(kTorchBase + 2u, 32, 32, 240, 255, 180, 255);
  for (uint32_t i = 0; i < 3; ++i) {
    require(sprite_mgr.preloadSprite(kTorchBase + i) != nullptr,
            "Failed to preload torch sprite");
  }
  sprite_mgr.syncLUTWithAtlas();

  Domain::ChunkedMap map;
  for (int ty = 0; ty < 32; ++ty) {
    for (int tx = 0; tx < 32; ++tx) {
      map.getOrCreateTile(tx, ty, 7)->emplaceGround(300, &water_t);
    }
  }
  const std::array<std::pair<int, int>, 4> torch_coords = {
      {{1, 1}, {2, 3}, {5, 4}, {7, 6}}};
  for (const auto &[tx, ty] : torch_coords) {
    auto torch = std::make_unique<Domain::Item>(301);
    torch->setType(&torch_t);
    map.getTile(tx, ty, 7)->addItem(std::move(torch));
  }

  Services::ViewSettings vs;
  vs.animate_items = true;
  vs.animate_creatures = false;
  const uint64_t vkey = Rendering::ChunkRenderingStrategy::computeViewKey(vs);
  Rendering::TileRenderer tr(batch, sprite_mgr, nullptr, &vs);
  Rendering::ChunkRenderingStrategy strat(tr, batch, sprite_mgr);
  Rendering::RenderState state(nullptr);
  require(state.ensureGpuInitialized(ctx.device(), pipelines),
          "Water test RenderState init failed");
  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  require(chunk != nullptr, "Water chunk missing");

  std::vector<uint32_t> missing;
  int rendered = 0;
  uint32_t init_slab = Rendering::ChunkSpriteCache::INVALID_SLOT;
  uint32_t init_base = 0;
  uint64_t init_gen = 0;
  std::vector<std::vector<uint8_t>> frames;

  for (const int64_t ms : {int64_t{0}, int64_t{200}, int64_t{500}, int64_t{1000}}) {
    const auto ticks = Rendering::AnimationTicks::calculate(ms, ms);
    auto px = renderCachedAndCheckDynamic(
        ctx, pipelines, staging, strat, batch, sprite_mgr, state, *chunk, vkey,
        ticks, true, false, rt_cached, rt_dynamic, mvp, missing, rendered,
        "Water+torch cached vs dynamic mismatch at t=" + std::to_string(ms));
    const auto *cached = state.chunk_cache.get(0, 0, 7);
    require(cached != nullptr, "Water cached chunk missing");
    require(cached->compiled_item_patches.sync_groups.size() == 1u &&
                cached->compiled_item_patches.sync_slots.size() == 16u &&
                cached->compiled_item_patches.sync_instances.size() == 1024u &&
                cached->compiled_item_patches.async_patches.size() == 4u,
            "Water+torch compiled_item_patches dedup mismatch");
    if (ms == 0) {
      init_slab = cached->slab_index;
      init_base = cached->base_instance;
      init_gen = cached->generation;
    } else {
      require(cached->slab_index == init_slab &&
                  cached->base_instance == init_base &&
                  cached->generation == init_gen,
              "Water+torch chunk unexpectedly rebaked at t=" +
                  std::to_string(ms));
    }
    frames.push_back(std::move(px));
  }
  require(diffCount(frames[0], frames[1]) > 0 &&
              diffCount(frames[1], frames[2]) > 0 &&
              diffCount(frames[2], frames[3]) > 0,
          "Water+torch animation must advance pixels across ticks");

  state.releaseGpuResources();
}

void testVariableDimension1x1InPlacePatchParity(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging, SyntheticSpriteSource &source,
    Services::SpriteManager &sprite_mgr, Rendering::SpriteBatch &batch,
    Rendering::GpuRenderTarget &rt_cached,
    Rendering::GpuRenderTarget &rt_dynamic, const glm::mat4 &mvp) {
  constexpr uint32_t kItem32 = 1200u;
  constexpr uint32_t kItem64 = 1201u;
  constexpr uint32_t kCreat32 = 1210u;
  constexpr uint32_t kCreat64 = 1211u;

  source.add(kItem32, 32, 32, 230, 50, 50, 255);
  source.add(kItem64, 64, 64, 50, 230, 230, 255);
  source.add(kCreat32, 32, 32, 240, 140, 30, 255);
  source.add(kCreat64, 64, 64, 180, 60, 240, 255);
  for (uint32_t sid : {kItem32, kItem64, kCreat32, kCreat64}) {
    require(sprite_mgr.preloadSprite(sid) != nullptr,
            "Failed to preload variable-dim sprite");
  }
  sprite_mgr.syncLUTWithAtlas();

  Domain::ItemType ground_t;
  ground_t.server_id = 100;
  ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground;
  ground_t.sprite_ids = {10};

  Domain::ItemType var_item_t;
  var_item_t.server_id = 400;
  var_item_t.client_id = 400;
  var_item_t.frames = 3;
  var_item_t.has_animation_data = true;
  var_item_t.animation_mode = 1;
  var_item_t.frame_durations = {{500, 500}, {500, 500}, {500, 500}};
  var_item_t.total_duration = 1500;
  var_item_t.sprite_ids = {kItem32, kItem64, 0};

  Domain::ItemType var_item_blank_start = var_item_t;
  var_item_blank_start.server_id = 401;
  var_item_blank_start.client_id = 401;
  var_item_blank_start.start_frame = 2;

  IO::ClientItem var_outfit;
  var_outfit.id = 888;
  var_outfit.has_frame_groups = true;
  var_outfit.idle_frames = 3;
  var_outfit.has_animation_data = true;
  var_outfit.animation_mode = 1;
  var_outfit.frame_durations = {{500, 500}, {500, 500}, {500, 500}};
  var_outfit.total_duration = 1500;
  var_outfit.idle_sprite_ids = {kCreat32, kCreat64, 0};
  var_outfit.sprite_ids = var_outfit.idle_sprite_ids;

  Services::ClientDataService cd;
  cd.registerOutfitData(var_outfit);

  Domain::ChunkedMap map;
  for (int ty = 0; ty < 8; ++ty) {
    for (int tx = 0; tx < 8; ++tx) {
      map.getOrCreateTile(tx, ty, 7)->emplaceGround(100, &ground_t);
    }
  }
  {
    auto it = std::make_unique<Domain::Item>(400);
    it->setType(&var_item_t);
    map.getTile(3, 3, 7)->addItem(std::move(it));
  }
  {
    auto it_blank = std::make_unique<Domain::Item>(401);
    it_blank->setType(&var_item_blank_start);
    map.getTile(6, 3, 7)->addItem(std::move(it_blank));
  }
  {
    auto cr = std::make_unique<Domain::Creature>("VarCreat", 60, 2, false);
    cr->outfit.lookType = 888;
    map.getTile(3, 6, 7)->setCreature(std::move(cr));
  }

  Services::ViewSettings vs;
  vs.show_creatures = true;
  vs.animate_items = true;
  vs.animate_creatures = true;
  const uint64_t vkey = Rendering::ChunkRenderingStrategy::computeViewKey(vs);
  Rendering::TileRenderer tr(batch, sprite_mgr, &cd, &vs);
  Rendering::ChunkRenderingStrategy strat(tr, batch, sprite_mgr);
  Rendering::RenderState state(&cd);
  require(state.ensureGpuInitialized(ctx.device(), pipelines),
          "Var-dim RenderState init failed");
  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  require(chunk != nullptr, "Var-dim chunk missing");

  std::vector<uint32_t> missing;
  int rendered = 0;
  uint32_t init_slab = Rendering::ChunkSpriteCache::INVALID_SLOT;
  uint32_t init_base = 0;

  auto runWithScopedCopyPass = [&](int64_t ms) {
    const auto ticks = Rendering::AnimationTicks::calculate(ms, ms);
    Rendering::MultiDrawIndirectRenderer mdi;
    staging.reset();
    require(staging.mapBatch(true), "var-dim mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "var-dim copy pass failed");
    Rendering::ChunkSpriteCache::CachedChunk *cached = nullptr;
    {
      Services::SpriteManager::ScopedCopyPass guard(sprite_mgr, cp, &staging);
      Rendering::ChunkRenderingStrategy::Context ctx_c(
          state, ticks, missing, rendered, 7, 0.0f, *chunk, vkey, true, true);
      cached = strat.renderCached(*chunk, ctx_c, cp, &staging);
    }
    require(state.chunk_cache.prepareSpriteIdPatches(cp, staging),
            "var-dim prepareSpriteIdPatches failed");
    require(cached && cached->instance_count > 0u, "var-dim cached empty");
    require(mdi.initialize(ctx.device()), "var-dim mdi init failed");
    mdi.addDrawRange(cached->base_instance, cached->instance_count);
    require(mdi.prepareIndirectDraws(cp, &staging),
            "var-dim prepareIndirectDraws failed");
    SDL_EndGPUCopyPass(cp);
    staging.unmapAll();
    state.chunk_cache.dispatchSpriteIdPatches(cmd, pipelines);

    const SDL_GPUColorTargetInfo ct =
        rt_cached.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    batch.beginTiles(mvp);
    batch.recordTileSetup(cmd, rp, sprite_mgr.getAtlasManager(),
                          sprite_mgr.getSpriteLUT(), rt_cached.format());
    mdi.drawIndirect(rp, state.chunk_cache.getSlabBuffer(cached->slab_index),
                     0u, static_cast<uint32_t>(mdi.getCommandCount()));
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);

    // Dynamic comparison
    staging.reset();
    require(staging.mapBatch(true), "var-dim dyn mapBatch failed");
    batch.begin(mvp);
    Rendering::ChunkRenderingStrategy::Context ctx_d(
        state, ticks, missing, rendered, 7, 0.0f, *chunk, vkey, true, true);
    strat.renderDynamic(*chunk, ctx_d);
    staging.unmapAll();
    cmd = ctx.acquireCommandBuffer();
    cp = SDL_BeginGPUCopyPass(cmd);
    batch.prepare(cp);
    SDL_EndGPUCopyPass(cp);
    const SDL_GPUColorTargetInfo ct_d =
        rt_dynamic.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    rp = SDL_BeginGPURenderPass(cmd, &ct_d, 1u, nullptr);
    batch.record(cmd, rp, sprite_mgr.getAtlasManager(), rt_dynamic.format());
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);

    auto px_c = readTarget(ctx, rt_cached);
    auto px_d = readTarget(ctx, rt_dynamic);
    require(diffCount(px_c, px_d) == 0,
            "Variable-dimension 1x1 cached vs dynamic mismatch at t=" +
                std::to_string(ms));
    return std::pair{cached, px_c};
  };

  for (const int64_t ms : {int64_t{0}, int64_t{500}, int64_t{1000},
                           int64_t{1500}, int64_t{2000}, int64_t{2500}}) {
    auto [cached, px] = runWithScopedCopyPass(ms);
    if (ms == 0) {
      init_slab = cached->slab_index;
      init_base = cached->base_instance;
    } else {
      require(cached->slab_index == init_slab &&
                  cached->base_instance == init_base,
              "Variable-dim 1x1 item/creature triggered chunk VBO rebake at t=" +
                  std::to_string(ms));
    }

    const int phase = static_cast<int>((ms / 500) % 3);
    const auto item_ext = pixelAt(px, kFboW, kFboH, 70, 70);
    const auto item_base = pixelAt(px, kFboW, kFboH, 110, 110);
    const auto creat_ext = pixelAt(px, kFboW, kFboH, 70, 166);
    const auto creat_base = pixelAt(px, kFboW, kFboH, 110, 206);
    const auto blank_ext = pixelAt(px, kFboW, kFboH, 166, 70);

    if (phase == 0) {
      require(item_ext[0] == 40 && item_base[0] == 230,
              "Var item phase 0 (32x32) pixel mismatch");
      require(creat_ext[0] == 40 && creat_base[0] == 240,
              "Var creature phase 0 (32x32) pixel mismatch");
      require(blank_ext[0] == 40 && blank_ext[1] == 80,
              "Blank-start item phase 0 (frame 2) should be transparent");
    } else if (phase == 1) {
      require(item_ext[1] == 230 && item_base[1] == 230,
              "Var item phase 1 (64x64) pixel mismatch");
      require(creat_ext[0] == 180 && creat_base[0] == 180,
              "Var creature phase 1 (64x64) pixel mismatch");
      require(blank_ext[0] == 40 && blank_ext[1] == 80,
              "Blank-start item phase 1 (frame 0 = 32x32) must not bleed to 64x64 quadrant");
    } else {
      require(item_ext[0] == 40 && item_base[0] == 40,
              "Var item phase 2 (blank) pixel mismatch");
      require(creat_ext[0] == 40 && creat_base[0] == 40,
              "Var creature phase 2 (blank) pixel mismatch");
      require(blank_ext[1] == 230 && blank_ext[2] == 230,
              "Blank-start item phase 2 (frame 1 = 64x64) must expand into 64x64 quadrant");
    }
  }

  // Direct updateChunkAnimatedPatches verification returning true (no rebake)
  auto *cached = state.chunk_cache.getOrCreate(0, 0, 7);
  require(Rendering::updateChunkAnimatedPatches(
              state.chunk_cache, cached, sprite_mgr,
              Rendering::AnimationTicks::calculate(500, 500), true, true,
              missing),
          "updateChunkAnimatedPatches must return true for 1x1 size transitions");
  require(state.chunk_cache.getPendingPatchCount() > 0u,
          "Expected rect+sprite_id patches queued for 1x1 size transition");

  state.releaseGpuResources();
}

void runParityTests() {
  TestSupport::GpuTestContext ctx(true);
  Rendering::GpuPipelineCache pipelines;
  const auto shader_dir = Services::StoragePaths{}.findBundledShadersDir();
  require(pipelines.initialize(ctx.device().handle(), shader_dir),
          "GpuPipelineCache::initialize failed");
  Rendering::GpuStagingRing staging;
  require(staging.initialize(ctx.device().handle()),
          "GpuStagingRing::initialize failed");

  auto source = std::make_shared<SyntheticSpriteSource>();
  source->add(10, 32, 32, 40, 80, 40);    // ground
  source->add(20, 32, 32, 220, 40, 40);   // blink item frame 0 (red)
  source->add(30, 32, 32, 30, 200, 220);  // stackable frame 0 (cyan)
  source->add(31, 32, 32, 240, 200, 30);  // stackable frame 1 (yellow)
  source->add(40, 32, 32, 120, 70, 30);   // elevated table
  source->add(41, 32, 32, 30, 220, 60);   // elevated cup (bright green)
  source->add(50, 32, 32, 180, 120, 220); // creature walk frame 0
  source->add(51, 32, 32, 80, 160, 250);  // creature walk frame 1

  Services::SpriteManager sprite_mgr(source, true);
  sprite_mgr.setGpuDevice(&ctx.device());
  require(sprite_mgr.initializeAsync(2), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 20u, 30u, 31u, 40u, 41u, 50u, 51u}) {
    require(sprite_mgr.preloadSprite(id) != nullptr,
            "Failed to preload sprite " + std::to_string(id));
  }
  sprite_mgr.syncLUTWithAtlas();

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");

  Rendering::GpuRenderTarget rt_cached(ctx.device().handle());
  Rendering::GpuRenderTarget rt_dynamic(ctx.device().handle());
  require(rt_cached.resize(kFboW, kFboH) && rt_dynamic.resize(kFboW, kFboH),
          "GpuRenderTarget::resize failed");
  const glm::mat4 mvp = glm::ortho(0.0f, static_cast<float>(kFboW),
                                   static_cast<float>(kFboH), 0.0f, -1.0f, 1.0f);
  Rendering::RenderState state(nullptr);
  require(state.ensureGpuInitialized(ctx.device(), pipelines),
          "RenderState::ensureGpuInitialized failed");

  testAnimatedItemsAndElevationParity(ctx, pipelines, staging, sprite_mgr, batch,
                                      rt_cached, rt_dynamic, mvp, state);
  testCreaturePatchBlankFrame(sprite_mgr, state);
  testMountedOutfitOffsetAndWalkParity(ctx, pipelines, staging, *source,
                                       sprite_mgr, batch, rt_cached, rt_dynamic,
                                       mvp);
  testCreatureKindStrictLookupParity(ctx, pipelines, staging, *source,
                                     sprite_mgr, batch, rt_cached, rt_dynamic,
                                     mvp);
  testWaterChunkDedupAndAsyncTorchParity(ctx, pipelines, staging, *source,
                                         sprite_mgr, batch, rt_cached,
                                         rt_dynamic, mvp);
  testVariableDimension1x1InPlacePatchParity(ctx, pipelines, staging, *source,
                                             sprite_mgr, batch, rt_cached,
                                             rt_dynamic, mvp);

  state.releaseGpuResources();
  batch.shutdown();
  sprite_mgr.shutdownGpu();
  staging.shutdown();
  pipelines.shutdown();
  ctx.assertZeroValidationErrors();
  std::cout << "[PASS] AnimationRenderParityTests\n";
}

} // namespace

TME_TEST_MAIN(AnimationRenderParityTests) {
  try {
    runParityTests();
    std::cout << "ALL AnimationRenderParityTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
