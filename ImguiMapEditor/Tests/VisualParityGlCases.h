#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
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

namespace VisualParityGlCases {

template <typename SyntheticSpriteSourceT, typename RequireFn,
          typename CountDiffsFn>
void runVisualParityGlTests(TestSupport::GpuTestContext &ctx,
                            MapEditor::Rendering::GpuPipelineCache &pipelines,
                            MapEditor::Rendering::GpuStagingRing &staging,
                            RequireFn &&require,
                            CountDiffsFn &&countPixelDiffs) {
  using namespace MapEditor;

  auto source = std::make_shared<SyntheticSpriteSourceT>();
  source->add(10, 40, 80, 40);    // green ground
  source->add(11, 200, 40, 40);   // red (border / deprecated / anim frame 0)
  source->add(12, 40, 120, 230);  // blue (wall order 2 / anim frame 1)
  source->add(13, 35, 35, 35);    // black (Canary 4x3 slot 8 Ink)
  source->add(14, 94, 41, 5);     // dark brown (Canary 4x3 slot 9 Chocolate)
  source->add(15, 229, 13, 66);   // pink-red (Canary 4x3 slot 10 Candy)
  source->add(16, 240, 220, 40);  // yellow (podium base / OnTop valid / hangable unhooked)
  source->add(17, 40, 220, 220);  // cyan (hangable hooked south)
  source->add(18, 220, 40, 220);  // magenta (hangable hooked east)
  source->add(19, 180, 140, 60);  // tan (non-ground blocking multi-tile common)

  Services::SpriteManager sm(source, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "VisualParityGl: initializeAsync failed");
  for (uint32_t id = 10u; id <= 19u; ++id) {
    require(sm.preloadSprite(id) != nullptr, "VisualParityGl: preload failed");
  }
  sm.syncLUTWithAtlas();

  Services::ClientDataService cd;
  Domain::ItemType ground_t{};
  ground_t.server_id = 100; ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground; ground_t.sprite_ids = {10};

  Domain::ItemType border_red{};
  border_red.server_id = 201; border_red.client_id = 201;
  border_red.flags = Domain::ItemFlag::AlwaysOnBottom;
  border_red.always_on_top_order = 1; border_red.sprite_ids = {11};

  Domain::ItemType wall_blue{};
  wall_blue.server_id = 202; wall_blue.client_id = 202;
  wall_blue.flags = Domain::ItemFlag::AlwaysOnBottom;
  wall_blue.always_on_top_order = 2; wall_blue.sprite_ids = {12};

  Domain::ItemType fluid_4x3{};
  fluid_4x3.server_id = 2874; fluid_4x3.client_id = 2874;
  fluid_4x3.group = Domain::ItemGroup::Fluid;
  fluid_4x3.pattern_x = 4; fluid_4x3.pattern_y = 3;
  fluid_4x3.sprite_ids = {10, 12, 11, 19, 10, 16, 17, 18, 13, 14, 15, 0};

  Domain::ItemType podium_t{};
  podium_t.server_id = 38112; podium_t.client_id = 38112;
  podium_t.group = Domain::ItemGroup::Podium;
  podium_t.item_type = Domain::ItemTypeEnum::Podium;
  podium_t.sprite_ids = {16};

  Domain::ItemType dep_ontop{};
  dep_ontop.server_id = 500; dep_ontop.client_id = 500;
  dep_ontop.group = Domain::ItemGroup::Deprecated;
  dep_ontop.flags = Domain::ItemFlag::OnTop;
  dep_ontop.sprite_ids = {11};

  Domain::ItemType anim_t{};
  anim_t.server_id = 600; anim_t.client_id = 600;
  anim_t.frames = 2; anim_t.has_animation_data = true;
  anim_t.frame_durations = {{200, 200}, {200, 200}};
  anim_t.total_duration = 400;
  anim_t.sprite_ids = {11, 12};

  Domain::ItemType blocking_multi{};
  blocking_multi.server_id = 1571; blocking_multi.client_id = 1571;
  blocking_multi.flags = Domain::ItemFlag::Unpassable;
  blocking_multi.width = 2; blocking_multi.height = 2;
  blocking_multi.sprite_ids = {19, 19, 19, 19};

  Domain::ItemType wall_no_dat_hook{};
  wall_no_dat_hook.server_id = 1050; wall_no_dat_hook.client_id = 1050;
  wall_no_dat_hook.flags = Domain::ItemFlag::AlwaysOnBottom;
  wall_no_dat_hook.always_on_top_order = 2;
  wall_no_dat_hook.sprite_ids = {10};

  Domain::ItemType wall_dat_south = wall_no_dat_hook;
  wall_dat_south.server_id = 1052; wall_dat_south.client_id = 1052;
  wall_dat_south.flags =
      Domain::ItemFlag::AlwaysOnBottom | Domain::ItemFlag::HookSouth;

  Domain::ItemType wall_dat_east = wall_no_dat_hook;
  wall_dat_east.server_id = 1053; wall_dat_east.client_id = 1053;
  wall_dat_east.flags =
      Domain::ItemFlag::AlwaysOnBottom | Domain::ItemFlag::HookEast;

  Domain::ItemType hangable_t{};
  hangable_t.server_id = 1051; hangable_t.client_id = 1051;
  hangable_t.flags = Domain::ItemFlag::IsHangable;
  hangable_t.pattern_x = 3;
  hangable_t.sprite_ids = {16, 17, 18};

  Domain::ItemType splash_t{};
  splash_t.server_id = 2016; splash_t.client_id = 2016;
  splash_t.group = Domain::ItemGroup::Splash;
  splash_t.pattern_x = 4; splash_t.pattern_y = 2;
  splash_t.sprite_ids = {11, 12, 11, 11, 11, 11, 11, 11};

  cd.getItemTypes() = {ground_t, border_red, wall_blue, fluid_4x3, podium_t,
                       dep_ontop, anim_t,
                       blocking_multi, wall_no_dat_hook, wall_dat_south,
                       wall_dat_east, hangable_t, splash_t};
  cd.rebuildItemIndexes();

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "VisualParityGl: SpriteBatch::initialize failed");

