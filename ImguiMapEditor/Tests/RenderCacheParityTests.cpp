#include "Core/Config.h"
#include "Core/FlatHashMap.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/ItemDefinitionStore.h"
#include "IO/ISpriteSource.h"
#include "IO/Readers/DatReaderBase.h"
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
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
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
    bool gradient = false;
  };

  void add(uint32_t id, uint16_t w, uint16_t h, uint8_t r, uint8_t g, uint8_t b,
           uint8_t a = 255, bool gradient = true) {
    entries_[id] = Entry{w, h, r, g, b, a, gradient};
    max_id_ = std::max(max_id_, id);
  }

  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0x1525BEEFu; }
  bool isTransparent() const override { return true; }

  std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t sprite_id) const override {
    auto it = entries_.find(sprite_id);
    if (it == entries_.end()) {
      return {32, 32};
    }
    return {it->second.w, it->second.h};
  }

  std::optional<IO::DecodedSprite>
  loadDecodedSprite(uint32_t sprite_id) override {
    auto it = entries_.find(sprite_id);
    if (it == entries_.end()) {
      return std::nullopt;
    }
    const Entry &e = it->second;
    IO::DecodedSprite s;
    s.width = e.w;
    s.height = e.h;
    s.rgba_data.resize(static_cast<size_t>(e.w) * e.h * 4u);
    for (uint16_t y = 0; y < e.h; ++y) {
      for (uint16_t x = 0; x < e.w; ++x) {
        const size_t idx = (static_cast<size_t>(y) * e.w + x) * 4u;
        const uint8_t d =
            e.gradient ? static_cast<uint8_t>((x * 3 + y * 5) & 63) : 0;
        s.rgba_data[idx + 0] =
            static_cast<uint8_t>(std::min<int>(255, e.r + d));
        s.rgba_data[idx + 1] =
            static_cast<uint8_t>(std::min<int>(255, e.g + (d >> 1)));
        s.rgba_data[idx + 2] = e.b;
        s.rgba_data[idx + 3] = e.a;
      }
    }
    return s;
  }

private:
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

std::vector<uint8_t> readTarget(TestSupport::GpuTestContext &ctx,
                                const Rendering::GpuRenderTarget &target) {
  std::vector<uint8_t> out;
  require(target.isValid(), "Cannot read invalid GpuRenderTarget");
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), target.texture(),
              static_cast<uint32_t>(target.getWidth()),
              static_cast<uint32_t>(target.getHeight()), out),
          "GpuReadback::downloadTextureRgba failed");
  return out;
}

struct ParityPixels {
  std::vector<uint8_t> cached;
  std::vector<uint8_t> dynamic;
};

std::vector<uint8_t> renderCachedOnly(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging,
    Rendering::ChunkRenderingStrategy &strategy, Rendering::SpriteBatch &batch,
    Services::SpriteManager &sprite_mgr, Rendering::RenderState &state,
    const Rendering::AnimationTicks &ticks, const Domain::Chunk &chunk,
    int floor_z, float floor_offset, uint64_t view_key,
    Rendering::GpuRenderTarget &rt_cached, const glm::mat4 &mvp,
    std::vector<uint32_t> &missing, int &rendered) {
  Rendering::MultiDrawIndirectRenderer mdi;
  staging.reset();
  require(staging.mapBatch(true), "renderCachedOnly: mapBatch failed");
  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
  require(cp != nullptr, "renderCachedOnly: SDL_BeginGPUCopyPass failed");
  Rendering::ChunkRenderingStrategy::Context ctx_c(
      state, ticks, missing, rendered, floor_z, floor_offset, chunk, view_key,
      false, false);
  auto *cached = strategy.renderCached(chunk, ctx_c, cp, &staging);
  require(state.chunk_cache.prepareSpriteIdPatches(cp, staging),
          "renderCachedOnly: prepareSpriteIdPatches failed");
  const bool has_draw =
      cached && cached->instance_count > 0u &&
      cached->slab_index != Rendering::ChunkSpriteCache::INVALID_SLOT;
  if (has_draw) {
    require(mdi.initialize(ctx.device()),
            "renderCachedOnly: MDI initialize failed");
    mdi.addDrawRange(cached->base_instance, cached->instance_count);
    require(mdi.prepareIndirectDraws(cp, &staging),
            "renderCachedOnly: prepareIndirectDraws failed");
  }
  SDL_EndGPUCopyPass(cp);
  staging.unmapAll();
  state.chunk_cache.dispatchSpriteIdPatches(cmd, pipelines);

  const SDL_GPUColorTargetInfo ct =
      rt_cached.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
  require(rp != nullptr, "renderCachedOnly: SDL_BeginGPURenderPass failed");
  if (has_draw) {
    batch.beginTiles(mvp, glm::vec2(floor_offset, floor_offset));
    batch.recordTileSetup(cmd, rp, sprite_mgr.getAtlasManager(),
                          sprite_mgr.getSpriteLUT(), rt_cached.format());
    mdi.drawIndirect(rp, state.chunk_cache.getSlabBuffer(cached->slab_index),
                     0u, static_cast<uint32_t>(mdi.getCommandCount()));
  }
  SDL_EndGPURenderPass(rp);
  ctx.submitAndWait(cmd);
  return readTarget(ctx, rt_cached);
}

