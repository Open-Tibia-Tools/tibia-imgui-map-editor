#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/OpaqueTileData.h"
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
#include "Services/TechnicalItemRegistry.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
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
    uint8_t r = 0, g = 0, b = 0, a = 255;
  };
  void add(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    entries_[id] = Entry{r, g, b, a};
    max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0x20260417u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override {
    return {32, 32};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = entries_.find(id);
    if (it == entries_.end()) {
      return std::nullopt;
    }
    IO::DecodedSprite s;
    s.width = 32;
    s.height = 32;
    s.rgba_data.resize(32u * 32u * 4u);
    for (size_t i = 0; i < 32u * 32u; ++i) {
      s.rgba_data[i * 4u + 0] = it->second.r;
      s.rgba_data[i * 4u + 1] = it->second.g;
      s.rgba_data[i * 4u + 2] = it->second.b;
      s.rgba_data[i * 4u + 3] = it->second.a;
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

size_t countDiffPixels(const std::vector<uint8_t> &a,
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

void runGpuParityTest() {
  TestSupport::GpuTestContext ctx(true);
  const auto shader_dir = Services::StoragePaths{}.findBundledShadersDir();
  Rendering::GpuPipelineCache pipelines;
  require(pipelines.initialize(ctx.device().handle(), shader_dir),
          "GpuPipelineCache::initialize failed");
  Rendering::GpuStagingRing staging;
  require(staging.initialize(ctx.device().handle()),
          "GpuStagingRing::initialize failed");

  auto source = std::make_shared<SyntheticSpriteSource>();
  source->add(1001, 60, 140, 60);  // Ground
  source->add(1002, 160, 120, 80); // Blocking item
  source->add(1003, 180, 180, 190); // House wall / non-ground item
  source->add(1004, 120, 120, 120); // Tech sprite fallback

  Services::SpriteManager sprite_mgr(source, true);
  sprite_mgr.setGpuDevice(&ctx.device());
  require(sprite_mgr.initializeAsync(2), "SpriteManager init failed");
  for (uint32_t id : {1001u, 1002u, 1003u, 1004u}) {
    require(sprite_mgr.preloadSprite(id) != nullptr, "Preload failed");
  }
  sprite_mgr.syncLUTWithAtlas();

  Services::ClientDataService client_data; // Default data_source_ == OTB
  Services::TechnicalItemRegistry tech_items;

  Domain::ItemType ground_t;
  ground_t.server_id = 100;
  ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground;
  ground_t.sprite_ids = {1001};

  Domain::ItemType blocker_t;
  blocker_t.server_id = 200;
  blocker_t.client_id = 200;
  blocker_t.flags = Domain::ItemFlag::Unpassable;
  blocker_t.sprite_ids = {1002};

  Domain::ItemType wall_t;
  wall_t.server_id = 201;
  wall_t.client_id = 201;
  wall_t.flags = Domain::ItemFlag::Unpassable;
  wall_t.sprite_ids = {1003};

  Domain::ItemType tech_stair_t;
  tech_stair_t.server_id = 459;
  tech_stair_t.client_id = 469;
  tech_stair_t.group = Domain::ItemGroup::Ground;
  tech_stair_t.sprite_ids = {1004};

  Domain::ItemType tech_wall_t;
  tech_wall_t.server_id = 1548;
  tech_wall_t.client_id = 2187;
  tech_wall_t.flags = Domain::ItemFlag::Unpassable;
  tech_wall_t.sprite_ids = {1004};

  Domain::ChunkedMap map;
  auto *t0 = map.getOrCreateTile(0, 0, 7);
  t0->emplaceGround(100, &ground_t);
  {
    auto it = std::make_unique<Domain::Item>(200);
    it->setType(&blocker_t);
    t0->addItem(std::move(it));
  }
  map.getOrCreateTile(1, 0, 7)->emplaceGround(459, &tech_stair_t);
  auto *t2 = map.getOrCreateTile(2, 0, 7);
  t2->emplaceGround(100, &ground_t);
  {
    auto it = std::make_unique<Domain::Item>(1548);
    it->setType(&tech_wall_t);
    t2->addItem(std::move(it));
  }
  map.getOrCreateTile(3, 0, 7)->emplaceGround(9999, nullptr);
  auto *t4 = map.getOrCreateTile(0, 1, 7);
  t4->emplaceGround(100, &ground_t);
  t4->setHouseId(1);
  {
    auto it = std::make_unique<Domain::Item>(201);
    it->setType(&wall_t);
    t4->addItem(std::move(it));
  }
  auto *t5 = map.getOrCreateTile(1, 1, 7);
  t5->emplaceGround(100, &ground_t);
  t5->setHouseId(2);
  auto *t6 = map.getOrCreateTile(2, 1, 7);
  t6->emplaceGround(100, &ground_t);
  t6->addHouseExitId(1);
  auto *t7 = map.getOrCreateTile(3, 1, 7);
  t7->emplaceGround(100, &ground_t);
  auto opaque = std::make_unique<Domain::InvalidZoneState>();
  opaque->unknownMapFlags = 0x10u;
  t7->setOpaqueData(std::move(opaque));

  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  require(chunk != nullptr, "Test chunk missing");

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");

  Services::ViewSettings settings;
  Rendering::TileRenderer tile_renderer(batch, sprite_mgr, &client_data,
                                        &settings);
  tile_renderer.setTechnicalItemRegistry(&tech_items);
  Rendering::ChunkRenderingStrategy strategy(tile_renderer, batch, sprite_mgr);
  Rendering::RenderState state(nullptr);
  require(state.ensureGpuInitialized(ctx.device(), pipelines),
          "RenderState::ensureGpuInitialized failed");
  Rendering::AnimationTicks ticks{};

  constexpr int W = 128, H = 64;
  Rendering::GpuRenderTarget rt_cached(ctx.device().handle());
  Rendering::GpuRenderTarget rt_dynamic(ctx.device().handle());
  require(rt_cached.resize(W, H) && rt_dynamic.resize(W, H),
          "GpuRenderTarget::resize failed");
  const glm::mat4 mvp = glm::ortho(0.0f, static_cast<float>(W),
                                   static_cast<float>(H), 0.0f, -1.0f, 1.0f);

  const Rendering::RenderOverlayUniforms modes[] = {
      {.show_technical_items = true,
       .show_invalid_tiles = true,
       .show_invalid_zones = true,
       .show_houses = true,
       .ext_house_shader = true,
       .show_blocking = true,
       .ext_pathing_shader = true,
       .show_towns = true,
       .current_house_id = 1},
      {.show_technical_items = true,
       .show_invalid_tiles = true,
       .show_invalid_zones = true,
       .show_houses = true,
       .ext_house_shader = false,
       .show_blocking = true,
       .ext_pathing_shader = false,
       .show_towns = true,
       .current_house_id = 2},
      {.show_technical_items = false,
       .show_invalid_tiles = false,
       .show_invalid_zones = false,
       .show_houses = false,
       .ext_house_shader = false,
       .show_blocking = false,
       .ext_pathing_shader = false,
       .show_towns = false,
       .current_house_id = 0},
  };

  std::vector<uint32_t> missing;
  int rendered = 0;
  std::vector<uint8_t> mode_pixels[3];
  uint32_t orig_slab = 0;
  uint32_t orig_base = 0;

  Rendering::MultiDrawIndirectRenderer mdi;
  require(mdi.initialize(ctx.device()),
          "MultiDrawIndirectRenderer::initialize failed");

  for (size_t m = 0; m < 3; ++m) {
    batch.setOverlayUniforms(modes[m]);

    // Cached path
    {
      staging.reset();
      require(staging.mapBatch(true), "Cached mapBatch failed");
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
      require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
      Rendering::ChunkRenderingStrategy::Context ctx_c(
          state, ticks, missing, rendered, 7, 0.0f, *chunk, 1u, false);
      auto *cached = strategy.renderCached(*chunk, ctx_c, cp, &staging);
      require(cached != nullptr && cached->valid, "Cached chunk missing");
      mdi.clear();
      mdi.addDrawRange(cached->base_instance, cached->instance_count);
      require(mdi.prepareIndirectDraws(cp, &staging),
              "prepareIndirectDraws failed");
      SDL_EndGPUCopyPass(cp);
      staging.unmapAll();
      if (m == 0) {
        orig_slab = cached->slab_index;
        orig_base = cached->base_instance;
      } else {
        require(cached->slab_index == orig_slab &&
                    cached->base_instance == orig_base,
                "Overlay uniform change unexpectedly rebuilt chunk buffer");
      }

      const SDL_GPUColorTargetInfo ct =
          rt_cached.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
      SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
      require(rp != nullptr, "SDL_BeginGPURenderPass failed");
      batch.beginTiles(mvp);
      batch.recordTileSetup(cmd, rp, sprite_mgr.getAtlasManager(),
                            sprite_mgr.getSpriteLUT(), rt_cached.format());
      mdi.drawIndirect(rp, state.chunk_cache.getSlabBuffer(cached->slab_index),
                       0u, static_cast<uint32_t>(mdi.getCommandCount()));
      SDL_EndGPURenderPass(rp);
      ctx.submitAndWait(cmd);
    }

    // Dynamic path
    {
      staging.reset();
      require(staging.mapBatch(true), "Dynamic mapBatch failed");
      batch.begin(mvp);
      Rendering::ChunkRenderingStrategy::Context ctx_d(
          state, ticks, missing, rendered, 7, 0.0f, *chunk, 1u, false);
      strategy.renderDynamic(*chunk, ctx_d);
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
    const size_t parity_diffs = countDiffPixels(px_c, px_d);
    require(parity_diffs == 0,
            "Cached vs dynamic indicator parity failed for mode " +
                std::to_string(m) + " diffs=" + std::to_string(parity_diffs));
    mode_pixels[m] = std::move(px_c);
  }

  require(countDiffPixels(mode_pixels[0], mode_pixels[1]) > 0,
          "Expected pixel diff between ext ON/house 1 and classic/house 2");
  require(countDiffPixels(mode_pixels[0], mode_pixels[2]) > 0,
          "Expected pixel diff between all overlays ON and all overlays OFF");

  // Also verify MapRenderer::render with technical items + house + blocking overlays
  {
    Rendering::MapRenderer mr(&client_data, &sprite_mgr);
    mr.setTechnicalItemRegistry(&tech_items);
    require(mr.initialize(ctx.device(), pipelines, staging),
            "MapRenderer::initialize failed");
    settings.show_all_floors = false;
    settings.show_technical_items = true;
    settings.show_invalid_tiles = true;
    settings.show_houses = true;
    settings.show_blocking = true;
    settings.current_floor = 7;
    settings.zoom = 1.0f;
    mr.setViewSettings(&settings);
    mr.setCameraPosition(2.0f, 1.0f);
    mr.setZoom(1.0f);
    mr.setFloor(7);
    mr.setCurrentHouseId(1u);

    Rendering::RenderState mr_state(&client_data);
    staging.reset();
    require(staging.mapBatch(true), "MapRenderer mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    mr.render(frame, map, mr_state, W, H, ticks);
    frame.endFrame();
    staging.unmapAll();
    ctx.submitAndWait(cmd);
    require(!readTarget(ctx, mr.getRenderTarget()).empty(),
            "MapRenderer::render readback failed");
    mr_state.releaseGpuResources();
    mr.releaseGpuResources();
  }

  // Verify Waypoint (blue "waypt"), Spawn (magenta "spawn"), and NpcSpawn (orange "npc") GPU badges.
  std::vector<uint8_t> ind_px;
  {
    staging.reset();
    require(staging.mapBatch(true), "Indicator badge mapBatch failed");
    Rendering::AtlasRegion dummy{};
    batch.setOverlayUniforms(Rendering::RenderOverlayUniforms{});
    batch.begin(mvp);
    batch.draw(0.0f, 0.0f, 32.0f, 32.0f, dummy, 1.0f, 1.0f, 1.0f, 1.0f,
               static_cast<uint32_t>(Core::TileIndicatorType::Waypoint), 0u);
    batch.draw(32.0f, 0.0f, 32.0f, 32.0f, dummy, 1.0f, 1.0f, 1.0f, 1.0f,
               static_cast<uint32_t>(Core::TileIndicatorType::Spawn), 0u);
    batch.draw(64.0f, 0.0f, 32.0f, 32.0f, dummy, 1.0f, 1.0f, 1.0f, 1.0f,
               static_cast<uint32_t>(Core::TileIndicatorType::NpcSpawn), 0u);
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
    ind_px = readTarget(ctx, rt_dynamic);
  }

  auto pxAt = [&](int x, int y_top) -> const uint8_t * {
    return &ind_px[(static_cast<size_t>(y_top) * W + x) * 4u];
  };
  auto hasWhiteGlyph = [&](int x0, int x1) {
    for (int y = 11; y <= 19; ++y) {
      for (int x = x0; x <= x1; ++x) {
        const uint8_t *p = pxAt(x, y);
        if (p[0] > 240 && p[1] > 240 && p[2] > 240) {
          return true;
        }
      }
    }
    return false;
  };
  const uint8_t *wp_corner = pxAt(0, 0);
  const uint8_t *wp_wash = pxAt(5, 5);
  require(wp_corner[0] < 30 && wp_corner[1] < 30 && wp_corner[2] < 30,
          "Waypoint badge corner must be dark border");
  require(wp_wash[2] > 80 && wp_wash[2] > wp_wash[0] + 40,
          "Waypoint badge interior must be blue wash");
  require(hasWhiteGlyph(2, 29), "Waypoint badge missing white glyph pixels");

  const uint8_t *sp_corner = pxAt(32, 0);
  const uint8_t *sp_wash = pxAt(37, 5);
  require(sp_corner[0] < 30 && sp_corner[1] < 30 && sp_corner[2] < 30,
          "Spawn badge corner must be dark border");
  require(sp_wash[0] > 80 && sp_wash[2] > 80 && sp_wash[1] < 30,
          "Spawn badge interior must be magenta wash");
  require(hasWhiteGlyph(34, 61), "Spawn badge missing white glyph pixels");

  const uint8_t *npc_corner = pxAt(64, 0);
  const uint8_t *npc_wash = pxAt(69, 5);
  require(npc_corner[0] < 30 && npc_corner[1] < 30 && npc_corner[2] < 30,
          "NpcSpawn badge corner must be dark border");
  require(npc_wash[0] > 80 && npc_wash[1] > 40 && npc_wash[2] < 30,
          "NpcSpawn badge interior must be orange #FF9900 wash");
  require(hasWhiteGlyph(66, 93),
          "NpcSpawn badge missing white 'npc' glyph pixels");

  state.releaseGpuResources();
  batch.shutdown();
  sprite_mgr.shutdownGpu();
  staging.shutdown();
  pipelines.shutdown();
  ctx.assertZeroValidationErrors();

  std::cout << "[PASS] TileIndicatorGpuParityTests (0 parity diffs, zero buffer rebuilds, Waypoint+Spawn+NpcSpawn badges)\n";
}

} // namespace

TME_TEST_MAIN(TileIndicatorGpuParityTests) {
  try {
    runGpuParityTest();
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TileIndicatorGpuParityTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
