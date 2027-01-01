#include "Tests/CreaturePreviewGlCases.h"
#include "Tests/OverlayGlTestHelpers.h"
#include "Tests/PreviewOverlayGlCases.h"

#include "Rendering/Selection/UnifiedSilhouetteMask.h"
#include "Rendering/Overlays/OverlayAtlasBatch.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <array>
#include <cstdint>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace MapEditor;
using OverlayGlTests::GpuHarness;
using OverlayGlTests::OffscreenTarget;
using OverlayGlTests::SolidSpriteSource;
using OverlayGlTests::sampleTopDownRgba;

void require(bool cond, std::string_view msg) {
  OverlayGlTests::requireCheck(cond, msg);
}

void testSilhouetteOverlayRenderer(GpuHarness &gpu) {
  OffscreenTarget target(gpu.device(), 64, 64);
  target.clear(gpu.ctx, 0.0f, 0.0f, 0.0f, 0.0f);

  // Build 64x64 packed R8 mask:
  //   [16..47, 16..47] VISIBLE, outer ring has edge bits.
  //   [28..35, 28..35] OCCLUDED (0x02) -> must remain strictly alpha==0!
  std::vector<uint8_t> mask(64u * 64u, 0u);
  for (int y = 16; y <= 47; ++y) {
    for (int x = 16; x <= 47; ++x) {
      if (x >= 28 && x <= 35 && y >= 28 && y <= 35) {
        mask[y * 64 + x] = Rendering::UnifiedMaskData::kBitOccluded;
      } else {
        uint8_t b = Rendering::UnifiedMaskData::kBitVisible;
        if (y == 16) b |= Rendering::UnifiedMaskData::kBitEdgeTop;
        if (y == 47) b |= Rendering::UnifiedMaskData::kBitEdgeBot;
        if (x == 16) b |= Rendering::UnifiedMaskData::kBitEdgeLeft;
        if (x == 47) b |= Rendering::UnifiedMaskData::kBitEdgeRight;
        mask[y * 64 + x] = b;
      }
    }
  }

  Rendering::SilhouetteOverlayRenderer renderer;
  require(renderer.initialize(gpu.device(), gpu.pipelines),
          "SilhouetteOverlayRenderer::initialize failed");

  Rendering::SilhouetteMaskTexture maskTex;

  Rendering::SilhouetteDrawParams dp;
  dp.quad_screen_px = {0.0f, 0.0f, 64.0f, 64.0f};
  dp.display_pos_px = {0.0f, 0.0f};
  dp.display_size_px = {64.0f, 64.0f};
  dp.fb_scale = {1.0f, 1.0f};
  dp.fb_size_px = {64, 64};
  dp.scissor_screen_px = {0, 0, 64, 64};
  dp.mask_origin_screen_px = {0.0f, 0.0f};
  dp.mask_world_min_px = {0.0f, 0.0f};
  dp.wash_color = {0.0f, 1.0f, 1.0f, 0.25f};
  dp.hatch_color = {0.0f, 1.0f, 1.0f, 0.5f};
  dp.halo_color = {0.0f, 0.0f, 0.0f, 0.85f};
  dp.core_color = {0.0f, 1.0f, 1.0f, 1.0f};
  dp.halo_width_px = 3.0f;
  dp.core_width_px = 1.5f;

  gpu.runSingleFrame([&](Rendering::GpuFrameContext &frame,
                         SDL_GPUCommandBuffer *cmd) {
    require(maskTex.uploadMask(frame, 64, 64, mask.data(), 1u),
            "SilhouetteMaskTexture::uploadMask failed");
    require(maskTex.hasMask() && maskTex.width() == 64 &&
                maskTex.height() == 64 && maskTex.revision() == 1u,
            "SilhouetteMaskTexture metadata mismatch after upload");

    // Re-uploading the same revision must be a clean no-op.
    require(maskTex.uploadMask(frame, 64, 64, mask.data(), 1u),
            "SilhouetteMaskTexture cached revision check failed");
    require(frame.flushPendingOverlayUploads(),
            "flushPendingOverlayUploads failed");
    gpu.staging.unmapAll();

    const SDL_GPUColorTargetInfo ct = target.target.makeLoadColorTargetInfo();
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed");
    renderer.draw(cmd, rp, target.target.format(), maskTex, dp);
    SDL_EndGPURenderPass(rp);
  });

  const auto px = target.readRgba();
  auto alphaAt = [&](int x, int y_top) {
    return sampleTopDownRgba(px, 64, 64, x, y_top)[3];
  };
  require(alphaAt(32, 32) == 0u,
          "Occluded pixel must remain completely transparent");
  require(alphaAt(22, 22) > 0u, "Visible pixel must receive wash/hatch");
  require(alphaAt(16, 32) > 200u,
          "Shoreline edge pixel must receive outline core");

  // Verify Porter-Duff source-over preserves opaque target alpha == 255.
  target.clear(gpu.ctx, 0.1f, 0.2f, 0.3f, 1.0f);
  gpu.runSingleFrame([&](Rendering::GpuFrameContext &, SDL_GPUCommandBuffer *cmd) {
    const SDL_GPUColorTargetInfo ct = target.target.makeLoadColorTargetInfo();
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed (opaque)");
    renderer.draw(cmd, rp, target.target.format(), maskTex, dp);
    SDL_EndGPURenderPass(rp);
  });

  const auto pxOpaque = target.readRgba();
  auto opaqueAlphaAt = [&](int x, int y_top) {
    return sampleTopDownRgba(pxOpaque, 64, 64, x, y_top)[3];
  };
  require(opaqueAlphaAt(22, 22) == 255u && opaqueAlphaAt(16, 32) == 255u,
          "Porter-Duff blend must preserve opaque target alpha == 255");

  maskTex.shutdown();
  renderer.shutdown();
  std::cout << "[PASS] SilhouetteMaskTexture + SilhouetteOverlayRenderer (occlusion, core, opaque alpha)\n";
}