ParityPixels renderCachedAndDynamic(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging,
    Rendering::ChunkRenderingStrategy &strategy, Rendering::SpriteBatch &batch,
    Services::SpriteManager &sprite_mgr, Rendering::RenderState &state,
    const Rendering::AnimationTicks &ticks, const Domain::Chunk &chunk,
    int floor_z, float floor_offset, uint64_t view_key,
    Rendering::GpuRenderTarget &rt_cached,
    Rendering::GpuRenderTarget &rt_dynamic, const glm::mat4 &mvp,
    std::vector<uint32_t> &missing, int &rendered) {
  auto px_c = renderCachedOnly(ctx, pipelines, staging, strategy, batch,
                               sprite_mgr, state, ticks, chunk, floor_z,
                               floor_offset, view_key, rt_cached, mvp, missing,
                               rendered);

  staging.reset();
  require(staging.mapBatch(true), "renderDynamic: mapBatch failed");
  batch.begin(mvp);
  Rendering::ChunkRenderingStrategy::Context ctx_d(
      state, ticks, missing, rendered, floor_z, floor_offset, chunk, view_key,
      false, false);
  strategy.renderDynamic(chunk, ctx_d);
  staging.unmapAll();

  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
  require(cp != nullptr, "renderDynamic: SDL_BeginGPUCopyPass failed");
  batch.prepare(cp);
  SDL_EndGPUCopyPass(cp);

  const SDL_GPUColorTargetInfo ct =
      rt_dynamic.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
  require(rp != nullptr, "renderDynamic: SDL_BeginGPURenderPass failed");
  batch.record(cmd, rp, sprite_mgr.getAtlasManager(), rt_dynamic.format());
  SDL_EndGPURenderPass(rp);
  ctx.submitAndWait(cmd);

  return {std::move(px_c), readTarget(ctx, rt_dynamic)};
}

void testFlatHashMapAndSet() {
  Core::FlatHashMap<uint64_t, std::unique_ptr<int>> map;
  for (uint64_t i = 1; i <= 20000; ++i) {
    auto [ptr, inserted] = map.tryEmplace(
        i * 37u, std::make_unique<int>(static_cast<int>(i)));
    require(inserted && ptr && *ptr && **ptr == static_cast<int>(i),
            "FlatHashMap tryEmplace failed");
  }
  require(map.size() == 20000, "FlatHashMap size mismatch");

  for (uint64_t i = 1; i <= 20000; i += 2) {
    require(map.erase(i * 37u), "FlatHashMap erase failed");
  }
  require(map.size() == 10000, "FlatHashMap post-erase size mismatch");

  for (uint64_t i = 1; i <= 20000; ++i) {
    auto *p = map.find(i * 37u);
    if (i % 2 == 1) {
      require(p == nullptr, "Erased key still found in FlatHashMap");
    } else {
      require(p != nullptr && *p && **p == static_cast<int>(i),
              "Surviving key corrupted after backward-shift erase");
    }
  }

  Core::FlatHashSet<uint32_t> set;
  for (uint32_t i = 100000; i < 110000; ++i) {
    require(set.insert(i), "FlatHashSet insert failed");
  }
  require(!set.insert(100042), "FlatHashSet duplicate insert succeeded");
  require(set.erase(100042), "FlatHashSet erase failed");
  require(!set.contains(100042) && set.contains(100043),
          "FlatHashSet lookup failed after erase");
  std::cout << "[PASS] FlatHashMap & FlatHashSet\n";
}

