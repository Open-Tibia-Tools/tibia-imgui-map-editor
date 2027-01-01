#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/LightTypes.h"
#include "Domain/MapInstance.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Light/LightCache.h"
#include "Rendering/Light/LightColorPalette.h"
#include "Rendering/Light/LightManager.h"
#include "Rendering/Light/LightOverlay.h"
#include "Rendering/Light/LightTexture.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Tests/GpuTestContext.h"
#include "Tests/TestBrushModeHelper.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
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

std::unique_ptr<Domain::Item> makeItem(const Domain::ItemType &type) {
  auto it = std::make_unique<Domain::Item>(type.server_id);
  it->setType(&type);
  return it;
}

std::array<uint8_t, 3> sampleTopDown(const std::vector<uint8_t> &rgba, int w,
                                     int h, int px, int py) {
  require(px >= 0 && px < w && py >= 0 && py < h,
          "sampleTopDown coordinates out of bounds");
  const size_t idx =
      (static_cast<size_t>(py) * static_cast<size_t>(w) +
       static_cast<size_t>(px)) *
      4u;
  return {rgba[idx + 0], rgba[idx + 1], rgba[idx + 2]};
}

void testLightTextureAndOverlaySubRect(TestSupport::GpuTestContext &ctx,
                                       Rendering::GpuPipelineCache &pipelines,
                                       Rendering::GpuStagingRing &staging) {
  Rendering::LightTexture tex;
  require(tex.initialize(ctx.device()), "LightTexture::initialize failed");

  Rendering::LightOverlay overlay;
  require(overlay.initialize(ctx.device(), pipelines),
          "LightOverlay::initialize failed");

  constexpr int kLightW = 32;
  constexpr int kLightH = 32;
  std::vector<uint8_t> pixels(static_cast<size_t>(kLightW) * kLightH * 4u, 0u);
  for (size_t i = 0; i < static_cast<size_t>(kLightW) * kLightH; ++i) {
    pixels[i * 4 + 0] = 80u;
    pixels[i * 4 + 1] = 120u;
    pixels[i * 4 + 2] = 200u;
    pixels[i * 4 + 3] = 255u;
  }

  std::vector<uint8_t> subrect(8u * 8u * 4u, 0u);
  for (size_t i = 0; i < 64u; ++i) {
    subrect[i * 4 + 0] = 240u;
    subrect[i * 4 + 1] = 200u;
    subrect[i * 4 + 2] = 40u;
    subrect[i * 4 + 3] = 255u;
  }

  constexpr int kTargetW = 128;
  constexpr int kTargetH = 128;
  Rendering::GpuRenderTarget target(ctx.device().handle());
  target.setClearColorHint(1.0f, 1.0f, 1.0f, 1.0f);
  require(target.resize(kTargetW, kTargetH),
          "GpuRenderTarget::resize failed");

  staging.reset();
  require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");

  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  require(copy_pass != nullptr, "SDL_BeginGPUCopyPass failed");
  require(tex.upload(copy_pass, staging, pixels, kLightW, kLightH),
          "LightTexture::upload failed");
  const glm::vec2 uv_scale = tex.getUvScale();
  require(tex.getWidth() == kLightW && tex.getHeight() == kLightH &&
              uv_scale.x > 0.0f &&
              uv_scale.x <= static_cast<float>(kLightW) / 256.0f + 1e-5f &&
              uv_scale.y > 0.0f &&
              uv_scale.y <= static_cast<float>(kLightH) / 256.0f + 1e-5f,
          "LightTexture must allocate 256-aligned monotonic storage");
  require(tex.uploadSubRect(copy_pass, staging, subrect.data(), 16, 16, 8, 8),
          "LightTexture::uploadSubRect failed");
  SDL_EndGPUCopyPass(copy_pass);
  staging.unmapAll();

  const SDL_GPUColorTargetInfo ct =
      target.makeClearColorTargetInfo(1.0f, 1.0f, 1.0f, 1.0f, true);
  SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
  require(rp != nullptr, "SDL_BeginGPURenderPass failed");
  overlay.applyWithMvp(cmd, rp, tex.handle(), target.format(),
                       glm::ortho(0.0f, 1.0f, 1.0f, 0.0f, -1.0f, 1.0f),
                       tex.getUvScale(), tex.getUvMin(), tex.getUvMax());
  SDL_EndGPURenderPass(rp);
  ctx.submitAndWait(cmd);

  std::vector<uint8_t> rgba;
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), target.texture(), kTargetW, kTargetH, rgba),
          "GpuReadback failed for LightOverlay");

  const auto p_base = sampleTopDown(rgba, kTargetW, kTargetH, 16, 16);
  const auto p_sub = sampleTopDown(rgba, kTargetW, kTargetH, 80, 80);
  require(std::abs(int(p_base[0]) - 80) <= 2 &&
              std::abs(int(p_base[1]) - 120) <= 2 &&
              std::abs(int(p_base[2]) - 200) <= 2,
          "LightOverlay multiply over white mismatch on base region");
  require(std::abs(int(p_sub[0]) - 240) <= 2 &&
              std::abs(int(p_sub[1]) - 200) <= 2 &&
              std::abs(int(p_sub[2]) - 40) <= 2,
          "LightTexture::uploadSubRect multiply mismatch on dirty sub-rect");

  overlay.shutdown();
  tex.shutdown();
  std::cout << "[PASS] LightTexture 256-aligned storage, uploadSubRect & LightOverlay multiply\n";
}

