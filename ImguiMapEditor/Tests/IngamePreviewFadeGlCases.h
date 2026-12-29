#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewPathfinder.h"
#include "Services/GamePreview/PreviewPlayerSimulator.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"

#include <SDL3/SDL_gpu.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace IngamePreviewFadeCases {

template <typename RequireFn>
void runGpuRenderTargetResizeGuards(TestSupport::GpuTestContext &ctx,
                                    RequireFn &&require) {
  MapEditor::Rendering::GpuRenderTarget target(ctx.device().handle());

  require(!target.resize(0, 0), "0x0 resize must fail cleanly");
  require(!target.resize(0, 64), "0x64 resize must fail cleanly");
  require(!target.resize(64, 0), "64x0 resize must fail cleanly");
  require(!target.resize(64, 64, 0.0f, 64.0f),
          "0 logical width resize must fail cleanly");
  require(!target.isValid(), "Target must remain invalid after failed resizes");

  require(target.resize(96, 96), "Target initial resize(96, 96) failed");
  require(target.isValid() && target.getWidth() == 96 && target.getHeight() == 96,
          "Target dimensions mismatch after 96x96 resize");

  const glm::vec4 tl = target.getProjection() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
  const glm::vec4 br = target.getProjection() * glm::vec4(96.0f, 96.0f, 0.0f, 1.0f);
  require(std::abs(tl.x + 1.0f) < 1e-5f && std::abs(tl.y - 1.0f) < 1e-5f &&
              std::abs(br.x - 1.0f) < 1e-5f && std::abs(br.y + 1.0f) < 1e-5f,
          "GpuRenderTarget top-down ortho projection mismatch");

  require(target.resize(128, 128), "Target resize(128, 128) failed");
  require(target.isValid() && target.getWidth() == 128 && target.getHeight() == 128,
          "Target dimensions mismatch after 128x128 resize");

  target.reset();
  require(!target.isValid(), "Target must be invalid after reset()");
  std::cout << "[PASS] GpuRenderTarget resize guards, ortho projection & reset\n";
}

template <typename SpriteSourceT, typename RequireFn, typename ReadTargetFn,
          typename SampleTopDownFn, typename CountDiffsFn>