void testOverlayAtlasBatch(GpuHarness &gpu) {
  auto src = std::make_shared<SolidSpriteSource>();
  src->add(10, 40, 200, 60);
  src->add(11, 220, 60, 40);

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&gpu.device());
  require(sm.initializeAsync(1), "SpriteManager::initializeAsync failed");
  const auto *r1 = sm.preloadSprite(10);
  const auto *r2 = sm.preloadSprite(11);
  sm.syncLUTWithAtlas();
  require(r1 && r2, "preloadSprite failed");

  OffscreenTarget target(gpu.device(), 64, 32);

  Rendering::OverlayAtlasBatch batch;
  require(batch.initialize(gpu.device(), gpu.pipelines, &gpu.staging),
          "OverlayAtlasBatch::initialize failed");

  std::array<Rendering::SpriteInstance, 2> inst{};
  inst[0].x = 0;
  inst[0].y = 0;
  inst[0].w = 32;
  inst[0].h = 32;
  inst[0].u_min = r1->u_min;
  inst[0].v_min = r1->v_min;
  inst[0].u_max = r1->u_max;
  inst[0].v_max = r1->v_max;
  inst[0].r = inst[0].g = inst[0].b = inst[0].a = 1.0f;
  inst[0].atlas_layer = static_cast<float>(r1->atlas_index);

  inst[1].x = 32;
  inst[1].y = 0;
  inst[1].w = 32;
  inst[1].h = 32;
  inst[1].u_min = r2->u_min;
  inst[1].v_min = r2->v_min;
  inst[1].u_max = r2->u_max;
  inst[1].v_max = r2->v_max;
  inst[1].r = inst[1].g = inst[1].b = inst[1].a = 1.0f;
  inst[1].atlas_layer = static_cast<float>(r2->atlas_index);

  const glm::mat4 mvp = glm::ortho(0.0f, 64.0f, 32.0f, 0.0f, -1.0f, 1.0f);

  // 1. Upload via GpuFrameContext deferred upload -> flush -> RenderPass draw both
  gpu.runSingleFrame([&](Rendering::GpuFrameContext &frame,
                         SDL_GPUCommandBuffer *cmd) {
    require(batch.prepare(frame, inst), "OverlayAtlasBatch::prepare failed");
    require(frame.flushPendingOverlayUploads(),
            "flushPendingOverlayUploads failed");
    gpu.staging.unmapAll();

    const SDL_GPUColorTargetInfo ct =
        target.target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed");
    batch.record(cmd, rp, target.target.format(),
                 sm.getAtlasManager().getTexture(), mvp, {0, 0, 64, 32}, {0, 0},
                 {1, 1}, {64, 32}, 0u, batch.getInstanceCount());
    SDL_EndGPURenderPass(rp);
  });

  const auto px = target.readRgba();
  const auto pxLeft = sampleTopDownRgba(px, 64, 32, 16, 16);
  const auto pxRight = sampleTopDownRgba(px, 64, 32, 48, 16);
  require(pxLeft[1] > 180u && pxRight[0] > 180u,
          "OverlayAtlasBatch must render both atlas sprites in 1 draw call");

  // 2. Verify record(first_instance > 0) offset binding
  gpu.runSingleFrame([&](Rendering::GpuFrameContext &, SDL_GPUCommandBuffer *cmd) {
    const SDL_GPUColorTargetInfo ct =
        target.target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed (slice 1)");
    batch.record(cmd, rp, target.target.format(),
                 sm.getAtlasManager().getTexture(), mvp, {0, 0, 64, 32}, {0, 0},
                 {1, 1}, {64, 32}, 1u, 1u);
    SDL_EndGPURenderPass(rp);
  });
  const auto pxSlice1 = target.readRgba();
  require(sampleTopDownRgba(pxSlice1, 64, 32, 16, 16)[0] < 10u &&
              sampleTopDownRgba(pxSlice1, 64, 32, 16, 16)[1] < 10u &&
              sampleTopDownRgba(pxSlice1, 64, 32, 48, 16)[0] > 180u,
          "record(1, 1) must render only inst[1] at (32, 0)");

  // 3. Reset back to first_instance == 0
  gpu.runSingleFrame([&](Rendering::GpuFrameContext &, SDL_GPUCommandBuffer *cmd) {
    const SDL_GPUColorTargetInfo ct =
        target.target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed (slice 0)");
    batch.record(cmd, rp, target.target.format(),
                 sm.getAtlasManager().getTexture(), mvp, {0, 0, 64, 32}, {0, 0},
                 {1, 1}, {64, 32}, 0u, 1u);
    SDL_EndGPURenderPass(rp);
  });
  const auto pxSlice0 = target.readRgba();
  require(sampleTopDownRgba(pxSlice0, 64, 32, 16, 16)[1] > 180u &&
              sampleTopDownRgba(pxSlice0, 64, 32, 48, 16)[0] < 10u &&
              sampleTopDownRgba(pxSlice0, 64, 32, 48, 16)[1] < 10u,
          "record(0, 1) after non-zero slice must reset offset to 0 and render only inst[0]");

  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] OverlayAtlasBatch deferred prepare & first_instance slice offset\n";
}

} // namespace

TME_TEST_MAIN(SilhouetteOverlayGlTests) {
  try {
    GpuHarness gpu;
    testSilhouetteOverlayRenderer(gpu);
    testOverlayAtlasBatch(gpu);
    CreaturePreviewGlCases::runAll(gpu);
    PreviewOverlayGlCases::runAll(gpu);
    gpu.assertZeroValidationErrors();
    std::cout << "SilhouetteOverlayGlTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SilhouetteOverlayGlTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
