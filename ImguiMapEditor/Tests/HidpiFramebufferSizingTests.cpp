#include "Core/Config.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/ItemType.h"
#include "Domain/MinimapColorTable.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Passes/TeleportPreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cmath>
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

constexpr std::array<float, 4> kTestScales = {1.0f, 1.25f, 1.5f, 2.0f};

int expectedPhys(int logical, float scale) {
  return std::max(
      1, static_cast<int>(std::lround(static_cast<double>(logical) * scale)));
}

std::vector<uint8_t> readTextureTopDown(TestSupport::GpuTestContext &ctx,
                                        SDL_GPUTexture *tex, int w, int h) {
  require(tex != nullptr, "Expected non-null SDL_GPUTexture handle");
  std::vector<uint8_t> out;
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), tex, static_cast<uint32_t>(w),
              static_cast<uint32_t>(h), out),
          "GpuReadback::downloadTextureRgba failed");
  return out;
}

std::array<uint8_t, 3> sampleRgb(const std::vector<uint8_t> &rgba, int w, int h,
                                 int x, int y) {
  const int cx = std::clamp(x, 0, w - 1);
  const int cy = std::clamp(y, 0, h - 1);
  const size_t idx = (static_cast<size_t>(cy) * static_cast<size_t>(w) +
                      static_cast<size_t>(cx)) *
                     4u;
  return {rgba[idx + 0], rgba[idx + 1], rgba[idx + 2]};
}

bool nearColor(const std::array<uint8_t, 3> &px, uint8_t r, uint8_t g,
               uint8_t b, int tol = 4) {
  return std::abs(int(px[0]) - int(r)) <= tol &&
         std::abs(int(px[1]) - int(g)) <= tol &&
         std::abs(int(px[2]) - int(b)) <= tol;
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
  uint32_t getSignature() const override { return 0x48494450u; }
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
      s.rgba_data[i * 4 + 0] = it->second.r;
      s.rgba_data[i * 4 + 1] = it->second.g;
      s.rgba_data[i * 4 + 2] = it->second.b;
      s.rgba_data[i * 4 + 3] = it->second.a;
    }
    return s;
  }

private:
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

void testGpuRenderTargetHidpi(TestSupport::GpuTestContext &ctx) {
  Rendering::GpuRenderTarget target(ctx.device().handle());
  require(!target.resize(0, 100, 100.0f, 100.0f),
          "GpuRenderTarget::resize must reject zero physical width");
  require(!target.resize(100, 100, 0.0f, 100.0f),
          "GpuRenderTarget::resize must reject zero logical width");

  constexpr int kLogW = 400;
  constexpr int kLogH = 300;
  const glm::mat4 expected_proj =
      glm::ortho(0.0f, static_cast<float>(kLogW), static_cast<float>(kLogH),
                 0.0f, -1.0f, 1.0f);

  require(target.resize(kLogW, kLogH), "2-arg GpuRenderTarget::resize failed");
  require(target.getWidth() == kLogW && target.getHeight() == kLogH,
          "2-arg GpuRenderTarget physical size mismatch");
  for (int c = 0; c < 4; ++c) {
    for (int r = 0; r < 4; ++r) {
      require(std::abs(target.getProjection()[c][r] - expected_proj[c][r]) <
                  1e-5f,
              "2-arg GpuRenderTarget logical orthographic projection mismatch");
    }
  }

  for (float scale : kTestScales) {
    const int phys_w = expectedPhys(kLogW, scale);
    const int phys_h = expectedPhys(kLogH, scale);
    require(target.resize(phys_w, phys_h, static_cast<float>(kLogW),
                          static_cast<float>(kLogH)),
            "4-arg GpuRenderTarget::resize failed");
    require(target.isValid(), "GpuRenderTarget should be valid");
    require(target.getWidth() == phys_w && target.getHeight() == phys_h,
            "GpuRenderTarget physical dims mismatch");

    const glm::mat4 &proj = target.getProjection();
    for (int c = 0; c < 4; ++c) {
      for (int r = 0; r < 4; ++r) {
        require(std::abs(proj[c][r] - expected_proj[c][r]) < 1e-5f,
                "GpuRenderTarget logical orthographic projection must remain invariant across HiDPI scales");
      }
    }
  }

  // Changing only logical dimensions with same physical dims must still update projection.
  const int p_w = target.getWidth();
  const int p_h = target.getHeight();
  require(target.resize(p_w, p_h, 200.0f, 150.0f),
          "GpuRenderTarget logical-only resize failed");
  const glm::vec4 ndc_corner =
      target.getProjection() * glm::vec4(200.0f, 150.0f, 0.0f, 1.0f);
  require(std::abs(ndc_corner.x - 1.0f) < 1e-5f &&
              std::abs(ndc_corner.y + 1.0f) < 1e-5f,
          "Logical-only GpuRenderTarget resize must update projection");

  std::cout << "[PASS] GpuRenderTarget HiDPI resize (1.0x/1.25x/1.5x/2.0x)\n";
}