void runFadeAlphaAndOverlayIsolation(
    TestSupport::GpuTestContext &ctx,
    MapEditor::Rendering::GpuPipelineCache &pipelines,
    MapEditor::Rendering::GpuStagingRing &staging, RequireFn &&require,
    ReadTargetFn &&readTarget, SampleTopDownFn &&sampleTopDown,
    CountDiffsFn &&countDiffs) {
  using namespace MapEditor;

  auto src = std::make_shared<SpriteSourceT>();
  src->add(20, 140, 140, 140, 255); // floor 7 neutral gray
  src->add(21, 200, 100, 60, 255);  // floor 6 & 5 warm roof
  src->add(22, 200, 40, 40, 128);   // semi-transparent red (a ~= 0.5)
  src->add(23, 40, 200, 40, 128);   // semi-transparent green (a ~= 0.5)

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {20u, 21u, 22u, 23u}) {
    require(sm.preloadSprite(id) != nullptr, "preloadSprite failed");
  }
  sm.syncLUTWithAtlas();

  Domain::ItemType gray_g, warm_roof, semi_red, semi_green, blk_item;
  gray_g.server_id = 140; gray_g.client_id = 140; gray_g.group = Domain::ItemGroup::Ground;
  gray_g.flags = Domain::ItemFlag::FullTile; gray_g.sprite_ids = {20};
  warm_roof.server_id = 141; warm_roof.client_id = 141; warm_roof.group = Domain::ItemGroup::Ground;
  warm_roof.flags = Domain::ItemFlag::FullTile; warm_roof.sprite_ids = {21};
  semi_red.server_id = 142; semi_red.client_id = 142; semi_red.sprite_ids = {22};
  semi_green.server_id = 143; semi_green.client_id = 143; semi_green.sprite_ids = {23};
  blk_item.server_id = 144; blk_item.client_id = 144;
  blk_item.flags = Domain::ItemFlag::Unpassable; blk_item.sprite_ids = {21};

  Domain::ChunkedMap fade_map;
  for (int y = 90; y <= 112; ++y) {
    for (int x = 90; x <= 112; ++x) {
      fade_map.getOrCreateTile(x, y, 7)->emplaceGround(140, &gray_g);
    }
  }
  auto *house_tile = fade_map.getTile(96, 96, 7);
  house_tile->setHouseId(7);
  auto b_item = std::make_unique<Domain::Item>(144);
  b_item->setType(&blk_item);
  house_tile->addItem(std::move(b_item));

  for (int y = 100; y <= 106; ++y) {
    for (int x = 100; x <= 106; ++x) {
      fade_map.getOrCreateTile(x, y, 6)->emplaceGround(141, &warm_roof);
      fade_map.getOrCreateTile(x, y, 5)->emplaceGround(141, &warm_roof);
    }
  }
  auto *semi_tile = fade_map.getOrCreateTile(99, 98, 6);
  auto sr = std::make_unique<Domain::Item>(142); sr->setType(&semi_red);
  auto sg = std::make_unique<Domain::Item>(143); sg->setType(&semi_green);
  semi_tile->addItem(std::move(sr));
  semi_tile->addItem(std::move(sg));

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");
  Rendering::IngamePreviewRenderer preview(ctx.device(), pipelines, staging,
                                         batch, sm, nullptr);
  Rendering::GpuRenderTarget target(ctx.device().handle());
  target.setClearColorHint(Config::Rendering::VIEWPORT_CLEAR.r,
                           Config::Rendering::VIEWPORT_CLEAR.g,
                           Config::Rendering::VIEWPORT_CLEAR.b, 1.0f);
  Rendering::AnimationTicks ticks{};
  Services::ViewSettings clean_vs;

  Domain::GamePreviewState fstate;
  fstate.viewport = {15, 11};
  fstate.floor_fade = {500, 50};
  fstate.lighting_enabled = false;
  fstate.locked_pos = {96, 96, 7};

  const auto c_fade = preview.computeGeometry(fstate.viewport, 480, 352);
  require(target.resize(c_fade.fbo_width_px, c_fade.fbo_height_px),
          "Fade target resize failed");

  auto renderFrame = [&](int64_t now_ms) {
    staging.reset();
    require(staging.mapBatch(true), "Fade: mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    batch.setCommandBuffer(cmd);
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    preview.renderGamePreview(frame, target, fade_map, fstate, clean_vs, 480,
                              352, ticks, false, now_ms);
    frame.endFrame();
    batch.setCommandBuffer(nullptr);
    staging.unmapAll();
    ctx.submitAndWait(cmd);
  };

  // 1. Overlay isolation: dirty SpriteBatch overlay_uniforms must NOT tint pixels
  //    AND must be restored afterward.
  batch.setOverlayUniforms(Rendering::RenderOverlayUniforms::clean());
  renderFrame(0);
  const auto px_clean_ov = readTarget(target);

  Rendering::RenderOverlayUniforms dirty_ov;
  dirty_ov.show_houses = true;
  dirty_ov.show_blocking = true;
  dirty_ov.show_technical_items = true;
  dirty_ov.show_towns = true;
  dirty_ov.current_house_id = 7;
  batch.setOverlayUniforms(dirty_ov);
  renderFrame(0);
  const auto px_dirty_ov = readTarget(target);
  require(countDiffs(px_clean_ov, px_dirty_ov) == 0,
          "Dirty SpriteBatch overlay_uniforms leaked into IngamePreviewRenderer pixels");
  require(batch.getOverlayUniforms().show_houses &&
              batch.getOverlayUniforms().show_blocking &&
              batch.getOverlayUniforms().current_house_id == 7,
          "IngamePreviewRenderer must restore caller SpriteBatch overlay_uniforms");
  batch.setOverlayUniforms(Rendering::RenderOverlayUniforms::clean());

  // 2. Multi-floor opaque fade at alpha = 0.50: strict lerp, zero additive brightening.
  fstate.locked_pos = {97, 97, 7};
  renderFrame(50);

  fstate.locked_pos = {99, 99, 7};
  renderFrame(100);

  renderFrame(350);
  const auto px_mid = readTarget(target);
  const auto p_mid = sampleTopDown(
      px_mid, target.getWidth(), target.getHeight(),
      (c_fade.virtual_center_x + 3) * 32 + 16,
      (c_fade.virtual_center_y + 3) * 32 + 16);
  require(std::abs(int(p_mid[0]) - 185) <= 4 &&
              std::abs(int(p_mid[1]) - 110) <= 4 &&
              std::abs(int(p_mid[2]) - 80) <= 4,
          "Multi-floor fade at alpha=0.5 must lerp to ~(185,110,80), got (" +
              std::to_string(p_mid[0]) + "," + std::to_string(p_mid[1]) + "," +
              std::to_string(p_mid[2]) + ")");

  // 3. Semi-transparent stacked sprites inside floor fade layer target (Porter-Duff over)
  const auto p_semi = sampleTopDown(
      px_mid, target.getWidth(), target.getHeight(),
      (c_fade.virtual_center_x - 1) * 32 + 16,
      (c_fade.virtual_center_y - 2) * 32 + 16);
  require(std::abs(int(p_semi[0]) - 122) <= 6 &&
              std::abs(int(p_semi[1]) - 143) <= 6 &&
              std::abs(int(p_semi[2]) - 102) <= 6,
          "Semi-transparent premultiplied fade accumulation mismatch, got (" +
              std::to_string(p_semi[0]) + "," + std::to_string(p_semi[1]) + "," +
              std::to_string(p_semi[2]) + ")");

  preview.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] Multi-floor fade target alpha compositing, semi-transparent stacking & overlay isolation\n";
}

