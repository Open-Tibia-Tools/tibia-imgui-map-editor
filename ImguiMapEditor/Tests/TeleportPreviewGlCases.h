#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Passes/TeleportPreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"

#include <SDL3/SDL_gpu.h>
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace TeleportPreviewGlCases {

template <typename SyntheticSourceT, typename RequireFn, typename SampleFn>
void runTeleportGamePreviewGlTests(
    TestSupport::GpuTestContext &ctx,
    MapEditor::Rendering::GpuPipelineCache &pipelines,
    MapEditor::Rendering::GpuStagingRing &staging, RequireFn &&require,
    SampleFn &&sampleTopDown) {
  using namespace MapEditor;

  auto src = std::make_shared<SyntheticSourceT>();
  src->add(10, 210, 210, 210); // light gray ground
  src->add(11, 240, 35, 35);   // bright red center tile
  src->add(12, 35, 220, 45);   // bright green streamed sprite (not preloaded initially)

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(1), "TeleportPreviewGPU: initializeAsync failed");
  require(sm.preloadSprite(10) != nullptr, "TeleportPreviewGPU: preload(10) failed");
  require(sm.preloadSprite(11) != nullptr, "TeleportPreviewGPU: preload(11) failed");
  sm.syncLUTWithAtlas();

  Domain::ItemType gray_g{}, red_g{}, green_g{};
  gray_g.server_id = 100;
  gray_g.client_id = 100;
  gray_g.group = Domain::ItemGroup::Ground;
  gray_g.flags = Domain::ItemFlag::FullTile;
  gray_g.sprite_ids = {10};

  red_g.server_id = 101;
  red_g.client_id = 101;
  red_g.group = Domain::ItemGroup::Ground;
  red_g.flags = Domain::ItemFlag::FullTile;
  red_g.sprite_ids = {11};

  green_g.server_id = 102;
  green_g.client_id = 102;
  green_g.group = Domain::ItemGroup::Ground;
  green_g.flags = Domain::ItemFlag::FullTile;
  green_g.sprite_ids = {12};

  Domain::ChunkedMap map;
  for (int y = 90; y <= 112; ++y) {
    for (int x = 90; x <= 112; ++x) {
      map.getOrCreateTile(x, y, 7)->emplaceGround(100, &gray_g);
    }
  }
  map.getTile(100, 100, 7)->emplaceGround(101, &red_g, 1, true);

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "TeleportPreviewGPU: SpriteBatch init failed");
  Rendering::TeleportPreviewRenderer tp_renderer(ctx.device(), pipelines,
                                                 staging, batch, sm, nullptr);

  Services::ViewSettings vs{};
  vs.animate_items = false;
  vs.animate_creatures = false;
  vs.map_lighting_enabled = false;
  const Rendering::AnimationTicks ticks{};

  auto runTpGame = [&]() {
    staging.reset();
    require(staging.mapBatch(true), "TeleportPreviewGPU: mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    batch.setCommandBuffer(cmd);
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    const auto tex = tp_renderer.renderGamePreview(
        frame, 1u, map, {100, 100, 7}, vs, ticks, 480, 352);
    frame.endFrame();
    batch.setCommandBuffer(nullptr);
    staging.unmapAll();
    ctx.submitAndWait(cmd);
    return tex;
  };

  auto downloadTex = [&](const Core::TeleportPreviewTexture &tex,
                         std::vector<uint8_t> &rgba) {
    auto *raw_tex = reinterpret_cast<SDL_GPUTexture *>(
        static_cast<uintptr_t>(tex.texture.raw));
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), raw_tex, static_cast<uint32_t>(tex.width_px),
                static_cast<uint32_t>(tex.height_px), rgba),
            "TeleportPreviewGPU: GpuReadback failed");
  };

  // 1. Exact 480x352 15x11 render + exact center col=7, row=5 alignment
  const auto tex1 = runTpGame();
  require(tex1.isValid() && tex1.width_px == 480 && tex1.height_px == 352 &&
              tex1.uv0_x == 0.0f && tex1.uv0_y == 0.0f &&
              tex1.uv1_x == 1.0f && tex1.uv1_y == 1.0f &&
              !tp_renderer.hadMissingSpritesOnLastGameRender() &&
              tp_renderer.getGameRenderCount() == 1u,
          "TeleportPreviewGPU: 480x352 Game preview render failed");

  std::vector<uint8_t> rgba;
  downloadTex(tex1, rgba);

  const auto center_px = sampleTopDown(rgba, 480, 352, 7 * 32 + 16, 5 * 32 + 16);
  const auto east_px = sampleTopDown(rgba, 480, 352, 8 * 32 + 16, 5 * 32 + 16);
  require(center_px[0] > 210 && center_px[1] < 60 && center_px[2] < 60,
          "TeleportPreviewGPU: center tile (col 7, row 5) must match red destination tile");
  require(east_px[0] > 180 && east_px[1] > 180 && east_px[2] > 180,
          "TeleportPreviewGPU: adjacent tile (col 8, row 5) must match gray ground");

  // 2. Cache hit when key unchanged; cache miss after invalidateForSession
  const auto tex2 = runTpGame();
  require(tex2.texture == tex1.texture &&
              tp_renderer.getGameRenderCount() == 1u,
          "TeleportPreviewGPU: identical frame must hit cache with 0 extra GPU renders");

  tp_renderer.invalidateForSession(1u);
  (void)runTpGame();
  require(tp_renderer.getGameRenderCount() == 2u,
          "TeleportPreviewGPU: invalidateForSession must force re-render");

  // 3. Async missing sprite MUST NOT freeze cache until sprite arrives
  map.getTile(100, 100, 7)->emplaceGround(102, &green_g, 1, true);
  map.markChanged();
  (void)runTpGame();
  require(tp_renderer.hadMissingSpritesOnLastGameRender() &&
              tp_renderer.getGameRenderCount() == 3u,
          "TeleportPreviewGPU: unloaded sprite must set hadMissingSpritesOnLastGameRender");

  (void)runTpGame();
  require(tp_renderer.getGameRenderCount() == 4u,
          "TeleportPreviewGPU: cache must NOT freeze while sprites are missing");

  require(sm.preloadSprite(12) != nullptr, "TeleportPreviewGPU: preload(12) failed");
  sm.syncLUTWithAtlas();
  const auto tex_green = runTpGame();
  require(!tp_renderer.hadMissingSpritesOnLastGameRender() &&
              tp_renderer.getGameRenderCount() == 5u,
          "TeleportPreviewGPU: once sprite arrives, missing flag clears");
  downloadTex(tex_green, rgba);
  const auto green_px = sampleTopDown(rgba, 480, 352, 7 * 32 + 16, 5 * 32 + 16);
  require(green_px[1] > 190 && green_px[0] < 60,
          "TeleportPreviewGPU: streamed green sprite must render cleanly on center tile");

  (void)runTpGame();
  require(tp_renderer.getGameRenderCount() == 5u,
          "TeleportPreviewGPU: cache must freeze once all sprites are loaded");

  tp_renderer.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] TeleportPreviewRenderer 15x11 Game target, center alignment, caching & async retry\n";
}

} // namespace TeleportPreviewGlCases