void testDomainStoreAndChunkedFloor() {
  Domain::ItemDefinitionStore store;
  Domain::ItemType low;
  low.server_id = 4526;
  low.client_id = 102;

  Domain::ItemType high;
  high.server_id = 300005; // > kFlatLookupLimit (262144) -> overflow path
  high.client_id = 290001;
  store.setItems({low, high});

  require(store.getItemTypeByServerId(4526) != nullptr &&
              store.getItemTypeByServerId(4526)->client_id == 102,
          "ItemDefinitionStore flat lookup failed");
  require(store.getItemTypeByServerId(300005) != nullptr &&
              store.getItemTypeByServerId(300005)->client_id == 290001,
          "ItemDefinitionStore overflow lookup failed");
  require(store.getItemTypeByClientId(290001) != nullptr,
          "ItemDefinitionStore client_id overflow lookup failed");

  Domain::ChunkedMap map;
  auto *t1 = map.getOrCreateTile(32000, 32000, 7);
  t1->emplaceGround(4526, store.getItemTypeByServerId(4526));
  auto *t2 = map.getOrCreateTile(-50, -50, 7); // overflow chunk
  t2->emplaceGround(4526, store.getItemTypeByServerId(4526));
  auto *t3 = map.getOrCreateTile(32033, 32001, 7);
  t3->emplaceGround(4526, store.getItemTypeByServerId(4526));

  require(map.getTile(32000, 32000, 7)->hasGround(), "Inline ground missing");
  auto cloned = map.getTile(32000, 32000, 7)->clone();
  require(cloned->hasSameState(map.getTile(32000, 32000, 7)),
          "Inline ground clone/hasSameState mismatch");

  auto removed_ground = map.getTile(32000, 32000, 7)->removeGround();
  require(removed_ground && removed_ground->getServerId() == 4526 &&
              !map.getTile(32000, 32000, 7)->hasGround(),
          "Inline removeGround failed");

  std::vector<Domain::Chunk *> vis;
  map.getVisibleChunks(-100, -100, 32100, 32100, 7, vis);
  require(vis.size() == 3,
          "Expected 3 visible chunks including negative overflow");
  for (size_t i = 1; i < vis.size(); ++i) {
    require(vis[i - 1]->world_y < vis[i]->world_y ||
                (vis[i - 1]->world_y == vis[i]->world_y &&
                 vis[i - 1]->world_x < vis[i]->world_x),
            "ChunkedFloor::getChunksInRegion violated NW->SE Painter's order");
  }

  auto extra_chunk = std::make_unique<Domain::Chunk>();
  extra_chunk->world_x = 32000;
  extra_chunk->world_y = 32000;
  for (int i = 0; i < 40; ++i) {
    auto *et = extra_chunk->emplaceTile(
        i & 31, (i >> 5) + 2,
        Domain::Position(32000 + (i & 31), 32000 + (i >> 5) + 2, 7));
    et->emplaceGround(4526, store.getItemTypeByServerId(4526));
  }
  map.insertOrMergeChunk(32000 >> 5, 32000 >> 5, 7, std::move(extra_chunk));
  require(map.getTile(32005, 32002, 7) != nullptr &&
              map.getTile(32005, 32002, 7)->hasGround(),
          "Chunk mergeFrom lost tile");
  std::cout << "[PASS] ItemDefinitionStore, ChunkedFloor & Dense TilePage\n";
}