void testMapRendererHidpi(TestSupport::GpuTestContext &ctx,
                          Rendering::GpuPipelineCache &pipelines,
                          Rendering::GpuStagingRing &staging) {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->add(10, 40, 140, 220); // blue ground
  src->add(11, 230, 50, 50);  // red tile at (10,10)
  src->add(12, 40, 220, 70);  // green tile at (12,10)

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(1), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 11u, 12u}) {
    require(sm.preloadSprite(id) != nullptr, "preloadSprite failed");
  }
  sm.syncLUTWithAtlas();

  Domain::ItemType blue_g, red_g, green_g;
  blue_g.server_id = 100; blue_g.client_id = 100; blue_g.group = Domain::ItemGroup::Ground; blue_g.sprite_ids = {10};
  red_g.server_id = 101; red_g.client_id = 101; red_g.group = Domain::ItemGroup::Ground; red_g.sprite_ids = {11};
  green_g.server_id = 102; green_g.client_id = 102; green_g.group = Domain::ItemGroup::Ground; green_g.sprite_ids = {12};

  Domain::ChunkedMap map;
  for (int y = 5; y <= 15; ++y) {
    for (int x = 5; x <= 15; ++x) {
      map.getOrCreateTile(x, y, 7)->emplaceGround(100, &blue_g);
    }
  }
  map.getTile(10, 10, 7)->emplaceGround(101, &red_g, 1, true);
  map.getTile(12, 10, 7)->emplaceGround(102, &green_g, 1, true);

  Rendering::MapRenderer renderer(nullptr, &sm);
  require(renderer.initialize(ctx.device(), pipelines, staging),
          "MapRenderer::initialize failed");

  Services::ViewSettings vs;
  vs.show_all_floors = false;
  vs.show_shade = false;
  vs.show_spawns = false;
  vs.show_creatures = false;
  vs.show_tooltips = false;
  vs.show_wall_outline = false;
  vs.map_lighting_enabled = false;
  vs.zoom = 1.0f;
  vs.current_floor = 7;
  renderer.setViewSettings(&vs);
  renderer.setCameraPosition(10.5f, 10.5f);
  renderer.setZoom(1.0f);
  renderer.setFloor(7);

  Rendering::RenderState state(nullptr);
  Rendering::AnimationTicks ticks{};

  constexpr int kLogW = 320;
  constexpr int kLogH = 240;

  for (float scale : kTestScales) {
    renderer.setFramebufferScale(scale, scale);

    staging.reset();
    require(staging.mapBatch(true), "MapRenderer HiDPI mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    renderer.render(frame, map, state, kLogW, kLogH, ticks);
    frame.endFrame();
    staging.unmapAll();
    ctx.submitAndWait(cmd);

    const glm::mat4 &proj = renderer.getRenderTarget().getProjection();
    require(std::abs(proj[0][0] - (2.0f / static_cast<float>(kLogW))) < 1e-5f &&
                std::abs(proj[1][1] - (-2.0f / static_cast<float>(kLogH))) <
                    1e-5f,
            "MapRenderer logical projection must stay unchanged across HiDPI "
            "scales");

    const int phys_w = expectedPhys(kLogW, scale);
    const int phys_h = expectedPhys(kLogH, scale);
    require(renderer.getRenderTarget().getWidth() == phys_w &&
                renderer.getRenderTarget().getHeight() == phys_h,
            "MapRenderer target size mismatch at scale " +
                std::to_string(scale));

    const auto rgba =
        readTextureTopDown(ctx, renderer.getTexture(), phys_w, phys_h);
    const int cx_px = static_cast<int>(std::lround(160.0 * scale));
    const int cy_px = static_cast<int>(std::lround(120.0 * scale));
    const int east_px = static_cast<int>(std::lround((160.0 + 64.0) * scale));
    const auto center_c = sampleRgb(rgba, phys_w, phys_h, cx_px, cy_px);
    const auto east_c = sampleRgb(rgba, phys_w, phys_h, east_px, cy_px);
    require(nearColor(center_c, 230, 50, 50),
            "MapRenderer center red tile shifted/misaligned at scale " +
                std::to_string(scale));
    require(nearColor(east_c, 40, 220, 70),
            "MapRenderer +2 tile green tile shifted/misaligned at scale " +
                std::to_string(scale));
  }

  state.releaseGpuResources();
  renderer.releaseGpuResources();
  sm.shutdownGpu();
  std::cout << "[PASS] MapRenderer HiDPI target sizing & logical camera parity (1.0x/1.25x/1.5x/2.0x)\n";
}

