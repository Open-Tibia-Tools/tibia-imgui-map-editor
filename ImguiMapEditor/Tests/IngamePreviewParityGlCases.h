#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Passes/IngamePreviewTilePass.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorVisibilityCalculator.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"

#include <SDL3/SDL_gpu.h>
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace IngamePreviewParityGlCases {

template <typename SyntheticSpriteSourceT, typename RequireFn,
          typename ReadTargetFn, typename SampleFn>
void runParityPreviewGlTests(
    TestSupport::GpuTestContext &ctx,
    MapEditor::Rendering::GpuPipelineCache &pipelines,
    MapEditor::Rendering::GpuStagingRing &staging, RequireFn &&require,
    ReadTargetFn &&readTarget, SampleFn &&sampleTopDown) {
  using namespace MapEditor;

  auto src = std::make_shared<SyntheticSpriteSourceT>();
  src->add(10, 200, 200, 200); // gray ground
  src->add(20, 230, 30, 30);   // red (wall A / deprecated / splash 0 empty)
  src->add(21, 30, 120, 240);  // blue (splash 1 water / wall B)
  src->add(22, 40, 220, 60);   // green (topmost common item #8)
  src->add(23, 240, 210, 30);  // yellow (hangable unhooked pattern_x=0)
  src->add(24, 220, 40, 220);  // magenta (hangable hooked pattern_x=1)
  src->add(25, 110, 80, 50);   // brown (bottom common items #1..#7)

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "ParityGl: SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 20u, 21u, 22u, 23u, 24u, 25u}) {
    require(sm.preloadSprite(id) != nullptr, "ParityGl: preloadSprite failed");
  }
  sm.syncLUTWithAtlas();

  Services::ClientDataService cd;
  Domain::ItemType ground_t{};
  ground_t.server_id = 100; ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground; ground_t.flags = Domain::ItemFlag::FullTile;
  ground_t.sprite_ids = {10};

  Domain::ItemType dep_t{};
  dep_t.server_id = 101; dep_t.client_id = 101;
  dep_t.group = Domain::ItemGroup::Deprecated; dep_t.sprite_ids = {20};

  Domain::ItemType splash_t{};
  splash_t.server_id = 102; splash_t.client_id = 102;
  splash_t.group = Domain::ItemGroup::Splash;
  splash_t.pattern_x = 4; splash_t.pattern_y = 2;
  splash_t.sprite_ids = {20, 21, 20, 20, 20, 20, 20, 20};

  Domain::ItemType wall_no_hook{};
  wall_no_hook.server_id = 103; wall_no_hook.client_id = 103;
  wall_no_hook.flags = Domain::ItemFlag::AlwaysOnBottom;
  wall_no_hook.always_on_top_order = 2;
  wall_no_hook.sprite_ids = {10};

  Domain::ItemType hang_t{};
  hang_t.server_id = 104; hang_t.client_id = 104;
  hang_t.flags = Domain::ItemFlag::IsHangable;
  hang_t.pattern_x = 3;
  hang_t.sprite_ids = {23, 24, 24};

  Domain::ItemType common_elev{};
  common_elev.server_id = 105; common_elev.client_id = 105;
  common_elev.flags = Domain::ItemFlag::HasElevation;
  common_elev.elevation = 8;
  common_elev.sprite_ids = {25};

  Domain::ItemType common_top{};
  common_top.server_id = 106; common_top.client_id = 106;
  common_top.sprite_ids = {22};

  Domain::ItemType wall_red{};
  wall_red.server_id = 107; wall_red.client_id = 107;
  wall_red.flags = Domain::ItemFlag::AlwaysOnBottom;
  wall_red.always_on_top_order = 2;
  wall_red.sprite_ids = {20};

  Domain::ItemType wall_blue = wall_red;
  wall_blue.server_id = 108; wall_blue.client_id = 108;
  wall_blue.sprite_ids = {21};

  Domain::ItemType wall_dat_south = wall_no_hook;
  wall_dat_south.server_id = 109; wall_dat_south.client_id = 109;
  wall_dat_south.flags =
      Domain::ItemFlag::AlwaysOnBottom | Domain::ItemFlag::HookSouth;

  cd.getItemTypes() = {ground_t, dep_t, splash_t, wall_no_hook, hang_t,
                       common_elev, common_top, wall_red, wall_blue,
                       wall_dat_south};
  cd.rebuildItemIndexes();

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "ParityGl: SpriteBatch::initialize failed");
  Rendering::IngamePreviewRenderer preview(ctx.device(), pipelines, staging,
                                         batch, sm, &cd);
  Rendering::GpuRenderTarget target(ctx.device().handle());
  target.setClearColorHint(Config::Rendering::VIEWPORT_CLEAR.r,
                           Config::Rendering::VIEWPORT_CLEAR.g,
                           Config::Rendering::VIEWPORT_CLEAR.b, 1.0f);
  Rendering::AnimationTicks ticks{};
  Services::ViewSettings clean_vs =
      Rendering::IngamePreviewRenderer::makeCleanPreviewSettings();

  auto buildMap = [&](Domain::ServerFamily fam) {
    Domain::ChunkedMap m;
    Domain::MapFormatProfile prof;
    prof.server_family = fam;
    prof.fluid_mapping = (fam == Domain::ServerFamily::Canary)
                             ? Domain::FluidMapping::Canary
                             : Domain::FluidMapping::Tfs;
    m.setFormatProfile(prof);
    for (int y = 96; y <= 104; ++y) {
      for (int x = 96; x <= 104; ++x) {
        m.getOrCreateTile(x, y, 7)->emplaceGround(100, cd.getItemTypeByServerId(100));
      }
    }
    return m;
  };

  auto renderAndSample = [&](const Domain::ChunkedMap &m, int tx, int ty) {
    Domain::GamePreviewState st;
    st.viewport = {15, 11};
    st.floor_fade = {0, 50};
    st.lighting_enabled = false;
    st.locked_pos = {100, 100, 7};
    const auto crop = preview.computeGeometry(st.viewport, 480, 352);
    require(target.resize(crop.fbo_width_px, crop.fbo_height_px),
            "ParityGl: target resize failed");
    staging.reset();
    require(staging.mapBatch(true), "ParityGl: mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    batch.setCommandBuffer(cmd);
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    preview.renderGamePreview(frame, target, m, st, clean_vs, 480, 352, ticks,
                              false);
    frame.endFrame();
    batch.setCommandBuffer(nullptr);
    staging.unmapAll();
    ctx.submitAndWait(cmd);
    const auto rgba = readTarget(target);
    return sampleTopDown(rgba, target.getWidth(), target.getHeight(),
                         (crop.virtual_center_x + (tx - 100)) * 32 + 16,
                         (crop.virtual_center_y + (ty - 100)) * 32 + 16);
  };

  // 1. P0-15 (TFS skips deprecated) + DAT-only hangable hooks
  {
    auto map = buildMap(Domain::ServerFamily::Tfs);
    auto dep = std::make_unique<Domain::Item>(101);
    dep->setType(cd.getItemTypeByServerId(101));
    map.getTile(100, 100, 7)->addItem(std::move(dep));

    auto w = std::make_unique<Domain::Item>(103);
    w->setType(cd.getItemTypeByServerId(103));
    auto h = std::make_unique<Domain::Item>(104);
    h->setType(cd.getItemTypeByServerId(104));
    map.getTile(101, 100, 7)->addItem(std::move(w));
    map.getTile(101, 100, 7)->addItem(std::move(h));

    auto ws = std::make_unique<Domain::Item>(109);
    ws->setType(cd.getItemTypeByServerId(109));
    auto hs = std::make_unique<Domain::Item>(104);
    hs->setType(cd.getItemTypeByServerId(104));
    map.getTile(102, 100, 7)->addItem(std::move(ws));
    map.getTile(102, 100, 7)->addItem(std::move(hs));

    const auto p_dep = renderAndSample(map, 100, 100);
    require(p_dep[0] == 200 && p_dep[1] == 200 && p_dep[2] == 200,
            "P0-15: TFS IngamePreview must skip deprecated item so ground shows through");

    const auto p_hang = renderAndSample(map, 101, 100);
    require(p_hang[0] == 240 && p_hang[1] == 210 && p_hang[2] == 30,
            "IngamePreview must render hangable on unhooked wall as unhooked yellow (px=0)");

    const auto p_hang_south = renderAndSample(map, 102, 100);
    require(p_hang_south[0] == 220 && p_hang_south[1] == 40 && p_hang_south[2] == 220,
            "IngamePreview must render hangable on DAT HookSouth wall as hooked magenta (px=1)");
  }

  // 2. P1-06: Canary/Crystal clamps empty splash (0) -> blue water (1)
  {
    auto map = buildMap(Domain::ServerFamily::Canary);
    auto sp = std::make_unique<Domain::Item>(102, 0u);
    sp->setType(cd.getItemTypeByServerId(102));
    map.getTile(100, 100, 7)->addItem(std::move(sp));

    const auto p_sp = renderAndSample(map, 100, 100);
    require(p_sp[0] == 30 && p_sp[1] == 120 && p_sp[2] == 240,
            "P1-06: Canary strict IngamePreview must clamp empty splash (0) to water (blue)");
  }

  // 3. Standard FIFO equal-order walls [wall_red, wall_blue] across TFS and Canary
  {
    auto map = buildMap(Domain::ServerFamily::Tfs);
    auto wr = std::make_unique<Domain::Item>(107);
    wr->setType(cd.getItemTypeByServerId(107));
    auto wb = std::make_unique<Domain::Item>(108);
    wb->setType(cd.getItemTypeByServerId(108));
    map.getTile(100, 100, 7)->addItem(std::move(wr));
    map.getTile(100, 100, 7)->addItem(std::move(wb));

    Rendering::FloorVisibilityCalculator vis(&cd);
    Rendering::IngamePreviewTilePass pass(batch, sm, &cd, vis, clean_vs);
    Domain::GamePreviewState st;
    st.viewport = {15, 11};
    const auto crop = preview.computeGeometry(st.viewport, 480, 352);
    Rendering::GpuRenderTarget fifo_target(ctx.device().handle());
    fifo_target.setClearColorHint(0.0f, 0.0f, 0.0f, 1.0f);
    require(fifo_target.resize(crop.fbo_width_px, crop.fbo_height_px),
            "ParityGl: fifo_target resize failed");

    pass.setRenderParityFlags(Domain::RenderParityFlags{});
    pass.beginFrame();
    const glm::mat4 mvp = glm::ortho(
        0.0f, static_cast<float>(crop.fbo_width_px),
        static_cast<float>(crop.fbo_height_px), 0.0f, -1.0f, 1.0f);

    staging.reset();
    require(staging.mapBatch(true), "ParityGl: mapBatch failed (FIFO)");
    batch.begin(mvp);
    Rendering::IngamePreviewTilePass::FloorPassParams fp{
        .z = 7, .cam_x = 100, .cam_y = 100, .cam_z = 7,
        .virtual_center_x = crop.virtual_center_x,
        .virtual_center_y = crop.virtual_center_y,
        .min_gx = 0, .min_gy = 0,
        .max_gx = crop.draw_w_tiles - 1, .max_gy = crop.draw_h_tiles - 1,
    };
    pass.renderFloor(map, st, fp, ticks);
    staging.unmapAll();

    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "ParityGl: SDL_BeginGPUCopyPass failed");
    batch.prepare(cp);
    SDL_EndGPUCopyPass(cp);

    const SDL_GPUColorTargetInfo ct =
        fifo_target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "ParityGl: SDL_BeginGPURenderPass failed");
    batch.record(cmd, rp, sm.getAtlasManager(), fifo_target.format());
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);

    const auto p_fifo = sampleTopDown(
        readTarget(fifo_target), fifo_target.getWidth(),
        fifo_target.getHeight(), crop.virtual_center_x * 32 + 16,
        crop.virtual_center_y * 32 + 16);
    require(p_fifo[0] == 30 && p_fifo[1] == 120 && p_fifo[2] == 240,
            "Standard FIFO must draw wall_blue on top of wall_red");

    const auto p_tfs = renderAndSample(map, 100, 100);
    require(p_tfs[0] == 30 && p_tfs[1] == 120 && p_tfs[2] == 240,
            "Production TFS IngamePreview must draw equal-order walls FIFO (wall_blue on top)");

    auto canary_map = buildMap(Domain::ServerFamily::Canary);
    auto c_wr = std::make_unique<Domain::Item>(107);
    c_wr->setType(cd.getItemTypeByServerId(107));
    auto c_wb = std::make_unique<Domain::Item>(108);
    c_wb->setType(cd.getItemTypeByServerId(108));
    canary_map.getTile(100, 100, 7)->addItem(std::move(c_wr));
    canary_map.getTile(100, 100, 7)->addItem(std::move(c_wb));
    const auto p_canary = renderAndSample(canary_map, 100, 100);
    require(p_canary[0] == 30 && p_canary[1] == 120 && p_canary[2] == 240,
            "Production Canary IngamePreview must draw equal-order walls FIFO (wall_blue on top)");
  }

  preview.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] IngamePreview SDL_GPU parity rules (deprecated, FIFO stacking, empty splash, DAT hooks)\n";
}

} // namespace IngamePreviewParityGlCases