void testCachedVsDynamicPaintersParityAndCacheLifecycle(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging) {
  auto source = std::make_shared<SyntheticSpriteSource>();
  source->add(150001, 32, 32, 40, 120, 40);          // ground
  source->add(150002, 32, 32, 30, 100, 60);          // patterned ground A
  source->add(150003, 32, 32, 50, 110, 70);          // patterned ground B
  source->add(150004, 32, 32, 60, 120, 80);          // patterned ground C
  source->add(150005, 32, 32, 70, 130, 90);          // patterned ground D
  source->add(150010, 64, 64, 180, 90, 30);          // large 64x64 overlapping wall/tree
  source->add(150020, 32, 32, 200, 190, 80);         // OnBottom order 1
  source->add(150021, 32, 32, 160, 150, 210);        // OnBottom order 2
  source->add(150030, 32, 32, 140, 80, 40);          // Elevated table
  source->add(150031, 32, 32, 220, 40, 40);          // Item on top of table
  source->add(150040, 32, 32, 30, 180, 200, 200);    // Semi-transparent OnTop
  source->add(600001, 32, 32, 200, 50, 200);         // >524,288 flat-table growth test

  Services::SpriteManager sprite_mgr(source, true);
  sprite_mgr.setGpuDevice(&ctx.device());
  require(sprite_mgr.initializeAsync(2), "SpriteManager::initializeAsync failed");

  for (uint32_t id : {150001u, 150002u, 150003u, 150004u, 150005u, 150010u,
                      150020u, 150021u, 150030u, 150031u, 150040u, 600001u}) {
    const auto *reg = sprite_mgr.preloadSprite(id);
    require(reg != nullptr, "Failed to preload sprite " + std::to_string(id));
  }
  require(sprite_mgr.getAtlasManager().getRegion(600001u) != nullptr,
          "AtlasManager dynamic direct_lookup_ growth failed for ID 600001");
  sprite_mgr.syncLUTWithAtlas();

  Domain::ItemType ground_t, ground_alt, big_t, border1_t, border2_t, table_t,
      cup_t, ontop_t;
  ground_t.server_id = 100; ground_t.client_id = 100; ground_t.group = Domain::ItemGroup::Ground;
  ground_t.pattern_x = 2; ground_t.pattern_y = 2; ground_t.sprite_ids = {150002, 150003, 150004, 150005};
  ground_alt.server_id = 101; ground_alt.client_id = 101; ground_alt.group = Domain::ItemGroup::Ground;
  ground_alt.sprite_ids = {600001};
  big_t.server_id = 200; big_t.client_id = 200; big_t.sprite_ids = {150010};
  border1_t.server_id = 201; border1_t.client_id = 201; border1_t.flags = Domain::ItemFlag::AlwaysOnBottom;
  border1_t.always_on_top_order = 1; border1_t.sprite_ids = {150020};
  border2_t.server_id = 202; border2_t.client_id = 202; border2_t.flags = Domain::ItemFlag::AlwaysOnBottom;
  border2_t.always_on_top_order = 2; border2_t.sprite_ids = {150021};
  table_t.server_id = 203; table_t.client_id = 203; table_t.flags = Domain::ItemFlag::HasElevation;
  table_t.elevation = 8; table_t.sprite_ids = {150030};
  cup_t.server_id = 204; cup_t.client_id = 204; cup_t.sprite_ids = {150031};
  ontop_t.server_id = 205; ontop_t.client_id = 205; ontop_t.flags = Domain::ItemFlag::OnTop;
  ontop_t.sprite_ids = {150040};

  Domain::ChunkedMap map;
  for (int16_t z : {int16_t(7), int16_t(6), int16_t(8)}) {
    for (int y = 2; y <= 5; ++y) {
      for (int x = 2; x <= 5; ++x) {
        auto *tile = map.getOrCreateTile(x, y, z);
        tile->emplaceGround(100, &ground_t);
        if ((x + y) % 2 == 0) {
          auto b2 = std::make_unique<Domain::Item>(202); b2->setType(&border2_t);
          auto b1 = std::make_unique<Domain::Item>(201); b1->setType(&border1_t);
          tile->addItem(std::move(b2));
          tile->addItem(std::move(b1));
        }
        if (x == 3 && y == 3) {
          auto tbl = std::make_unique<Domain::Item>(203); tbl->setType(&table_t);
          auto cup = std::make_unique<Domain::Item>(204); cup->setType(&cup_t);
          auto top = std::make_unique<Domain::Item>(205); top->setType(&ontop_t);
          tile->addItem(std::move(tbl));
          tile->addItem(std::move(cup));
          tile->addItem(std::move(top));
        }
        if (x == 4 && y == 4) {
          auto big = std::make_unique<Domain::Item>(200); big->setType(&big_t);
          tile->addItem(std::move(big));
        }
        if (x == 2 && y == 5) {
          tile->addItem(std::make_unique<Domain::Item>(9999));
        }
      }
    }
  }

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");

  Services::ViewSettings settings;
  settings.show_invalid_items = true;
  settings.show_creatures = true;
  settings.show_all_floors = true;

  Rendering::TileRenderer tile_renderer(batch, sprite_mgr, nullptr, &settings);
  Rendering::ChunkRenderingStrategy strategy(tile_renderer, batch, sprite_mgr);
  Rendering::RenderState state(nullptr);
  require(state.ensureGpuInitialized(ctx.device(), pipelines),
          "RenderState::ensureGpuInitialized failed");
  Rendering::AnimationTicks ticks{};

  constexpr int W = 256, H = 256;
  Rendering::GpuRenderTarget rt_cached(ctx.device().handle());
  Rendering::GpuRenderTarget rt_dynamic(ctx.device().handle());
  require(rt_cached.resize(W, H) && rt_dynamic.resize(W, H),
          "GpuRenderTarget::resize failed");
  const glm::mat4 mvp = glm::ortho(0.0f, static_cast<float>(W),
                                   static_cast<float>(H), 0.0f, -1.0f, 1.0f);

  std::vector<uint32_t> missing;
  int rendered = 0;

  const std::pair<int, float> cases[] = {{7, 0.0f}, {6, 32.0f}, {8, -32.0f}};
  for (auto [fl, offset] : cases) {
    const Domain::Chunk *chunk = map.getChunk(0, 0, static_cast<int16_t>(fl));
    require(chunk != nullptr, "Missing test chunk");

    const auto [px_c, px_d] = renderCachedAndDynamic(
        ctx, pipelines, staging, strategy, batch, sprite_mgr, state, ticks,
        *chunk, fl, offset, 1u, rt_cached, rt_dynamic, mvp, missing, rendered);
    size_t diffs = 0;
    size_t non_black = 0;
    for (size_t i = 0; i < px_c.size(); i += 4) {
      if (px_c[i] != 0 || px_c[i + 1] != 0 || px_c[i + 2] != 0) {
        ++non_black;
      }
      if (px_c[i] != px_d[i] || px_c[i + 1] != px_d[i + 1] ||
          px_c[i + 2] != px_d[i + 2] || px_c[i + 3] != px_d[i + 3]) {
        ++diffs;
      }
    }
    require(non_black > 5000, "Rendered image unexpectedly empty");
    require(diffs == 0,
            "Cached vs Dynamic Painter's parity failed on floor " +
                std::to_string(fl) + " diffs=" + std::to_string(diffs));
  }

  require(state.chunk_cache.getCacheSize() == 3,
          "Expected all 3 floors cached simultaneously");
  const auto *c7_before = state.chunk_cache.get(0, 0, 7);
  require(c7_before != nullptr && c7_before->valid, "Floor 7 cache lost");
  const uint32_t orig_slab = c7_before->slab_index;
  const uint32_t orig_base = c7_before->base_instance;

  const Domain::Chunk *chunk7 = map.getChunk(0, 0, 7);
  auto before_edit = readTarget(ctx, rt_cached);
  const uint32_t ver_before = chunk7->getContentVersion();
  map.getTile(2, 2, 7)->emplaceGround(101, &ground_alt, 1, true);
  require(chunk7->getContentVersion() > ver_before,
          "Chunk content_version did not increment on tile edit");
  require(state.chunk_cache.get(0, 0, 7)->slab_index == orig_slab &&
              state.chunk_cache.get(0, 0, 7)->base_instance == orig_base,
          "Unexpected cache mutation before re-render");

  auto after_edit = renderCachedOnly(ctx, pipelines, staging, strategy, batch,
                                     sprite_mgr, state, ticks, *chunk7, 7, 0.0f,
                                     1u, rt_cached, mvp, missing, rendered);
  require(after_edit != before_edit, "Edited chunk did not rebuild in cache");

  // Verify 3-frame deferred arena recycling without validation errors
  for (int f = 0; f < 6; ++f) {
    state.chunk_cache.advanceFrame();
    state.chunk_cache.invalidate(0, 0, 7);
    (void)renderCachedOnly(ctx, pipelines, staging, strategy, batch, sprite_mgr,
                           state, ticks, *chunk7, 7, 0.0f, 1u, rt_cached, mvp,
                           missing, rendered);
  }

  // Verify full MapRenderer::render path on the multi-floor map
  Rendering::MapRenderer map_renderer(nullptr, &sprite_mgr);
  require(map_renderer.initialize(ctx.device(), pipelines, staging),
          "MapRenderer::initialize failed");
  settings.current_floor = 7;
  settings.zoom = 1.0f;
  map_renderer.setViewSettings(&settings);
  map_renderer.setCameraPosition(4.0f, 4.0f);
  map_renderer.setZoom(1.0f);
  map_renderer.setFloor(7);

  Rendering::RenderState mr_state(nullptr);
  staging.reset();
  require(staging.mapBatch(true), "MapRenderer mapBatch failed");
  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  Rendering::GpuFrameContext frame;
  frame.beginFrame(ctx.device().handle(), cmd, &staging);
  map_renderer.render(frame, map, mr_state, W, H, ticks);
  frame.endFrame();
  staging.unmapAll();
  ctx.submitAndWait(cmd);

  const auto mr_px = readTarget(ctx, map_renderer.getRenderTarget());
  require(!mr_px.empty(), "MapRenderer::render readback failed");

  mr_state.releaseGpuResources();
  map_renderer.releaseGpuResources();
  state.releaseGpuResources();
  batch.shutdown();
  sprite_mgr.shutdownGpu();
  std::cout << "[PASS] Cached vs Dynamic Painter's Parity, MapRenderer & Arena Lifecycle\n";
}