void testLighting10PercentAccuracySubRectZoomAndLru(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging) {
  Rendering::LightCache lru;
  for (int i = 0; i < 2500; ++i) {
    auto *g = lru.getOrCreateGrid(i & 63, i >> 6, 7);
    g->is_valid = true;
    g->pixels.fill(0xFF112233u);
  }
  require(lru.size() == 2500u && lru.getGrid(0, 0, 7) != nullptr,
          "LightCache LRU failed below 8192 limit");
  std::cout << "[PASS] LightCache O(1) LRU retains 2500+ warm chunks\n";

  Domain::ItemType gwhite, torch;
  gwhite.server_id = 101;
  gwhite.client_id = 101;
  gwhite.group = Domain::ItemGroup::Ground;
  torch.server_id = 205;
  torch.client_id = 205;
  torch.light_level = 8;
  torch.light_color = 206;

  Domain::ChunkedMap map;
  for (int y = 0; y < 96; ++y) {
    for (int x = 0; x < 96; ++x) {
      map.getOrCreateTile(x, y, 7)->emplaceGround(101, &gwhite);
    }
  }
  auto *torch_tile = map.getOrCreateTile(31, 31, 7);
  torch_tile->addItem(makeItem(torch));

  constexpr int VW = 1920;
  constexpr int VH = 1080;
  Rendering::GpuRenderTarget target(ctx.device().handle());
  target.setClearColorHint(1.0f, 1.0f, 1.0f, 1.0f);
  require(target.resize(VW, VH),
          "GpuRenderTarget::resize(1920x1080) failed");

  Services::ClientDataService cd;
  Rendering::LightManager lm(&cd);
  require(lm.initialize(ctx.device(), pipelines),
          "LightManager::initialize failed");
  lm.setConfig(false);

  Domain::LightConfig cfg{};
  cfg.enabled = true;
  cfg.ambient_level = 96;
  cfg.ambient_color = 215;

  auto renderAt = [&](float cx, float cy, float zoom, int current_floor,
                      int start_floor, int end_floor) {
    staging.reset();
    require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
    require(copy_pass != nullptr, "SDL_BeginGPUCopyPass failed");
    lm.prepare(map, VW, VH, cx, cy, zoom, current_floor, start_floor,
               end_floor, cfg, copy_pass, staging);
    SDL_EndGPUCopyPass(copy_pass);
    staging.unmapAll();

    const SDL_GPUColorTargetInfo ct =
        target.makeClearColorTargetInfo(1.0f, 1.0f, 1.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed");
    lm.record(cmd, rp, target.format(), VW, VH, cx, cy, zoom);
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);

    std::vector<uint8_t> rgba;
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), target.texture(), VW, VH, rgba),
            "GpuReadback failed for LightManager");
    return rgba;
  };

  auto sample = [&](const std::vector<uint8_t> &img, int tx, int ty, float cx,
                    float cy, float zoom) {
    const int sx =
        static_cast<int>((tx * 32.0f + 16.0f - cx * 32.0f) * zoom + VW * 0.5f);
    const int sy =
        static_cast<int>((ty * 32.0f + 16.0f - cy * 32.0f) * zoom + VH * 0.5f);
    return sampleTopDown(img, VW, VH, sx, sy);
  };

  const auto lit10 = renderAt(48.0f, 48.0f, 0.10f, 7, 7, 7);
  const auto p_spill = sample(lit10, 33, 31, 48.0f, 48.0f, 0.10f);
  const auto p_amb = sample(lit10, 80, 80, 48.0f, 48.0f, 0.10f);
  float ar = 0.0f, ag = 0.0f, ab = 0.0f;
  Rendering::LightColorPalette::from8bitFloat(215, ar, ag, ab);
  const int exp_amb_r = static_cast<int>(ar * (96.0f / 255.0f) * 255.0f);
  require(std::abs(int(p_amb[0]) - exp_amb_r) <= 1,
          "Ambient light mismatch at 10% zoom: got r=" +
              std::to_string(p_amb[0]) + " exp=" + std::to_string(exp_amb_r));
  require(p_spill[0] > p_amb[0] + 40,
          "Torch neighbor chunk spilling missing at 10% zoom: spill=(" +
              std::to_string(p_spill[0]) + "," + std::to_string(p_spill[1]) +
              "," + std::to_string(p_spill[2]) + ") amb=(" +
              std::to_string(p_amb[0]) + "," + std::to_string(p_amb[1]) + "," +
              std::to_string(p_amb[2]) + ")");

  (void)renderAt(60.0f, 48.0f, 0.10f, 7, 7, 7);
  (void)renderAt(120.0f, 48.0f, 0.10f, 7, 7, 7);
  const auto lit50 = renderAt(48.0f, 48.0f, 0.50f, 7, 7, 7);
  require(sample(lit50, 33, 31, 48.0f, 48.0f, 0.50f)[0] > exp_amb_r + 40,
          "Lighting lost on zoom 10%->50%");

  (void)renderAt(48.0f, 48.0f, 0.10f, 7, 7, 7);
  torch_tile->removeItem(0);
  lm.invalidateTile(31, 31);
  const auto after_remove = renderAt(48.0f, 48.0f, 0.10f, 7, 7, 7);
  require(std::abs(int(sample(after_remove, 33, 31, 48.0f, 48.0f, 0.10f)[0]) -
                   exp_amb_r) <= 1,
          "Dirty sub-rect light update failed after removing torch");

  cfg.ambient_level = 200;
  const auto bright = renderAt(48.0f, 48.0f, 0.10f, 7, 7, 7);
  require(sample(bright, 80, 80, 48.0f, 48.0f, 0.10f)[0] > exp_amb_r + 50,
          "Ambient toggle did not update");

  // Multi-floor OTClient resetShade occlusion check:
  // Torch at (35,35,6) has offset=1 -> dest (34,34).
  // Floor-5 tile (36,36,5) has offset=2 -> dest (34,34).
  // Leaving (36,36,5) empty creates an opening letting floor-6 torch shine through,
  // while opaque floor-5 tile (37,36,5) at dest (35,34) blocks the torch via resetShade.
  for (int y = 0; y < 96; ++y) {
    for (int x = 0; x < 96; ++x) {
      if (x != 36 || y != 36) {
        map.getOrCreateTile(x, y, 5)->emplaceGround(101, &gwhite);
      }
    }
  }
  map.getOrCreateTile(35, 35, 6)->addItem(makeItem(torch));
  lm.setConfig(true);
  cfg.ambient_level = 96;
  cfg.ambient_color = 215;
  lm.invalidateAll();

  const auto lit_mf = renderAt(48.0f, 48.0f, 0.10f, 5, 6, 5);
  const auto p_open = sample(lit_mf, 34, 34, 48.0f, 48.0f, 0.10f);
  const auto p_occluded = sample(lit_mf, 35, 34, 48.0f, 48.0f, 0.10f);
  require(p_open[0] > exp_amb_r + 60,
          "Uncovered opening at (36,36,5) -> dest (34,34) should receive floor-6 torch light");
  require(std::abs(int(p_occluded[0]) - exp_amb_r) <= 1 &&
              std::abs(int(p_occluded[2]) -
                       static_cast<int>(ab * (96.0f / 255.0f) * 255.0f)) <= 1,
          "Opaque roof tile at (37,36,5) -> dest (35,34) must block floor-6 torch via resetShade");

  map.getOrCreateTile(36, 36, 5)->emplaceGround(101, &gwhite);
  lm.invalidateTile(36, 36);
  const auto lit_mf_covered = renderAt(48.0f, 48.0f, 0.10f, 5, 6, 5);
  const auto p_covered = sample(lit_mf_covered, 34, 34, 48.0f, 48.0f, 0.10f);
  require(std::abs(int(p_covered[0]) - exp_amb_r) <= 1,
          "Covered roof tile at (36,36,5) must occlude floor-6 torch underneath");

  // Upper-floor non-bleed check: viewing floor 7 with end_floor=7 must NOT gather floor-6 torch
  lm.invalidateAll();
  const auto no_bleed = renderAt(35.0f, 35.0f, 1.0f, 7, 7, 7);
  const auto p_no_bleed = sample(no_bleed, 34, 34, 35.0f, 35.0f, 1.0f);
  require(std::abs(int(p_no_bleed[0]) - exp_amb_r) <= 1,
          "Floor-6 torch must NOT bleed when end_floor=7");

  lm.shutdown();
  std::cout << "[PASS] 10% zoom lighting accuracy, multi-floor resetShade occlusion, overscan pan & sub-rect edit\n";
}