  constexpr int W = 256, H = 128;
  Rendering::GpuRenderTarget rt_c(ctx.device().handle());
  Rendering::GpuRenderTarget rt_d(ctx.device().handle());
  require(rt_c.resize(W, H) && rt_d.resize(W, H),
          "VisualParityGl: GpuRenderTarget::resize failed");
  const glm::mat4 mvp = glm::ortho(0.0f, float(W), float(H), 0.0f, -1.0f, 1.0f);

  auto readTarget = [&](const Rendering::GpuRenderTarget &t) {
    std::vector<uint8_t> out;
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), t.texture(), static_cast<uint32_t>(t.getWidth()),
                static_cast<uint32_t>(t.getHeight()), out),
            "VisualParityGl: GpuReadback failed");
    return out;
  };

  auto samplePx = [&](const std::vector<uint8_t> &px, int x, int y) {
    const size_t idx = (static_cast<size_t>(y) * W + x) * 4u;
    return std::array<uint8_t, 4>{px[idx], px[idx + 1], px[idx + 2], px[idx + 3]};
  };

  auto renderPairWith = [&](Rendering::SpriteBatch &sb,
                            const Domain::Chunk &chunk,
                            Rendering::TileRenderer &tr,
                            Rendering::RenderState &rstate, uint64_t vkey,
                            const Rendering::AnimationTicks &ticks,
                            bool anim_items,
                            const Rendering::RenderOverlayUniforms &ov) {
    Rendering::ChunkRenderingStrategy strat(tr, sb, sm);
    std::vector<uint32_t> missing;
    int rendered = 0;
    sb.setOverlayUniforms(ov);

    {
      Rendering::MultiDrawIndirectRenderer mdi;
      staging.reset();
      require(staging.mapBatch(true), "VisualParityGl: mapBatch cached failed");
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
      require(cp != nullptr, "VisualParityGl: SDL_BeginGPUCopyPass failed");
      Rendering::ChunkRenderingStrategy::Context ctx_c(
          rstate, ticks, missing, rendered, 7, 0.0f, chunk, vkey, anim_items,
          false);
      auto *cached = strat.renderCached(chunk, ctx_c, cp, &staging);
      require(rstate.chunk_cache.prepareSpriteIdPatches(cp, staging),
              "VisualParityGl: prepareSpriteIdPatches failed");
      const bool has_draw =
          cached && cached->instance_count > 0u &&
          cached->slab_index != Rendering::ChunkSpriteCache::INVALID_SLOT;
      if (has_draw) {
        require(mdi.initialize(ctx.device()),
                "VisualParityGl: MDI initialize failed");
        mdi.addDrawRange(cached->base_instance, cached->instance_count);
        require(mdi.prepareIndirectDraws(cp, &staging),
                "VisualParityGl: prepareIndirectDraws failed");
      }
      SDL_EndGPUCopyPass(cp);
      staging.unmapAll();
      rstate.chunk_cache.dispatchSpriteIdPatches(cmd, pipelines);

      const SDL_GPUColorTargetInfo ct =
          rt_c.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
      SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
      require(rp != nullptr, "VisualParityGl: SDL_BeginGPURenderPass failed");
      if (has_draw) {
        sb.beginTiles(mvp);
        sb.recordTileSetup(cmd, rp, sm.getAtlasManager(), sm.getSpriteLUT(),
                           rt_c.format());
        mdi.drawIndirect(rp,
                         rstate.chunk_cache.getSlabBuffer(cached->slab_index),
                         0u, static_cast<uint32_t>(mdi.getCommandCount()));
      }
      SDL_EndGPURenderPass(rp);
      ctx.submitAndWait(cmd);
    }

    {
      staging.reset();
      require(staging.mapBatch(true), "VisualParityGl: mapBatch dynamic failed");
      sb.begin(mvp);
      Rendering::ChunkRenderingStrategy::Context ctx_d(
          rstate, ticks, missing, rendered, 7, 0.0f, chunk, vkey, anim_items,
          false);
      strat.renderDynamic(chunk, ctx_d);
      staging.unmapAll();

      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
      require(cp != nullptr, "VisualParityGl: SDL_BeginGPUCopyPass dyn failed");
      sb.prepare(cp);
      SDL_EndGPUCopyPass(cp);

      const SDL_GPUColorTargetInfo ct =
          rt_d.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
      SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
      require(rp != nullptr, "VisualParityGl: SDL_BeginGPURenderPass dyn failed");
      sb.record(cmd, rp, sm.getAtlasManager(), rt_d.format());
      SDL_EndGPURenderPass(rp);
      ctx.submitAndWait(cmd);
    }

    const auto px_c = readTarget(rt_c);
    const auto px_d = readTarget(rt_d);
    require(countPixelDiffs(px_c, px_d) == 0,
            "Golden Rendering Rule violated: renderCached != renderDynamic");
    return px_c;
  };
  auto renderPair = [&](const Domain::Chunk &chunk, Rendering::TileRenderer &tr,
                        Rendering::RenderState &rstate, uint64_t vkey,
                        const Rendering::AnimationTicks &ticks, bool anim_items,
                        const Rendering::RenderOverlayUniforms &ov) {
    return renderPairWith(batch, chunk, tr, rstate, vkey, ticks, anim_items,
                          ov);
  };

  // 1. P0-07 (Canary 4x3 fluids 18/19/20) + P1-03 (inverted [Wall(2), Border(1)])
  //    + P0-15 (deprecated item handling)
  {
    Domain::ChunkedMap map;
    auto addItem = [&](int x, int y, uint32_t sid, uint16_t sub = 1u) {
      auto it = std::make_unique<Domain::Item>(sid, sub);
      it->setType(cd.getItemTypeByServerId(sid));
      auto *raw = it.get();
      map.getOrCreateTile(x, y, 7)->addItem(std::move(it));
      return raw;
    };
    for (int x = 1; x <= 6; ++x) {
      map.getOrCreateTile(x, 1, 7)->emplaceGround(
          100, cd.getItemTypeByServerId(100));
    }
    addItem(1, 1, 2874, Domain::SequentialFluids::kInk);
    addItem(2, 1, 2874, Domain::SequentialFluids::kChocolate);
    addItem(3, 1, 2874, Domain::SequentialFluids::kCandy);

    auto *pod = addItem(4, 1, 38112);
    pod->setPodiumData(Domain::PodiumData{
        .direction = 2u, .show_platform = false, .show_outfit = false,
        .show_mount = false, .look_type = 0u});

    addItem(5, 1, 202);
    addItem(5, 1, 201);
    addItem(6, 1, 500);

    Domain::RenderParityFlags canary_flags{};
    canary_flags.fluid_mapping = Domain::FluidMapping::Canary;
    canary_flags.default_podium_direction = 2u;
    canary_flags.disallow_deprecated_items = false;

    Services::ViewSettings vs;
    vs.animate_items = false;
    Rendering::TileRenderer tr(batch, sm, &cd, &vs);
    tr.setRenderParityFlags(canary_flags);
    Rendering::RenderState rstate(&cd);
    require(rstate.ensureGpuInitialized(ctx.device(), pipelines),
            "rstate init failed");
    const auto *chunk = map.getChunk(0, 0, 7);
    const uint64_t vk_canary = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, 0, canary_flags);
    Rendering::RenderOverlayUniforms ov{};
    ov.show_invalid_tiles = true;

    const auto px_canary =
        renderPair(*chunk, tr, rstate, vk_canary, {}, false, ov);
    const auto p_ink = samplePx(px_canary, 1 * 32 + 16, 1 * 32 + 16);
    const auto p_choc = samplePx(px_canary, 2 * 32 + 16, 1 * 32 + 16);
    const auto p_candy = samplePx(px_canary, 3 * 32 + 16, 1 * 32 + 16);
    const auto p_pod = samplePx(px_canary, 4 * 32 + 16, 1 * 32 + 16);
    const auto p_wall = samplePx(px_canary, 5 * 32 + 16, 1 * 32 + 16);
    const auto p_dep_c = samplePx(px_canary, 6 * 32 + 16, 1 * 32 + 16);

    require(p_ink[0] == 35 && p_ink[1] == 35 && p_ink[2] == 35,
            "P0-07: Canary Ink (18) must render slot 8 black");
    require(p_choc[0] == 94 && p_choc[1] == 41 && p_choc[2] == 5,
            "P0-07: Canary Chocolate (20) must render slot 9 brown");
    require(p_candy[0] == 229 && p_candy[1] == 13 && p_candy[2] == 66,
            "P0-07: Canary Candy (19) must render slot 10 pink-red");
    require(p_pod[0] == 40 && p_pod[1] == 80 && p_pod[2] == 40,
            "Podium with show_platform=false must reveal green ground");
    require(p_wall[0] == 40 && p_wall[1] == 120 && p_wall[2] == 230,
            "P1-03: 2-pass OnBottom must draw order-2 wall (blue) over order-1 border (red)");
    require(p_dep_c[0] == 200 && p_dep_c[1] == 40 && p_dep_c[2] == 40,
            "P0-15: Canary (disallow_deprecated=false) must draw deprecated item sprite");

    Domain::RenderParityFlags tfs_flags{};
    tfs_flags.disallow_deprecated_items = true;
    tr.setRenderParityFlags(tfs_flags);
    const uint64_t vk_tfs = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, 0, tfs_flags);
    const auto px_tfs = renderPair(*chunk, tr, rstate, vk_tfs, {}, false, ov);
    const auto p_dep_tfs = samplePx(px_tfs, 6 * 32 + 16, 1 * 32 + 16);
    require(!(p_dep_tfs[0] == 200 && p_dep_tfs[1] == 40 && p_dep_tfs[2] == 40),
            "P0-15: TFS (disallow_deprecated=true) must replace deprecated OnTop with InvalidItem indicator");
    rstate.releaseGpuResources();
  }

  // 2. P2-01: Zoom-gated view_key resets cached animated chunk to frame 0 below 20% zoom
  {
    Domain::ChunkedMap map;
    auto *t = map.getOrCreateTile(1, 1, 7);
    t->emplaceGround(100, cd.getItemTypeByServerId(100));
    auto it = std::make_unique<Domain::Item>(600);
    it->setType(cd.getItemTypeByServerId(600));
    t->addItem(std::move(it));

    Services::ViewSettings vs;
    vs.animate_items = true;
    vs.zoom = 1.0f;
    Rendering::TileRenderer tr(batch, sm, &cd, &vs);
    Rendering::RenderState rstate(&cd);
    require(rstate.ensureGpuInitialized(ctx.device(), pipelines),
            "rstate init failed");
    const auto *chunk = map.getChunk(0, 0, 7);

    const uint64_t vk_hi =
        Rendering::ChunkRenderingStrategy::computeViewKey(vs);
    const auto px_hi = renderPair(
        *chunk, tr, rstate, vk_hi,
        Rendering::AnimationTicks::calculate(250, 0), true, {});
    const auto p_hi = samplePx(px_hi, 1 * 32 + 16, 1 * 32 + 16);
    require(p_hi[0] == 40 && p_hi[1] == 120 && p_hi[2] == 230,
            "Zoom=1.0 animated item at t=250ms must show frame 1 (blue)");

    vs.zoom = 0.10f;
    const uint64_t vk_lo =
        Rendering::ChunkRenderingStrategy::computeViewKey(vs);
    require(vk_lo != vk_hi, "Zoom crossing threshold must invalidate view_key");
    const auto px_lo = renderPair(
        *chunk, tr, rstate, vk_lo,
        Rendering::AnimationTicks::calculate(250, 0), false, {});
    const auto p_lo = samplePx(px_lo, 1 * 32 + 16, 1 * 32 + 16);
    require(p_lo[0] == 200 && p_lo[1] == 40 && p_lo[2] == 40,
            "P2-01: Below zoom threshold, cached chunk must reset to frame 0 (red) matching dynamic");
    rstate.releaseGpuResources();
  }

  // 3. P2-01: non-ground isBlockingMultiTileCommon in ground slot preserves ground_alpha
  {
    Domain::ChunkedMap map;
    map.getOrCreateTile(1, 2, 7)->emplaceGround(
        1571, cd.getItemTypeByServerId(1571));
    auto *cr_tile = map.getOrCreateTile(2, 1, 7);
    cr_tile->emplaceGround(100, cd.getItemTypeByServerId(100));
    cr_tile->setCreature(
        std::make_unique<Domain::Creature>("Dummy", 60, 2, false));

    Services::ViewSettings vs;
    vs.ghost_items = true;
    vs.show_creatures = true;
    vs.animate_items = false;
    vs.animate_creatures = false;
    Rendering::TileRenderer tr(batch, sm, &cd, &vs);
    Rendering::RenderState rstate(&cd);
    require(rstate.ensureGpuInitialized(ctx.device(), pipelines),
            "rstate init failed");
    const auto *chunk = map.getChunk(0, 0, 7);
    const uint64_t vkey =
        Rendering::ChunkRenderingStrategy::computeViewKey(vs);
    const auto px = renderPair(*chunk, tr, rstate, vkey, {}, false, {});
    const auto p_rail = samplePx(px, 1 * 32 + 16, 2 * 32 + 16);
    require(p_rail[0] > 160 && p_rail[1] > 120,
            "P2-01: non-ground blocking multi-tile in ground slot must keep ground_alpha (opaque)");
    rstate.releaseGpuResources();
  }

  // 4. DAT-only hangable hooks across MapRenderer -> TileRenderer -> TerrainPass & GhostFloorRenderer
  {
    Domain::ChunkedMap map;
    auto placeHangablePair = [&](int x, int y, int16_t z, uint32_t wall_id) {
      auto *t = map.getOrCreateTile(x, y, z);
      t->emplaceGround(100, cd.getItemTypeByServerId(100));
      auto wall = std::make_unique<Domain::Item>(wall_id);
      wall->setType(cd.getItemTypeByServerId(wall_id));
      t->addItem(std::move(wall));
      auto hang = std::make_unique<Domain::Item>(1051);
      hang->setType(cd.getItemTypeByServerId(1051));
      t->addItem(std::move(hang));
    };
    for (int16_t z : {int16_t(6), int16_t(7)}) {
      placeHangablePair(2, 2, z, 1050);
      placeHangablePair(3, 2, z, 1052);
      placeHangablePair(4, 2, z, 1053);
    }

    Services::ViewSettings vs;
    vs.current_floor = 7;
    vs.zoom = 1.0f;
    vs.show_all_floors = true;
    vs.ghost_higher_floors = true;
    vs.animate_items = false;
    vs.animate_creatures = false;

    Rendering::MapRenderer map_renderer(&cd, &sm);
    require(map_renderer.initialize(ctx.device(), pipelines, staging),
            "DatHooks: MapRenderer::initialize failed");
    map_renderer.setViewSettings(&vs);
    map_renderer.setCameraPosition(3.0f, 2.0f);

    Rendering::RenderState mr_state(&cd);
    auto runMapFrame = [&]() {
      staging.reset();
      require(staging.mapBatch(true), "DatHooks: mapBatch failed");
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      Rendering::GpuFrameContext frame;
      frame.beginFrame(ctx.device().handle(), cmd, &staging);
      map_renderer.render(frame, map, mr_state, 256, 256, {});
      frame.endFrame();
      staging.unmapAll();
      ctx.submitAndWait(cmd);
    };
    runMapFrame();

    const auto parity = Domain::resolveFormatRules(
                            map.getFormatProfile(), nullptr,
                            map.getVersion().items_major_version,
                            map.getVersion().items_minor_version)
                            .toRenderParityFlags();
    const uint64_t vk = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, cd.getCatalogEpoch(), parity);
    const auto *c7 = mr_state.chunk_cache.get(0, 0, 7);
    const auto *c6 = mr_state.chunk_cache.get(0, 0, 6);
    require(c7 && c7->valid && c7->view_key == vk &&
                c6 && c6->valid && c6->view_key == vk,
            "DatHooks: TerrainPass/GhostFloorRenderer view_key mismatch");

    const uint32_t c7_base = c7->base_instance;
    const uint32_t c6_base = c6->base_instance;
    runMapFrame();
    require(mr_state.chunk_cache.get(0, 0, 7)->base_instance == c7_base &&
                mr_state.chunk_cache.get(0, 0, 6)->base_instance == c6_base,
            "DatHooks: TerrainPass & GhostFloorRenderer thrashed cache");

    const auto *chunk7 = map.getChunk(0, 0, 7);
    Rendering::RenderState pair_state(&cd);
    require(pair_state.ensureGpuInitialized(ctx.device(), pipelines),
            "pair_state init failed");
    const auto px = renderPairWith(*map_renderer.getSpriteBatch(), *chunk7,
                                   map_renderer.getTileRenderer(),
                                   pair_state, vk, {}, false, {});
    const auto p_unhooked = samplePx(px, 2 * 32 + 16, 2 * 32 + 16);
    const auto p_south = samplePx(px, 3 * 32 + 16, 2 * 32 + 16);
    const auto p_east = samplePx(px, 4 * 32 + 16, 2 * 32 + 16);
    require(p_unhooked[0] == 240 && p_unhooked[1] == 220 && p_unhooked[2] == 40,
            "Wall without DAT hook must render unhooked yellow sprite (cached == dynamic)");
    require(p_south[0] == 40 && p_south[1] == 220 && p_south[2] == 220,
            "Wall with DAT HookSouth must render hooked-south cyan sprite (cached == dynamic)");
    require(p_east[0] == 220 && p_east[1] == 40 && p_east[2] == 220,
            "Wall with DAT HookEast must render hooked-east magenta sprite (cached == dynamic)");

    pair_state.releaseGpuResources();
    mr_state.releaseGpuResources();
    map_renderer.releaseGpuResources();
  }

  // 5. TileRenderer clamp_empty_splash_to_water cached==dynamic parity
  {
    Domain::ChunkedMap map;
    auto *fast_tile = map.getOrCreateTile(1, 1, 7);
    fast_tile->emplaceGround(100, cd.getItemTypeByServerId(100));
    auto sp1 = std::make_unique<Domain::Item>(2016, 0u);
    sp1->setType(cd.getItemTypeByServerId(2016));
    fast_tile->addItem(std::move(sp1));

    auto *diag_splash_tile = map.getOrCreateTile(2, 3, 7);
    diag_splash_tile->emplaceGround(100, cd.getItemTypeByServerId(100));
    auto sp2 = std::make_unique<Domain::Item>(2016, 0u);
    sp2->setType(cd.getItemTypeByServerId(2016));
    diag_splash_tile->addItem(std::move(sp2));

    auto *diag_creature_tile = map.getOrCreateTile(3, 2, 7);
    diag_creature_tile->emplaceGround(100, cd.getItemTypeByServerId(100));
    diag_creature_tile->setCreature(
        std::make_unique<Domain::Creature>("DiagDummy", 60, 2, false));

    Services::ViewSettings vs;
    vs.show_creatures = true;
    vs.animate_items = false;
    vs.animate_creatures = false;
    Rendering::TileRenderer tr(batch, sm, &cd, &vs);
    Rendering::RenderState rstate(&cd);
    require(rstate.ensureGpuInitialized(ctx.device(), pipelines),
            "rstate init failed");
    const auto *chunk = map.getChunk(0, 0, 7);

    Domain::RenderParityFlags clamp_flags{};
    clamp_flags.fluid_mapping = Domain::FluidMapping::Canary;
    clamp_flags.stack_quirks = Domain::StackOrderQuirks::ClampEmptySplashToWater;
    tr.setRenderParityFlags(clamp_flags);
    const uint64_t vk_clamp = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, 0, clamp_flags);
    const auto px_clamp = renderPair(*chunk, tr, rstate, vk_clamp, {}, false, {});
    const auto p_fast_clamp = samplePx(px_clamp, 1 * 32 + 16, 1 * 32 + 16);
    const auto p_diag_clamp = samplePx(px_clamp, 2 * 32 + 16, 3 * 32 + 16);
    require(p_fast_clamp[0] == 40 && p_fast_clamp[1] == 120 && p_fast_clamp[2] == 230,
            "TileRenderer fast path must clamp empty splash to water when flag is set");
    require(p_diag_clamp[0] == 40 && p_diag_clamp[1] == 120 && p_diag_clamp[2] == 230,
            "TileRenderer diagonal path must clamp empty splash to water when flag is set");

    Domain::RenderParityFlags no_clamp_flags{};
    no_clamp_flags.fluid_mapping = Domain::FluidMapping::Canary;
    tr.setRenderParityFlags(no_clamp_flags);
    const uint64_t vk_no_clamp = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, 0, no_clamp_flags);
    require(vk_no_clamp != vk_clamp,
            "ClampEmptySplashToWater flag change must invalidate computeViewKey");
    const auto px_raw = renderPair(*chunk, tr, rstate, vk_no_clamp, {}, false, {});
    const auto p_fast_raw = samplePx(px_raw, 1 * 32 + 16, 1 * 32 + 16);
    const auto p_diag_raw = samplePx(px_raw, 2 * 32 + 16, 3 * 32 + 16);
    require(p_fast_raw[0] == 200 && p_fast_raw[1] == 40 && p_fast_raw[2] == 40,
            "TileRenderer fast path must keep empty splash slot 0 when clamp flag is off");
    require(p_diag_raw[0] == 200 && p_diag_raw[1] == 40 && p_diag_raw[2] == 40,
            "TileRenderer diagonal path must keep empty splash slot 0 when clamp flag is off");
    rstate.releaseGpuResources();
  }

  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] VisualParityGlCases (cached==dynamic, DAT hooks, empty splash clamp)\n";
}

} // namespace VisualParityGlCases