void testDualFlagOnTopRendersOnceAboveCreature(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging) {
  auto source = std::make_shared<SyntheticSpriteSource>();
  source->add(500, 32, 32, 100, 100, 100, 255, false); // opaque gray ground
  source->add(501, 32, 32, 30, 220, 40, 255, false);   // opaque green creature
  source->add(502, 32, 32, 240, 40, 40, 128, false);   // semi-transparent red dual-flag OnTop

  Services::SpriteManager sprite_mgr(source, true);
  sprite_mgr.setGpuDevice(&ctx.device());
  require(sprite_mgr.initializeAsync(2), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {500u, 501u, 502u}) {
    require(sprite_mgr.preloadSprite(id) != nullptr,
            "Failed to preload sprite " + std::to_string(id));
  }
  sprite_mgr.syncLUTWithAtlas();

  Services::ClientDataService client_data;
  IO::ClientItem outfit_dat;
  outfit_dat.id = 50;
  outfit_dat.width = 1;
  outfit_dat.height = 1;
  outfit_dat.layers = 1;
  outfit_dat.pattern_x = 1;
  outfit_dat.pattern_y = 1;
  outfit_dat.pattern_z = 1;
  outfit_dat.frames = 1;
  outfit_dat.sprite_ids = {501};
  client_data.registerOutfitData(outfit_dat);

  Domain::ItemType ground_t, dual_ontop_t;
  ground_t.server_id = 100;
  ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground;
  ground_t.sprite_ids = {500};

  dual_ontop_t.server_id = 300;
  dual_ontop_t.client_id = 300;
  dual_ontop_t.flags = Domain::ItemFlag::AlwaysOnBottom | Domain::ItemFlag::OnTop;
  dual_ontop_t.always_on_top_order = 3;
  dual_ontop_t.sprite_ids = {502};

  Domain::ChunkedMap map;
  auto *t_no_creature = map.getOrCreateTile(2, 2, 7);
  t_no_creature->emplaceGround(100, &ground_t);
  {
    auto it = std::make_unique<Domain::Item>(300);
    it->setType(&dual_ontop_t);
    t_no_creature->addItem(std::move(it));
  }
  auto *t_with_creature = map.getOrCreateTile(4, 2, 7);
  t_with_creature->emplaceGround(100, &ground_t);
  {
    auto it = std::make_unique<Domain::Item>(300);
    it->setType(&dual_ontop_t);
    t_with_creature->addItem(std::move(it));
    auto cr = std::make_unique<Domain::Creature>();
    cr->name = "DualFlagHero";
    cr->outfit.lookType = 50;
    cr->direction = 0;
    t_with_creature->setCreature(std::move(cr));
  }

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");
  Services::ViewSettings settings;
  settings.show_creatures = true;
  settings.animate_items = false;
  settings.animate_creatures = false;

  Rendering::TileRenderer tile_renderer(batch, sprite_mgr, &client_data,
                                        &settings);
  Rendering::ChunkRenderingStrategy strategy(tile_renderer, batch, sprite_mgr);
  Rendering::RenderState state(&client_data);
  require(state.ensureGpuInitialized(ctx.device(), pipelines),
          "RenderState::ensureGpuInitialized failed");
  Rendering::AnimationTicks ticks{};

  constexpr int W = 256, H = 256;
  Rendering::GpuRenderTarget rt_cached(ctx.device().handle());
  Rendering::GpuRenderTarget rt_dynamic(ctx.device().handle());
  require(rt_cached.resize(W, H) && rt_dynamic.resize(W, H),
          "GpuRenderTarget::resize failed");
  const glm::mat4 mvp = glm::ortho(0.0f, static_cast<float>(W),
                                   static_cast<float>(H), 0.0f, -1.0f, 1.0f);
  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  require(chunk != nullptr && chunk->getCreatureCount() == 1,
          "Expected single creature in dual-flag test chunk");

  std::vector<uint32_t> missing;
  int rendered = 0;
  const uint64_t vkey =
      Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  const auto [px_c, px_d] = renderCachedAndDynamic(
      ctx, pipelines, staging, strategy, batch, sprite_mgr, state, ticks,
      *chunk, 7, 0.0f, vkey, rt_cached, rt_dynamic, mvp, missing, rendered);
  require(px_c == px_d,
          "Dual-flag AlwaysOnBottom|OnTop cached vs dynamic parity failed");

  auto sampleTopDown = [&](const std::vector<uint8_t> &px, int x, int y) {
    const size_t idx = (static_cast<size_t>(y) * W + x) * 4u;
    return std::array<int, 3>{px[idx + 0], px[idx + 1], px[idx + 2]};
  };
  auto nearRgb = [](const std::array<int, 3> &p, int r, int g, int b,
                    int tol = 4) {
    return std::abs(p[0] - r) <= tol && std::abs(p[1] - g) <= tol &&
           std::abs(p[2] - b) <= tol;
  };

  const auto p_no_cr = sampleTopDown(px_c, 2 * 32 + 16, 2 * 32 + 16);
  require(nearRgb(p_no_cr, 170, 70, 70),
          "Dual-flag OnTop on creature-free diagonal must draw strictly once, got (" +
              std::to_string(p_no_cr[0]) + "," + std::to_string(p_no_cr[1]) +
              "," + std::to_string(p_no_cr[2]) + ")");

  const auto p_cr = sampleTopDown(px_c, 4 * 32 + 16, 2 * 32 + 16);
  require(nearRgb(p_cr, 135, 130, 40),
          "Dual-flag OnTop on creature-bearing diagonal must draw strictly once above creature, got (" +
              std::to_string(p_cr[0]) + "," + std::to_string(p_cr[1]) + "," +
              std::to_string(p_cr[2]) + ")");

  state.releaseGpuResources();
  batch.shutdown();
  sprite_mgr.shutdownGpu();
  std::cout << "[PASS] Dual-flag AlwaysOnBottom|OnTop single Bucket-3 draw above creature (cached == dynamic)\n";
}

} // namespace

TME_TEST_MAIN(RenderCacheParityTests) {
  try {
    testFlatHashMapAndSet();
    testDomainStoreAndChunkedFloor();

    TestSupport::GpuTestContext ctx(true);
    Rendering::GpuPipelineCache pipelines;
    const auto shader_dir = Services::StoragePaths{}.findBundledShadersDir();
    require(pipelines.initialize(ctx.device().handle(), shader_dir),
            "GpuPipelineCache::initialize failed");
    Rendering::GpuStagingRing staging;
    require(staging.initialize(ctx.device().handle()),
            "GpuStagingRing::initialize failed");

    testCachedVsDynamicPaintersParityAndCacheLifecycle(ctx, pipelines, staging);
    testDualFlagOnTopRendersOnceAboveCreature(ctx, pipelines, staging);

    staging.shutdown();
    pipelines.shutdown();
    ctx.assertZeroValidationErrors();
    std::cout << "ALL RenderCacheParityTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