void testBrushesPreciseBatchedStrokeAndUndoRedo() {
  auto map_ptr = std::make_unique<Domain::ChunkedMap>();
  auto *map = map_ptr.get();
  Domain::MapInstance doc(std::move(map_ptr));
  Brushes::BrushRegistry registry;
  Services::BrushSettingsService bs;
  bs.setBrushShape(Services::BrushShape::Square);
  bs.setExactBrushSize(false);
  bs.setStandardSize(1);
  Brushes::BrushController ctrl;
  ctrl.setBrushRegistry(&registry);
  ctrl.setBrushSettingsService(&bs);
  ctrl.initialize(map, &doc.getHistoryManager(), nullptr);

  int notify_calls = 0;
  ctrl.setTilesMutatedCallback(
      [&](const std::vector<Domain::Position> &) { ++notify_calls; });

  auto ground = std::make_unique<Brushes::GroundBrush>("TestGround", 100, registry);
  ground->addGroundItem(100, 100);
  auto *ground_ptr = ground.get();
  registry.addBrush(std::move(ground));
  auto wall = std::make_unique<Brushes::WallBrush>("TestWall", 200, registry);
  auto *wall_ptr = wall.get();
  registry.addBrush(std::move(wall));

  ::TestHarness::setTestBrush(ctrl, registry.getOrCreateRAWBrush(100));
  require(ctrl.usesPreciseMutationNotifications(), "RAW");
  ::TestHarness::setTestBrush(ctrl, ctrl.getEraserBrush());
  require(ctrl.usesPreciseMutationNotifications(), "Eraser");
  ::TestHarness::setTestBrush(ctrl, ctrl.getPZBrush());
  require(ctrl.usesPreciseMutationNotifications(), "Flag");
  ::TestHarness::setTestBrush(ctrl, ctrl.getNormalDoorBrush());
  require(ctrl.usesPreciseMutationNotifications(), "Door");
  ::TestHarness::setTestBrush(ctrl, ctrl.getSpawnBrush());
  require(ctrl.usesPreciseMutationNotifications(), "Spawn");
  ::TestHarness::setTestBrush(ctrl, ctrl.getHouseBrush());
  require(ctrl.usesPreciseMutationNotifications(), "House");
  ::TestHarness::setTestBrush(ctrl, wall_ptr);
  require(ctrl.usesPreciseMutationNotifications(), "Wall");
  ::TestHarness::setTestBrush(ctrl, ground_ptr);
  require(ctrl.usesPreciseMutationNotifications(), "Ground");

  notify_calls = 0;
  ctrl.beginStroke(0, false);
  ctrl.continueStroke(Domain::Position(10, 10, 7));
  ctrl.continueStroke(Domain::Position(20, 20, 7));
  ctrl.endStroke();
  require(notify_calls == 2,
          "Ground Bresenham stroke did not batch (got " +
              std::to_string(notify_calls) + ")");

  int modified_cb = 0;
  int tile_cb = 0;
  doc.setOnModifiedCallback([&](bool) { ++modified_cb; });
  doc.setOnTilesMutatedCallback(
      [&](std::span<const Domain::Position> p) {
        if (!p.empty()) {
          ++tile_cb;
        }
      });
  require(!doc.undo().empty() && tile_cb == 1 && modified_cb == 0 &&
              !doc.isModified(),
          "Undo invalidation failed");
  require(!doc.redo().empty() && tile_cb == 2 && modified_cb == 1 &&
              doc.isModified(),
          "Redo invalidation failed");
  std::cout << "[PASS] All brushes precise notifications, batched Ground stroke & Undo/Redo\n";
}

} // namespace

TME_TEST_MAIN(LargeViewportLightStrokeTests) {
  try {
    TestSupport::GpuTestContext ctx(true);
    Rendering::GpuPipelineCache pipelines;
    const auto shader_dir = Services::StoragePaths{}.findBundledShadersDir();
    require(pipelines.initialize(ctx.device().handle(), shader_dir),
            "GpuPipelineCache::initialize failed");
    Rendering::GpuStagingRing staging;
    require(staging.initialize(ctx.device().handle()),
            "GpuStagingRing::initialize failed");

    testLightTextureAndOverlaySubRect(ctx, pipelines, staging);
    testLighting10PercentAccuracySubRectZoomAndLru(ctx, pipelines, staging);
    testBrushesPreciseBatchedStrokeAndUndoRedo();

    staging.shutdown();
    pipelines.shutdown();
    ctx.assertZeroValidationErrors();
    std::cout << "ALL LargeViewportLightStrokeTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