template <typename SpriteSourceT, typename RequireFn, typename ReadTargetFn,
          typename SampleTopDownFn>
void runLitMultiFloorFadeParity(
    TestSupport::GpuTestContext &ctx,
    MapEditor::Rendering::GpuPipelineCache &pipelines,
    MapEditor::Rendering::GpuStagingRing &staging, RequireFn &&require,
    ReadTargetFn &&readTarget, SampleTopDownFn &&sampleTopDown) {
  using namespace MapEditor;

  auto src = std::make_shared<SpriteSourceT>();
  src->add(10, 220, 220, 220, 255); // white ground
  src->add(13, 255, 180, 40, 255);  // torch

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");
  require(sm.preloadSprite(10) != nullptr && sm.preloadSprite(13) != nullptr,
          "preloadSprite failed");
  sm.syncLUTWithAtlas();

  Domain::ItemType white_g, torch_t;
  white_g.server_id = 100; white_g.client_id = 100; white_g.group = Domain::ItemGroup::Ground;
  white_g.flags = Domain::ItemFlag::FullTile; white_g.sprite_ids = {10};
  torch_t.server_id = 103; torch_t.client_id = 103; torch_t.light_level = 8;
  torch_t.light_color = 215; torch_t.sprite_ids = {13};

  Domain::ChunkedMap lit_map;
  for (int y = 90; y <= 112; ++y) {
    for (int x = 90; x <= 112; ++x) {
      lit_map.getOrCreateTile(x, y, 7)->emplaceGround(100, &white_g);
    }
  }
  for (int y = 100; y <= 106; ++y) {
    for (int x = 100; x <= 106; ++x) {
      lit_map.getOrCreateTile(x, y, 6)->emplaceGround(100, &white_g);
      lit_map.getOrCreateTile(x, y, 5)->emplaceGround(100, &white_g);
    }
  }
  auto indoor_torch = std::make_unique<Domain::Item>(103);
  indoor_torch->setType(&torch_t);
  lit_map.getTile(102, 102, 7)->addItem(std::move(indoor_torch));

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");
  Rendering::IngamePreviewRenderer preview(ctx.device(), pipelines, staging,
                                         batch, sm, nullptr);
  Rendering::GpuRenderTarget target(ctx.device().handle());
  target.setClearColorHint(Config::Rendering::VIEWPORT_CLEAR.r,
                           Config::Rendering::VIEWPORT_CLEAR.g,
                           Config::Rendering::VIEWPORT_CLEAR.b, 1.0f);
  Rendering::AnimationTicks ticks{};
  Services::ViewSettings clean_vs;

  Domain::GamePreviewState st;
  st.viewport = {15, 11};
  st.floor_fade = {500, 50};
  st.lighting_enabled = true;
  st.server_light = {0, 215};
  st.client_ambient_percent = 0;
  st.locked_pos = {96, 96, 7};

  const auto crop = preview.computeGeometry(st.viewport, 480, 352);
  require(target.resize(crop.fbo_width_px, crop.fbo_height_px),
          "Lit fade target resize failed");

  auto renderAndSample = [&](int64_t t_ms, int off_x, int off_y) {
    staging.reset();
    require(staging.mapBatch(true), "Lit fade: mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    batch.setCommandBuffer(cmd);
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    preview.renderGamePreview(frame, target, lit_map, st, clean_vs, 480, 352,
                              ticks, false, t_ms);
    frame.endFrame();
    batch.setCommandBuffer(nullptr);
    staging.unmapAll();
    ctx.submitAndWait(cmd);
    return sampleTopDown(readTarget(target), target.getWidth(),
                         target.getHeight(),
                         (crop.virtual_center_x + off_x) * 32 + 16,
                         (crop.virtual_center_y + off_y) * 32 + 16);
  };

  const auto p_steady = renderAndSample(0, 6, 6);
  require(p_steady[0] < 15,
          "Steady dark roof must block indoor torch, got r=" +
              std::to_string(p_steady[0]));

  st.locked_pos = {97, 97, 7};
  (void)renderAndSample(50, 5, 5);
  st.locked_pos = {99, 99, 7};
  (void)renderAndSample(100, 3, 3);

  const auto p_240hz = renderAndSample(104, 3, 3);
  require(p_240hz[0] < 20,
          "240Hz frame-1 fade-out (alpha=0.992) must not flash bright, got r=" +
              std::to_string(p_240hz[0]));

  const auto p_mid = renderAndSample(350, 3, 3);
  require(p_mid[0] >= 35 && p_mid[0] <= 80,
          "3-floor lit fade-out mid (alpha=0.50) must be smoothly shaded ~55, got r=" +
              std::to_string(p_mid[0]));

  const auto p_inside = renderAndSample(700, 3, 3);
  require(p_inside[0] > 180,
          "Completed fade-out must reveal lit interior, got r=" +
              std::to_string(p_inside[0]));

  st.locked_pos = {97, 97, 7};
  (void)renderAndSample(800, 5, 5);

  const auto p_fadein_start = renderAndSample(810, 5, 5);
  require(p_fadein_start[0] > 165,
          "Fade-in start (alpha=0.02) must not snap interior to black, got r=" +
              std::to_string(p_fadein_start[0]));

  preview.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] 3-floor lit fade (240Hz alpha=0.992, mid-fade, fade-in) smooth without flash/snap\n";
}