void testMinimapRendererHidpi(TestSupport::GpuTestContext &ctx,
                              Rendering::GpuPipelineCache &pipelines,
                              Rendering::GpuStagingRing &staging) {
  Domain::ItemType red_g, green_g;
  red_g.server_id = 100; red_g.group = Domain::ItemGroup::Ground; red_g.minimap_color = 180;
  green_g.server_id = 101; green_g.group = Domain::ItemGroup::Ground; green_g.minimap_color = 30;

  Domain::ChunkedMap map;
  map.getOrCreateTile(10, 10, 7)->emplaceGround(100, &red_g);
  map.getOrCreateTile(20, 10, 7)->emplaceGround(101, &green_g);

  uint8_t rr = 0, rg = 0, rb = 0, gr = 0, gg = 0, gb = 0;
  Domain::MinimapColorTable::getRGB(180, rr, rg, rb);
  Domain::MinimapColorTable::getRGB(30, gr, gg, gb);

  Rendering::MinimapRenderer mm;
  require(mm.initialize(ctx.device(), pipelines, staging),
          "MinimapRenderer::initialize failed");
  mm.setMap(&map, nullptr);
  mm.setFloor(7);
  mm.setShowAllFloors(false);
  mm.setZoomStep(8); // 1.0 tile/pixel
  mm.setViewCenter(10.0, 10.0);

  constexpr int kLogW = 200;
  constexpr int kLogH = 150;

  for (float scale : kTestScales) {
    const int phys_w = expectedPhys(kLogW, scale);
    const int phys_h = expectedPhys(kLogH, scale);

    mm.setFramebufferScale(scale, scale);
    {
      staging.reset();
      require(staging.mapBatch(true), "MinimapRenderer HiDPI mapBatch failed");
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      Rendering::GpuFrameContext frame;
      frame.beginFrame(ctx.device().handle(), cmd, &staging);
      mm.update(frame, kLogW, kLogH);
      frame.endFrame();
      staging.unmapAll();
      ctx.submitAndWait(cmd);
    }

    require(mm.getRenderTarget().getWidth() == phys_w &&
                mm.getRenderTarget().getHeight() == phys_h &&
                mm.getTexture() != nullptr,
            "MinimapRenderer::update target size mismatch at scale " +
                std::to_string(scale));

    // Logical screenToWorld & worldToScreen must remain independent of fb_scale.
    int32_t wx = 0, wy = 0;
    mm.screenToWorld(100.0, 75.0, wx, wy);
    require(wx == 10 && wy == 10,
            "MinimapRenderer::screenToWorld center must stay in logical coords");
    float sx = 0.0f, sy = 0.0f;
    mm.worldToScreen(20.5, 10.5, sx, sy);
    require(std::abs(sx - 110.5f) < 0.01f && std::abs(sy - 75.5f) < 0.01f,
            "MinimapRenderer::worldToScreen must stay in logical coords");

    std::vector<uint8_t> rgba;
    int cap_w = 0, cap_h = 0;
    require(mm.captureCleanRgba(rgba, cap_w, cap_h),
            "MinimapRenderer::captureCleanRgba failed");
    require(cap_w == phys_w && cap_h == phys_h,
            "MinimapRenderer::captureCleanRgba dimensions must match physical target");

    const auto center_c = sampleRgb(
        rgba, phys_w, phys_h,
        static_cast<int>(std::floor(100.5 * scale)),
        static_cast<int>(std::floor(75.5 * scale)));
    const auto east_c = sampleRgb(
        rgba, phys_w, phys_h,
        static_cast<int>(std::floor(110.5 * scale)),
        static_cast<int>(std::floor(75.5 * scale)));
    require(nearColor(center_c, rr, rg, rb, 2),
            "MinimapRenderer::update center color mismatch at scale " +
                std::to_string(scale));
    require(nearColor(east_c, gr, gg, gb, 2),
            "MinimapRenderer::update east color mismatch at scale " +
                std::to_string(scale));

    Rendering::GpuRenderTarget ext_target(ctx.device().handle());
    {
      staging.reset();
      require(staging.mapBatch(true),
              "MinimapRenderer::renderViewTo HiDPI mapBatch failed");
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      Rendering::GpuFrameContext frame;
      frame.beginFrame(ctx.device().handle(), cmd, &staging);
      const bool ok = mm.renderViewTo(
          frame, ext_target, kLogW, kLogH,
          Rendering::MinimapRenderer::RenderViewParams{
              .map = &map,
              .client_data = nullptr,
              .center_x = 10.0,
              .center_y = 10.0,
              .floor = 7,
              .zoom_step = 8,
              .show_all_floors = false,
              .floor_visibility_mode =
                  Core::FloorVisibilityMode::ClientVisible,
              .allow_dirty_refresh = true,
          });
      frame.endFrame();
      staging.unmapAll();
      ctx.submitAndWait(cmd);
      require(ok, "MinimapRenderer::renderViewTo failed");
    }
    require(ext_target.getWidth() == phys_w && ext_target.getHeight() == phys_h &&
                ext_target.isValid(),
            "MinimapRenderer::renderViewTo GpuRenderTarget physical dims mismatch");
  }

  mm.releaseGpuResources();
  std::cout << "[PASS] MinimapRenderer HiDPI update + renderViewTo + logical coords (1.0x/1.25x/1.5x/2.0x)\n";
}

