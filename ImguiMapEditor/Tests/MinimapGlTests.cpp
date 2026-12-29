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
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"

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

int main() {
  try {
    testMinimapRendererAndParity();
    std::cout << "All MinimapGlTests passed.\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
