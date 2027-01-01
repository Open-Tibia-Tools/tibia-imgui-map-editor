#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "Domain/MinimapColorTable.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/MultiDrawIndirectRenderer.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Rendering/Passes/TeleportPreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkSpriteCache.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "UI/Windows/MinimapWindow.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

struct DummySpriteSource final : IO::ISpriteSource {
  uint32_t getSpriteCount() const override { return 1; }
  uint32_t getSignature() const override { return 1; }
  bool isTransparent() const override { return false; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override {
    return {32, 32};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t) override {
    return std::nullopt;
  }
};

void checkPixelRgb(const std::vector<uint8_t> &rgba, int w, int x, int y,
                   uint8_t er, uint8_t eg, uint8_t eb, int tol,
                   const std::string &label) {
  const size_t idx =
      (static_cast<size_t>(y) * static_cast<size_t>(w) +
       static_cast<size_t>(x)) *
      4u;
  const int dr = std::abs(static_cast<int>(rgba[idx + 0]) - er);
  const int dg = std::abs(static_cast<int>(rgba[idx + 1]) - eg);
  const int db = std::abs(static_cast<int>(rgba[idx + 2]) - eb);
  require(dr <= tol && dg <= tol && db <= tol,
          label + " got=(" + std::to_string(rgba[idx + 0]) + "," +
              std::to_string(rgba[idx + 1]) + "," +
              std::to_string(rgba[idx + 2]) + ") expected=(" +
              std::to_string(er) + "," + std::to_string(eg) + "," +
              std::to_string(eb) + ")");
}

void testMinimapRendererAndParity() {
  TestSupport::GpuTestContext ctx(true);
  Rendering::GpuPipelineCache pipelines;
  const auto shadersDir = Services::StoragePaths{}.findBundledShadersDir();
  require(pipelines.initialize(ctx.device().handle(), shadersDir),
          "GpuPipelineCache::initialize failed");
  Rendering::GpuStagingRing staging;
  require(staging.initialize(ctx.device().handle()),
          "GpuStagingRing::initialize failed");

  Domain::ItemType c_red, c_green, c_blue;
  c_red.server_id = 100;
  c_red.group = Domain::ItemGroup::Ground;
  c_red.minimap_color = 180;
  c_green.server_id = 101;
  c_green.group = Domain::ItemGroup::Ground;
  c_green.minimap_color = 30;
  c_blue.server_id = 102;
  c_blue.group = Domain::ItemGroup::Ground;
  c_blue.minimap_color = 5;

  Domain::ChunkedMap map;
  map.getOrCreateTile(10, 10, 7)->emplaceGround(100, &c_red);
  map.getOrCreateTile(20, 20, 7)->emplaceGround(101, &c_green);
  map.getOrCreateTile(12, 12, 6)->emplaceGround(102, &c_blue);
  map.getOrCreateTile(14, 14, 7)->emplaceGround(101, &c_green);

  for (int dy = 0; dy < 16; ++dy) {
    for (int dx = 0; dx < 16; ++dx) {
      map.getOrCreateTile(32000 + dx, 32000 + dy, 7)
          ->emplaceGround(100, &c_red);
    }
  }

  uint8_t rr = 0, rg = 0, rb = 0, gr = 0, gg = 0, gb = 0, br = 0, bg = 0,
          bb = 0;
  Domain::MinimapColorTable::getRGB(180, rr, rg, rb);
  Domain::MinimapColorTable::getRGB(30, gr, gg, gb);
  Domain::MinimapColorTable::getRGB(5, br, bg, bb);

  {
    Rendering::MinimapRenderer renderer;
    require(renderer.initialize(ctx.device(), pipelines, staging),
            "MinimapRenderer::initialize failed");
    renderer.setMap(&map, nullptr);
    renderer.setFloor(7);
    renderer.setShowAllFloors(false);
    renderer.setZoomStep(8); // 1:1
    renderer.setViewCenter(16.0, 16.0);
    {
      staging.reset();
      require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      Rendering::GpuFrameContext frame_ctx;
      frame_ctx.beginFrame(ctx.device().handle(), cmd, &staging);
      renderer.update(frame_ctx, 64, 64);
      frame_ctx.endFrame();
      staging.unmapAll();
      ctx.submitAndWait(cmd);
    }

    std::vector<uint8_t> rgba;
    int w = 0;
    int h = 0;
    require(renderer.captureCleanRgba(rgba, w, h) && w == 64 && h == 64,
            "captureCleanRgba failed");

    // 1. Top-down orientation (NW (10,10) -> (26,26), SE (20,20) -> (36,36))
    checkPixelRgb(rgba, w, 26, 26, rr, rg, rb, 1,
                  "NW tile orientation/color");
    checkPixelRgb(rgba, w, 36, 36, gr, gg, gb, 1,
                  "SE tile orientation/color");

    // 2. Incremental chunk version update without full rebuild
    map.getOrCreateTile(10, 10, 7)->emplaceGround(102, &c_blue, 1, true);
    require(renderer.captureCleanRgba(rgba, w, h),
            "capture after edit failed");
    checkPixelRgb(rgba, w, 26, 26, br, bg, bb, 1,
                  "Dirty chunk update color");

    // 3. Multi-floor shading (floor 6 viewing floor 7 dimmed by 0.45 black)
    renderer.setFloor(6);
    renderer.setShowAllFloors(true);
    require(renderer.captureCleanRgba(rgba, w, h),
            "multi-floor capture failed");
    checkPixelRgb(rgba, w, 28, 28, br, bg, bb, 1,
                  "Floor 6 top tile full bright");
    checkPixelRgb(rgba, w, 30, 30,
                  static_cast<uint8_t>(std::lround(gr * 0.55f)),
                  static_cast<uint8_t>(std::lround(gg * 0.55f)),
                  static_cast<uint8_t>(std::lround(gb * 0.55f)), 2,
                  "Floor 7 under floor 6 dimmed");
    checkPixelRgb(rgba, w, 0, 0, 0, 0, 0, 0, "Void background pure black");
    require(rgba[(static_cast<size_t>(30) * w + 30) * 4u + 3u] == 255,
            "Shaded tile target alpha must remain 255");
    require(rgba[3u] == 255, "Void background target alpha must remain 255");

    // 4. Coarse Overview LOD at zoom step 0 (1:16)
    const size_t fine_pages_before = renderer.getCachedPageCount();
    renderer.setFloor(7);
    renderer.setShowAllFloors(false);
    renderer.setZoomStep(0);
    renderer.setViewCenter(32000.0, 32000.0);
    require(renderer.captureCleanRgba(rgba, w, h), "overview capture failed");
    require(renderer.getCachedPageCount() == fine_pages_before,
            "Zoom step 0 must use overview LOD rather than fine page cache");
    checkPixelRgb(rgba, w, 32, 32, rr, rg, rb, 1,
                  "Overview LOD chunk color");

    // 4b. renderViewTo reuses caches with ZERO camera/state mutation
    const double saved_cx = renderer.getCenterX();
    const double saved_cy = renderer.getCenterY();
    const int16_t saved_floor = renderer.getFloor();
    const int saved_zoom = renderer.getZoomStep();
    const bool saved_all = renderer.isShowAllFloors();
    SDL_GPUTexture *saved_tex = renderer.getTexture();

    Rendering::GpuRenderTarget tp_target(ctx.device().handle());
    {
      staging.reset();
      require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      Rendering::GpuFrameContext frame_ctx;
      frame_ctx.beginFrame(ctx.device().handle(), cmd, &staging);
      const bool ok = renderer.renderViewTo(
          frame_ctx, tp_target, 480, 352,
          Rendering::MinimapRenderer::RenderViewParams{
              .map = &map,
              .client_data = nullptr,
              .center_x = 20.5,
              .center_y = 20.5,
              .floor = 7,
              .zoom_step = 12,
              .show_all_floors = false,
              .floor_visibility_mode =
                  Core::FloorVisibilityMode::ClientVisible,
              .allow_dirty_refresh = true,
          });
      frame_ctx.endFrame();
      staging.unmapAll();
      ctx.submitAndWait(cmd);
      require(ok && tp_target.isValid() && tp_target.texture() != saved_tex,
              "renderViewTo must render into external GpuRenderTarget");
    }
    require(renderer.getCenterX() == saved_cx &&
                renderer.getCenterY() == saved_cy &&
                renderer.getFloor() == saved_floor &&
                renderer.getZoomStep() == saved_zoom &&
                renderer.isShowAllFloors() == saved_all &&
                renderer.getTexture() == saved_tex,
            "renderViewTo must NOT mutate MinimapRenderer camera, zoom, floor, or target");

    std::vector<uint8_t> tp_rgba;
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), tp_target.texture(), 480u, 352u, tp_rgba),
            "GpuReadback failed on renderViewTo target");
    checkPixelRgb(tp_rgba, 480, 240, 176, gr, gg, gb, 1,
                  "renderViewTo center tile (20.5, 20.5) exact alignment");

    // 4c. Non-tautological idle skip + multi-edit chunk sync (zero dropped edits)
    Domain::ChunkedMap stroke_map;
    stroke_map.getOrCreateTile(30, 30, 7)->emplaceGround(101, &c_green);
    stroke_map.getOrCreateTile(33, 30, 7)->emplaceGround(101, &c_green);
    stroke_map.getOrCreateTile(30, 33, 7)->emplaceGround(101, &c_green);
    stroke_map.getOrCreateTile(33, 33, 7)->emplaceGround(101, &c_green);

    renderer.setMap(&stroke_map, nullptr);
    renderer.setFloor(7);
    renderer.setShowAllFloors(false);
    renderer.setZoomStep(8); // 1:1
    renderer.setViewCenter(32.0, 32.0);
    renderer.setUpdateDelayMs(0);

    auto runUpdate = [&]() {
      staging.reset();
      require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      Rendering::GpuFrameContext frame_ctx;
      frame_ctx.beginFrame(ctx.device().handle(), cmd, &staging);
      renderer.update(frame_ctx, 64, 64);
      frame_ctx.endFrame();
      staging.unmapAll();
      ctx.submitAndWait(cmd);
    };

    runUpdate();
    const uint64_t passes_after_first = renderer.getRenderPassCount();
    runUpdate();
    runUpdate();
    require(renderer.getRenderPassCount() == passes_after_first,
            "Idle MinimapRenderer::update must skip GPU render pass");

    std::vector<uint8_t> stroke_rgba;
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), renderer.getTexture(), 64u, 64u, stroke_rgba),
            "GpuReadback failed on idle minimap target");
    checkPixelRgb(stroke_rgba, 64, 30, 30, gr, gg, gb, 1, "Anchor (30,30) green");
    checkPixelRgb(stroke_rgba, 64, 31, 31, 0, 0, 0, 0, "Corner (31,31) void");

    // Paint across all 4 chunk boundaries + two separate edits in chunk (0,0).
    const std::vector<Domain::Position> corner_positions = {
        {2, 2, 7}, {20, 20, 7}, {31, 31, 7}, {32, 31, 7}, {31, 32, 7}, {32, 32, 7}};
    for (const auto &p : corner_positions) {
      stroke_map.getOrCreateTile(p)->emplaceGround(100, &c_red);
    }
    runUpdate();
    require(renderer.getRenderPassCount() == passes_after_first + 1u,
            "Dirty edit must trigger exactly one minimap render pass");
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), renderer.getTexture(), 64u, 64u, stroke_rgba),
            "GpuReadback failed after chunk dirty update");
    for (const auto &p : corner_positions) {
      checkPixelRgb(stroke_rgba, 64, p.x, p.y, rr, rg, rb, 1, "Painted tile");
    }
    checkPixelRgb(stroke_rgba, 64, 30, 30, gr, gg, gb, 1, "Anchor (30,30) intact");
    checkPixelRgb(stroke_rgba, 64, 33, 30, gr, gg, gb, 1, "Anchor (33,30) intact");
    checkPixelRgb(stroke_rgba, 64, 30, 33, gr, gg, gb, 1, "Anchor (30,33) intact");
    checkPixelRgb(stroke_rgba, 64, 33, 33, gr, gg, gb, 1, "Anchor (33,33) intact");

    // Erase one corner tile and verify clear.
    (void)stroke_map.removeTile(31, 31, 7);
    runUpdate();
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), renderer.getTexture(), 64u, 64u, stroke_rgba),
            "GpuReadback failed after erase");
    checkPixelRgb(stroke_rgba, 64, 31, 31, 0, 0, 0, 0, "Erased (31,31) cleared");
    checkPixelRgb(stroke_rgba, 64, 32, 31, rr, rg, rb, 1, "Adjacent (32,31) intact");
    checkPixelRgb(stroke_rgba, 64, 31, 32, rr, rg, rb, 1, "Adjacent (31,32) intact");
    checkPixelRgb(stroke_rgba, 64, 32, 32, rr, rg, rb, 1, "Adjacent (32,32) intact");

    // 4d. Failed staging must NOT commit versions or clear view_dirty_
    stroke_map.getOrCreateTile(20, 20, 7)->emplaceGround(102, &c_blue, 1, true);
    {
      Rendering::GpuStagingRing uninit_staging;
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      Rendering::GpuFrameContext fail_ctx;
      fail_ctx.beginFrame(ctx.device().handle(), cmd, &uninit_staging);
      renderer.update(fail_ctx, 64, 64);
      fail_ctx.endFrame();
      ctx.submitAndWait(cmd);
    }
    // Retry with valid staging and NO further map edits.
    runUpdate();
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), renderer.getTexture(), 64u, 64u, stroke_rgba),
            "GpuReadback failed after staging retry");
    checkPixelRgb(stroke_rgba, 64, 20, 20, br, bg, bb, 1,
                  "Failed staging must retry and render updated blue tile");

    // 4e. Overview LOD dirty superchunk update after initial render
    for (int dy = 0; dy < 16; ++dy) {
      for (int dx = 0; dx < 16; ++dx) {
        map.getOrCreateTile(32000 + dx, 32000 + dy, 7)
            ->emplaceGround(102, &c_blue, 1, true);
      }
    }
    renderer.setMap(&map, nullptr);
    renderer.setFloor(7);
    renderer.setShowAllFloors(false);
    renderer.setZoomStep(0);
    renderer.setViewCenter(32000.0, 32000.0);
    require(renderer.captureCleanRgba(rgba, w, h),
            "overview capture after dirty edit failed");
    checkPixelRgb(rgba, w, 32, 32, br, bg, bb, 1,
                  "Overview LOD dirty superchunk updated to blue");

    // 4f. ClientDataService catalog epoch change invalidates cached minimap colors
    Services::ClientDataService client_data;
    Domain::ItemType item_red;
    item_red.server_id = 500;
    item_red.group = Domain::ItemGroup::Ground;
    item_red.minimap_color = 180;
    client_data.getMutableItemDefinitionStore().setItems({item_red});
    client_data.rebuildItemIndexes();

    Domain::ChunkedMap catalog_map;
    catalog_map.getOrCreateTile(16, 16, 7)->setGround(
        std::make_unique<Domain::Item>(500u));
    renderer.setMap(&catalog_map, &client_data);
    renderer.setFloor(7);
    renderer.setShowAllFloors(false);
    renderer.setZoomStep(8);
    renderer.setViewCenter(16.0, 16.0);
    runUpdate();
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), renderer.getTexture(), 64u, 64u, stroke_rgba),
            "GpuReadback failed for catalog red");
    checkPixelRgb(stroke_rgba, 64, 32, 32, rr, rg, rb, 1,
                  "Initial client_data minimap color red");

    Domain::ItemType item_green = item_red;
    item_green.minimap_color = 30;
    client_data.getMutableItemDefinitionStore().setItems({item_green});
    client_data.rebuildItemIndexes();
    runUpdate();
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), renderer.getTexture(), 64u, 64u, stroke_rgba),
            "GpuReadback failed for catalog green");
    checkPixelRgb(stroke_rgba, 64, 32, 32, gr, gg, gb, 1,
                  "Rebuilt client_data must invalidate cached minimap color to green");

    const size_t pages_before_capture = renderer.getCachedPageCount();
    Domain::ItemType item_blue = item_red;
    item_blue.minimap_color = 5;
    client_data.getMutableItemDefinitionStore().setItems({item_blue});
    client_data.rebuildItemIndexes();
    require(renderer.captureCleanRgba(rgba, w, h),
            "captureCleanRgba after catalog reload failed");
    checkPixelRgb(rgba, w, 32, 32, br, bg, bb, 1,
                  "captureCleanRgba after catalog reload must render blue");
    require(renderer.getCachedPageCount() == pages_before_capture,
            "captureCleanRgba must evict stale client_key pages on reload");

    // 4g. MinimapWindow::forgetMap evicts pre-clear() pages even after map.clear()
    UI::MinimapWindow mm_win;
    mm_win.setGpuContext(&ctx.device(), &pipelines, &staging, nullptr);
    Domain::ChunkedMap clear_map;
    clear_map.getOrCreateTile(10, 10, 7)->emplaceGround(100, &c_red);
    mm_win.setMap(&clear_map, nullptr);
    mm_win.getRenderer().setViewCenter(10.0, 10.0);
    mm_win.getRenderer().setViewportSize(64, 64);
    require(mm_win.getRenderer().initialize(ctx.device(), pipelines, staging),
            "MinimapWindow renderer init failed");
    std::vector<uint8_t> clear_rgba;
    int cw = 0, ch = 0;
    require(mm_win.getRenderer().captureCleanRgba(clear_rgba, cw, ch),
            "captureCleanRgba for clear_map failed");
    require(mm_win.getRenderer().getCachedPageCount() == 1u,
            "Expected 1 cached page before map.clear()");
    clear_map.clear();
    mm_win.forgetMap(&clear_map);
    require(mm_win.getRenderer().getCachedPageCount() == 0u,
            "forgetMap after map.clear() must evict pre-clear cached page");
    mm_win.releaseGpuResources();

    // 4h. Negative/overflow coordinate refresh on both fine page and overview LOD
    Domain::ChunkedMap ov_map;
    ov_map.getOrCreateTile(-10, -10, 7)->emplaceGround(100, &c_red);
    for (int dy = 0; dy < 16; ++dy) {
      for (int dx = 0; dx < 16; ++dx) {
        ov_map.getOrCreateTile(-16 + dx, -16 + dy, 7)
            ->emplaceGround(100, &c_red);
      }
    }
    renderer.setMap(&ov_map, nullptr);
    renderer.setFloor(7);
    renderer.setShowAllFloors(false);
    renderer.setZoomStep(8); // fine page (-1, -1)
    renderer.setViewCenter(-10.0, -10.0);
    runUpdate();
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), renderer.getTexture(), 64u, 64u, stroke_rgba),
            "GpuReadback failed for negative fine page");
    checkPixelRgb(stroke_rgba, 64, 32, 32, rr, rg, rb, 1,
                  "Negative overflow fine tile initially red");
    ov_map.getOrCreateTile(-10, -10, 7)->emplaceGround(102, &c_blue, 1, true);
    runUpdate();
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), renderer.getTexture(), 64u, 64u, stroke_rgba),
            "GpuReadback failed after negative fine edit");
    checkPixelRgb(stroke_rgba, 64, 32, 32, br, bg, bb, 1,
                  "Negative overflow fine tile updated to blue");

    renderer.setZoomStep(0); // overview LOD (-1, -1)
    renderer.setViewCenter(-16.0, -16.0);
    runUpdate();
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), renderer.getTexture(), 64u, 64u, stroke_rgba),
            "GpuReadback failed for negative overview page");
    checkPixelRgb(stroke_rgba, 64, 32, 32, rr, rg, rb, 1,
                  "Negative overflow overview initially red");
    for (int dy = 0; dy < 16; ++dy) {
      for (int dx = 0; dx < 16; ++dx) {
        ov_map.getOrCreateTile(-16 + dx, -16 + dy, 7)
            ->emplaceGround(102, &c_blue, 1, true);
      }
    }
    runUpdate();
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), renderer.getTexture(), 64u, 64u, stroke_rgba),
            "GpuReadback failed after negative overview edit");
    checkPixelRgb(stroke_rgba, 64, 32, 32, br, bg, bb, 1,
                  "Negative overflow overview updated to blue");

    renderer.shutdown();
  }
  std::cout << "[PASS] SDL_GPU MinimapRenderer orientation, dirty sync, shade, overview LOD & renderViewTo\n";

  // 5. Shift+E (show_as_minimap) bit-exact cached (ChunkSpriteCache + MDI) vs dynamic (SpriteBatch) parity
  auto dummy_src = std::make_shared<DummySpriteSource>();
  Services::SpriteManager sprite_mgr(dummy_src, false);
  sprite_mgr.setGpuDevice(&ctx.device());
  require(sprite_mgr.initializeAsync(1),
          "SpriteManager::initializeAsync failed");
  sprite_mgr.syncLUTWithAtlas();

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");

  Services::ViewSettings settings;
  settings.show_as_minimap = true;
  settings.show_all_floors = false;

  Rendering::TileRenderer tile_renderer(batch, sprite_mgr, nullptr, &settings);
  Rendering::ChunkSpriteCache chunk_cache;
  chunk_cache.setGpuDevice(&ctx.device());
  Rendering::MultiDrawIndirectRenderer mdi;
  require(mdi.initialize(ctx.device()),
          "MultiDrawIndirectRenderer::initialize failed");
  Rendering::AnimationTicks ticks{};

  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  require(chunk != nullptr, "Missing chunk for show_as_minimap parity test");

  constexpr int FW = 768;
  constexpr int FH = 768;
  Rendering::GpuRenderTarget rt_cached(ctx.device().handle());
  Rendering::GpuRenderTarget rt_dynamic(ctx.device().handle());
  require(rt_cached.resize(FW, FH) && rt_dynamic.resize(FW, FH),
          "GpuRenderTarget::resize(768x768) failed");

  const glm::mat4 mvp = glm::ortho(0.0f, static_cast<float>(FW),
                                   static_cast<float>(FH), 0.0f, -1.0f, 1.0f);
  std::vector<uint32_t> missing;

  // Cached path: TileInstance -> ChunkSpriteCache -> beginTiles + MultiDrawIndirectRenderer
  auto *cached_chunk = chunk_cache.getOrCreate(0, 0, 7);
  require(cached_chunk != nullptr, "ChunkSpriteCache::getOrCreate failed");
  auto &tiles_scratch = chunk_cache.getBuildScratch();
  tiles_scratch.clear();
  chunk->forEachTileDiagonal([&](const Domain::Tile *tile, int lx, int ly) {
    const int tx = chunk->world_x + lx;
    const int ty = chunk->world_y + ly;
    tile_renderer.queueTileToTileCache(
        *tile, tx, ty, 7, static_cast<float>(tx) * 32.0f,
        static_cast<float>(ty) * 32.0f, ticks, missing, tiles_scratch, 1.0f);
  });
  require(!tiles_scratch.empty(),
          "Expected cached TileInstances for show_as_minimap");

  {
    staging.reset();
    require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
    require(chunk_cache.uploadTiles(cached_chunk, tiles_scratch, cp, &staging),
            "ChunkSpriteCache::uploadTiles failed");
    mdi.clear();
    mdi.addDrawRange(cached_chunk->base_instance, cached_chunk->instance_count);
    require(mdi.prepareIndirectDraws(cp, &staging),
            "MultiDrawIndirectRenderer::prepareIndirectDraws failed");
    SDL_EndGPUCopyPass(cp);
    staging.unmapAll();

    const SDL_GPUColorTargetInfo ct =
        rt_cached.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed");
    batch.beginTiles(mvp);
    batch.recordTileSetup(cmd, rp, sprite_mgr.getAtlasManager(),
                          sprite_mgr.getSpriteLUT(), rt_cached.format());
    mdi.drawIndirect(rp, chunk_cache.getSlabBuffer(cached_chunk->slab_index),
                     0u, static_cast<uint32_t>(mdi.getCommandCount()));
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);
  }

  // Dynamic path: TileRenderer::queueTile -> SpriteBatch::begin/prepare/record
  {
    staging.reset();
    require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
    batch.begin(mvp);
    chunk->forEachTileDiagonal([&](const Domain::Tile *tile, int lx, int ly) {
      const int tx = chunk->world_x + lx;
      const int ty = chunk->world_y + ly;
      tile_renderer.queueTile(*tile, tx, ty, 7, static_cast<float>(tx) * 32.0f,
                              static_cast<float>(ty) * 32.0f, 1.0f, ticks,
                              missing, nullptr, 1.0f);
    });
    staging.unmapAll();

    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
    batch.prepare(cp);
    SDL_EndGPUCopyPass(cp);

    const SDL_GPUColorTargetInfo ct =
        rt_dynamic.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed");
    batch.record(cmd, rp, sprite_mgr.getAtlasManager(), rt_dynamic.format());
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);
  }

  std::vector<uint8_t> px_c;
  std::vector<uint8_t> px_d;
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), rt_cached.texture(), FW, FH, px_c) &&
              Rendering::GpuReadback::downloadTextureRgba(
                  ctx.device(), rt_dynamic.texture(), FW, FH, px_d),
          "GpuReadback failed on show_as_minimap parity targets");

  size_t non_black = 0;
  size_t diffs = 0;
  for (size_t i = 0; i < px_c.size(); i += 4) {
    if (px_c[i] != 0 || px_c[i + 1] != 0 || px_c[i + 2] != 0) {
      ++non_black;
    }
    if (px_c[i] != px_d[i] || px_c[i + 1] != px_d[i + 1] ||
        px_c[i + 2] != px_d[i + 2] || px_c[i + 3] != px_d[i + 3]) {
      ++diffs;
    }
  }
  require(non_black > 500, "show_as_minimap rendered empty image");
  require(diffs == 0, "show_as_minimap cached vs dynamic parity failed, diffs=" +
                          std::to_string(diffs));
  std::cout << "[PASS] show_as_minimap cached (ChunkSpriteCache+MDI) vs dynamic (SpriteBatch) bit-exact parity\n";

  // 6. TeleportPreviewRenderer::renderMinimapPreview caching + zoom step invalidation
  {
    Rendering::MinimapRenderer mm_renderer;
    require(mm_renderer.initialize(ctx.device(), pipelines, staging),
            "MinimapRenderer::initialize failed");
    Rendering::TeleportPreviewRenderer tp_renderer(
        ctx.device(), pipelines, staging, batch, sprite_mgr, nullptr);

    auto runMinimapTp = [&](int zoom_step) {
      staging.reset();
      require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      Rendering::GpuFrameContext frame_ctx;
      frame_ctx.beginFrame(ctx.device().handle(), cmd, &staging);
      const auto tex = tp_renderer.renderMinimapPreview(
          frame_ctx, 7u, map, nullptr, mm_renderer, {20, 20, 7}, zoom_step,
          false, Core::FloorVisibilityMode::ClientVisible, 480, 352);
      frame_ctx.endFrame();
      staging.unmapAll();
      ctx.submitAndWait(cmd);
      return tex;
    };

    const auto t1 = runMinimapTp(12);
    require(t1.isValid() && t1.width_px == 480 && t1.height_px == 352 &&
                t1.uv0_x == 0.0f && t1.uv0_y == 0.0f && t1.uv1_x == 1.0f &&
                t1.uv1_y == 1.0f,
            "TeleportPreviewRenderer::renderMinimapPreview initial render failed");

    std::vector<uint8_t> tp_mm_rgba;
    auto *tp_mm_tex = reinterpret_cast<SDL_GPUTexture *>(
        static_cast<uintptr_t>(t1.texture.raw));
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), tp_mm_tex, 480u, 352u, tp_mm_rgba),
            "GpuReadback failed on TeleportPreviewRenderer minimap");
    checkPixelRgb(tp_mm_rgba, 480, 240, 176, gr, gg, gb, 1,
                  "TeleportPreviewRenderer minimap center tile alignment");

    const auto t2 = runMinimapTp(12);
    require(t2.texture == t1.texture,
            "TeleportPreviewRenderer::renderMinimapPreview must hit cache on identical key");
    const auto t3 = runMinimapTp(14);
    require(t3.isValid() && t3.width_px == 480 && t3.height_px == 352,
            "TeleportPreviewRenderer::renderMinimapPreview failed on zoom change");
    std::vector<uint8_t> tp_mm_rgba_z14;
    auto *tp_mm_tex_z14 = reinterpret_cast<SDL_GPUTexture *>(
        static_cast<uintptr_t>(t3.texture.raw));
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), tp_mm_tex_z14, 480u, 352u, tp_mm_rgba_z14),
            "GpuReadback failed on TeleportPreviewRenderer zoomed minimap");
    require(tp_mm_rgba_z14 != tp_mm_rgba,
            "TeleportPreviewRenderer::renderMinimapPreview must re-render on zoom change");

    tp_renderer.releaseGpuResources();
    mm_renderer.shutdown();
  }
  std::cout << "[PASS] TeleportPreviewRenderer Minimap target caching & zoom invalidation\n";

  chunk_cache.clear();
  batch.shutdown();
  sprite_mgr.shutdownGpu();
  staging.shutdown();
  pipelines.shutdown();
  ctx.assertZeroValidationErrors();
}

} // namespace

TME_TEST_MAIN(MinimapGlTests) {
  try {
    testMinimapRendererAndParity();
    std::cout << "All MinimapGlTests passed.\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