void testIngameAndTeleportPreviewRendererHidpi(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging) {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->add(10, 190, 190, 190); // gray ground
  src->add(11, 235, 40, 40);   // red center
  src->add(12, 40, 210, 60);   // green east tile

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(1), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 11u, 12u}) {
    require(sm.preloadSprite(id) != nullptr, "preloadSprite failed");
  }
  sm.syncLUTWithAtlas();

  Domain::ItemType gray_g, red_g, green_g;
  gray_g.server_id = 100; gray_g.client_id = 100; gray_g.group = Domain::ItemGroup::Ground; gray_g.flags = Domain::ItemFlag::FullTile; gray_g.sprite_ids = {10};
  gray_g.minimap_color = 12;
  red_g.server_id = 101; red_g.client_id = 101; red_g.group = Domain::ItemGroup::Ground; red_g.flags = Domain::ItemFlag::FullTile; red_g.sprite_ids = {11};
  red_g.minimap_color = 180;
  green_g.server_id = 102; green_g.client_id = 102; green_g.group = Domain::ItemGroup::Ground; green_g.flags = Domain::ItemFlag::FullTile; green_g.sprite_ids = {12};
  green_g.minimap_color = 30;

  Domain::ChunkedMap map;
  for (int y = 90; y <= 112; ++y) {
    for (int x = 90; x <= 112; ++x) {
      map.getOrCreateTile(x, y, 7)->emplaceGround(100, &gray_g);
    }
  }
  map.getTile(100, 100, 7)->emplaceGround(101, &red_g, 1, true);
  map.getTile(101, 100, 7)->emplaceGround(102, &green_g, 1, true);

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");
  Rendering::IngamePreviewRenderer preview(ctx.device(), pipelines, staging,
                                         batch, sm, nullptr);

  Domain::GamePreviewState state;
  state.viewport = {15, 11};
  state.floor_fade = {0, 50};
  state.lighting_enabled = false;
  state.locked_pos = {100, 100, 7};
  const Services::ViewSettings clean_vs =
      Rendering::IngamePreviewRenderer::makeCleanPreviewSettings();
  const Rendering::AnimationTicks ticks{};

  constexpr int kWidgetW = 480;
  constexpr int kWidgetH = 352;

  for (float scale : kTestScales) {
    const int phys_w = expectedPhys(kWidgetW, scale);
    const int phys_h = expectedPhys(kWidgetH, scale);

    staging.reset();
    require(staging.mapBatch(true), "IngamePreview HiDPI mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    const auto crop = preview.renderGamePreviewToOwnedTarget(
        frame, map, state, clean_vs, kWidgetW, kWidgetH, ticks, false,
        std::nullopt, scale, scale);
    frame.endFrame();
    staging.unmapAll();
    ctx.submitAndWait(cmd);

    require(crop.uv0_x == 0.0f && crop.uv0_y == 0.0f &&
                crop.uv1_x == 1.0f && crop.uv1_y == 1.0f,
            "IngamePreviewRenderer owned-target top-down UVs must stay [0..1]");
    const Core::TextureHandle owned_handle = preview.getOwnedTextureHandle();
    require(owned_handle.isValid(),
            "IngamePreviewRenderer owned texture handle invalid at scale " +
                std::to_string(scale));
    auto *owned_tex = reinterpret_cast<SDL_GPUTexture *>(
        static_cast<uintptr_t>(owned_handle.raw));
    const auto rgba = readTextureTopDown(ctx, owned_tex, phys_w, phys_h);
    const auto center_c = sampleRgb(
        rgba, phys_w, phys_h,
        static_cast<int>(std::lround((7.5 * 32.0) * scale)),
        static_cast<int>(std::lround((5.5 * 32.0) * scale)));
    const auto east_c = sampleRgb(
        rgba, phys_w, phys_h,
        static_cast<int>(std::lround((8.5 * 32.0) * scale)),
        static_cast<int>(std::lround((5.5 * 32.0) * scale)));
    require(nearColor(center_c, 235, 40, 40),
            "IngamePreviewRenderer center tile color mismatch at scale " +
                std::to_string(scale));
    require(nearColor(east_c, 40, 210, 60),
            "IngamePreviewRenderer east tile color mismatch at scale " +
                std::to_string(scale));
  }

  // Verify TeleportPreviewRenderer at HiDPI-scaled pixel sizes
  Rendering::MinimapRenderer mm;
  require(mm.initialize(ctx.device(), pipelines, staging),
          "MinimapRenderer::initialize failed");
  Rendering::TeleportPreviewRenderer tp(ctx.device(), pipelines, staging, batch,
                                      sm, nullptr);
  for (float scale : {1.0f, 1.5f}) {
    const int tp_w = expectedPhys(kWidgetW, scale);
    const int tp_h = expectedPhys(kWidgetH, scale);
    staging.reset();
    require(staging.mapBatch(true), "TeleportPreview HiDPI mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    const auto gt = tp.renderGamePreview(frame, 1u, map, {100, 100, 7},
                                         clean_vs, ticks, tp_w, tp_h);
    const auto mt = tp.renderMinimapPreview(
        frame, 1u, map, nullptr, mm, {100, 100, 7}, 12, false,
        Core::FloorVisibilityMode::ClientVisible, tp_w, tp_h);
    frame.endFrame();
    staging.unmapAll();
    ctx.submitAndWait(cmd);

    require(gt.isValid() && gt.width_px == tp_w && gt.height_px == tp_h,
            "TeleportPreviewRenderer::renderGamePreview HiDPI size mismatch");
    require(mt.isValid() && mt.width_px == tp_w && mt.height_px == tp_h,
            "TeleportPreviewRenderer::renderMinimapPreview HiDPI size mismatch");
  }

  tp.releaseGpuResources();
  mm.releaseGpuResources();
  preview.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] IngamePreviewRenderer & TeleportPreviewRenderer HiDPI sizing (1.0x/1.25x/1.5x/2.0x)\n";
}

} // namespace

TME_TEST_MAIN(HidpiFramebufferSizingTests) {
  try {
    TestSupport::GpuTestContext ctx(true);
    const std::filesystem::path shader_dir =
        Services::StoragePaths{}.findBundledShadersDir();
    Rendering::GpuPipelineCache pipelines;
    require(pipelines.initialize(ctx.device().handle(), shader_dir),
            "GpuPipelineCache::initialize failed");
    Rendering::GpuStagingRing staging;
    require(staging.initialize(ctx.device().handle()),
            "GpuStagingRing::initialize failed");

    testGpuRenderTargetHidpi(ctx);
    testMapRendererHidpi(ctx, pipelines, staging);
    testMinimapRendererHidpi(ctx, pipelines, staging);
    testIngameAndTeleportPreviewRendererHidpi(ctx, pipelines, staging);

    staging.shutdown();
    pipelines.shutdown();
    ctx.assertZeroValidationErrors();
    std::cout << "ALL HidpiFramebufferSizingTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