template <typename SpriteSourceT, typename RequireFn, typename ReadTargetFn,
          typename SampleTopDownFn>
void runLightToggleAndSwimmingGl(
    TestSupport::GpuTestContext &ctx,
    MapEditor::Rendering::GpuPipelineCache &pipelines,
    MapEditor::Rendering::GpuStagingRing &staging, RequireFn &&require,
    ReadTargetFn &&readTarget, SampleTopDownFn &&sampleTopDown) {
  using namespace MapEditor;

  auto src = std::make_shared<SpriteSourceT>();
  src->add(10, 220, 220, 220); // white stone ground
  src->add(11, 70, 70, 70);    // unlit wall lamp
  src->add(12, 255, 220, 120); // lit wall lamp
  src->add(13, 30, 110, 220);  // shallow water
  src->add(14, 220, 40, 220);  // normal player outfit (magenta)
  src->add(15, 40, 230, 210);  // swimming outfit 267 (cyan)

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 11u, 12u, 13u, 14u, 15u}) {
    require(sm.preloadSprite(id) != nullptr, "preloadSprite failed");
  }
  sm.syncLUTWithAtlas();

  Services::ClientDataService cd;
  Domain::ItemType ground_t, lamp_off_t, lamp_on_t, water_t;
  ground_t.server_id = 100; ground_t.client_id = 100; ground_t.name = "stone";
  ground_t.group = Domain::ItemGroup::Ground; ground_t.flags = Domain::ItemFlag::FullTile;
  ground_t.sprite_ids = {10};

  lamp_off_t.server_id = 2037; lamp_off_t.client_id = 2037; lamp_off_t.name = "wall lamp";
  lamp_off_t.sprite_ids = {11};

  lamp_on_t.server_id = 2038; lamp_on_t.client_id = 2038; lamp_on_t.name = "lit wall lamp";
  lamp_on_t.light_level = 6; lamp_on_t.light_color = 215;
  lamp_on_t.sprite_ids = {12};

  water_t.server_id = 4820; water_t.client_id = 4820; water_t.name = "shallow water";
  water_t.group = Domain::ItemGroup::Ground; water_t.flags = Domain::ItemFlag::FullTile;
  water_t.sprite_ids = {13};

  cd.getItemTypes() = {ground_t, lamp_off_t, lamp_on_t, water_t};
  cd.rebuildItemIndexes();
  Domain::PreviewInteractionConfig gl_cfg;
  gl_cfg.server_ids.light_pairs = {{2037, 2038}};
  gl_cfg.server_ids.swim_grounds = {4820};
  cd.setPreviewInteractionConfig(std::move(gl_cfg));

  IO::ClientItem normal_outfit, swim_outfit;
  normal_outfit.id = 128; normal_outfit.category = IO::DatCategory::Outfit;
  normal_outfit.sprite_ids = {14};
  swim_outfit.id = 267; swim_outfit.category = IO::DatCategory::Outfit;
  swim_outfit.sprite_ids = {15};
  cd.registerOutfitData(normal_outfit);
  cd.registerOutfitData(swim_outfit);

  Domain::ChunkedMap map;
  for (int y = 92; y <= 108; ++y) {
    for (int x = 92; x <= 108; ++x) {
      map.getOrCreateTile(x, y, 7)->emplaceGround(100, cd.getItemTypeByServerId(100));
    }
  }
  {
    auto lamp = std::make_unique<Domain::Item>(2037);
    lamp->setType(cd.getItemTypeByServerId(2037));
    map.getTile(101, 100, 7)->addItem(std::move(lamp));
  }
  map.getTile(100, 101, 7)->emplaceGround(4820, cd.getItemTypeByServerId(4820));

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");
  Rendering::IngamePreviewRenderer preview(ctx.device(), pipelines, staging,
                                         batch, sm, &cd);
  Rendering::GpuRenderTarget target(ctx.device().handle());
  target.setClearColorHint(Config::Rendering::VIEWPORT_CLEAR.r,
                           Config::Rendering::VIEWPORT_CLEAR.g,
                           Config::Rendering::VIEWPORT_CLEAR.b, 1.0f);
  Rendering::AnimationTicks ticks{};
  const Services::ViewSettings clean_vs =
      Rendering::IngamePreviewRenderer::makeCleanPreviewSettings();

  Domain::GamePreviewState st;
  st.viewport = {15, 11};
  st.floor_fade = {0, 50};
  st.lighting_enabled = true;
  st.server_light = {0, 215};
  st.client_ambient_percent = 0;
  st.locked_pos = {100, 100, 7};
  st.player.pos = {100, 100, 7};
  st.player.spawned = true;
  st.player.outfit.lookType = 128;
  st.player.light.preset = Domain::PlayerLightConfig::Preset::Off;

  const auto geom = preview.computeGeometry(st.viewport, 480, 352);
  require(target.resize(geom.fbo_width_px, geom.fbo_height_px),
          "Target resize failed");

  auto sampleAt = [&](int dx_tile, int dy_tile, bool show_player) {
    staging.reset();
    require(staging.mapBatch(true), "Swim/light: mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    batch.setCommandBuffer(cmd);
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    const auto crop = preview.renderGamePreview(frame, target, map, st, clean_vs,
                                                480, 352, ticks, show_player);
    frame.endFrame();
    batch.setCommandBuffer(nullptr);
    staging.unmapAll();
    ctx.submitAndWait(cmd);
    return sampleTopDown(readTarget(target), target.getWidth(),
                         target.getHeight(),
                         (crop.virtual_center_x + dx_tile) * 32 + 16,
                         (crop.virtual_center_y + dy_tile) * 32 + 16);
  };

  const auto p_dark = sampleAt(2, 0, false);
  require(p_dark[0] < 20, "Dark room with unlit lamp must stay dark, got r=" +
                              std::to_string(p_dark[0]));

  require(Services::GamePreview::PreviewPlayerSimulator::executeRmbActionNow(
              st, {101, 100, 7}, map, &cd),
          "RMB lamp toggle ON failed");
  const auto p_lit = sampleAt(2, 0, false);
  require(p_lit[0] > 120,
          "Lit wall lamp must brighten adjacent tile via PreviewLightMap, got r=" +
              std::to_string(p_lit[0]));

  require(Services::GamePreview::PreviewPlayerSimulator::executeRmbActionNow(
              st, {101, 100, 7}, map, &cd),
          "RMB lamp toggle OFF failed");
  const auto p_dark_again = sampleAt(2, 0, false);
  require(p_dark_again[0] < 20,
          "Extinguished wall lamp must darken room again, got r=" +
              std::to_string(p_dark_again[0]));

  st.lighting_enabled = false;
  const auto p_dry = sampleAt(0, 0, true);
  require(p_dry[0] > 180 && p_dry[1] < 60 && p_dry[2] > 180,
          "Dry land player must render normal magenta outfit (128)");
  require(Services::GamePreview::PreviewPlayerSimulator::requestStep(
              st, Services::GamePreview::DIR_SOUTH, map, &cd, 1098),
          "Step into shallow water failed");
  Services::GamePreview::PreviewPlayerSimulator::update(st, map, &cd, 1098,
                                                        2000);
  const auto p_swim = sampleAt(0, 0, true);
  require(p_swim[0] < 60 && p_swim[1] > 190 && p_swim[2] > 180,
          "Swimming player must render cyan swimming outfit (267)");

  preview.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] GPU light toggle (PreviewLightMap) & swimming outfit rendering\n";
}

} // namespace IngamePreviewFadeCases
