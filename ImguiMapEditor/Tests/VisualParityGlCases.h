#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"

#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace VisualParityGlCases {

template <typename SyntheticSpriteSourceT, typename OffscreenFboT,
          typename RequireFn, typename CountDiffsFn>
void runVisualParityGlTests(RequireFn &&require, CountDiffsFn &&countPixelDiffs) {
  using namespace MapEditor;

  auto source = std::make_shared<SyntheticSpriteSourceT>();
  source->add(10, 40, 80, 40);    // green ground
  source->add(11, 200, 40, 40);   // red (border / deprecated / anim frame 0)
  source->add(12, 40, 120, 230);  // blue (wall order 2 / anim frame 1)
  source->add(13, 35, 35, 35);    // black (Canary 4x3 slot 8 Ink)
  source->add(14, 94, 41, 5);     // dark brown (Canary 4x3 slot 9 Chocolate)
  source->add(15, 229, 13, 66);   // pink-red (Canary 4x3 slot 10 Candy)
  source->add(16, 240, 220, 40);  // yellow (podium base / OnTop valid)
  source->add(17, 40, 220, 220);  // cyan (Tantugly remapped item 39003)
  source->add(18, 220, 40, 220);  // magenta (Tantugly raw item 35105)
  source->add(19, 180, 140, 60);  // tan (non-ground blocking multi-tile common)

  Services::SpriteManager sm(source, true);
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

  Domain::ItemType tantugly_raw{};
  tantugly_raw.server_id = 35105; tantugly_raw.client_id = 35105;
  tantugly_raw.sprite_ids = {18};

  Domain::ItemType tantugly_remap{};
  tantugly_remap.server_id = 39003; tantugly_remap.client_id = 39003;
  tantugly_remap.sprite_ids = {17};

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

  Domain::ItemType hangable_t{};
  hangable_t.server_id = 1051; hangable_t.client_id = 1051;
  hangable_t.flags = Domain::ItemFlag::IsHangable;
  hangable_t.pattern_x = 3;
  // pattern_x: 0=unhooked yellow (16), 1=hooked south cyan (17), 2=hooked east magenta (18)
  hangable_t.sprite_ids = {16, 17, 18};

  Domain::ItemType splash_t{};
  splash_t.server_id = 2016; splash_t.client_id = 2016;
  splash_t.group = Domain::ItemGroup::Splash;
  splash_t.pattern_x = 4; splash_t.pattern_y = 2;
  // slot 0 = red (empty), slot 1 = blue (water)
  splash_t.sprite_ids = {11, 12, 11, 11, 11, 11, 11, 11};

  cd.getItemTypes() = {ground_t, border_red, wall_blue, fluid_4x3, podium_t,
                       tantugly_raw, tantugly_remap, dep_ontop, anim_t,
                       blocking_multi, wall_no_dat_hook, hangable_t, splash_t};
  cd.rebuildItemIndexes();
  cd.registerWallHookFallback(1050u, 1u); // south fallback via walls.xml

  Rendering::SpriteBatch batch;
  require(batch.initialize(), "VisualParityGl: SpriteBatch::initialize failed");

  constexpr int W = 256, H = 128;
  OffscreenFboT fbo_c(W, H), fbo_d(W, H);
  const glm::mat4 mvp = glm::ortho(0.0f, float(W), float(H), 0.0f, -1.0f, 1.0f);

  auto samplePx = [&](const std::vector<uint8_t> &px, int x, int y) {
    const int gl_y = H - 1 - y;
    const size_t idx = (static_cast<size_t>(gl_y) * W + x) * 4u;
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

    fbo_c.bindAndClear();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    sb.beginTileBatch(mvp, sm.getAtlasManager(), sm.getSpriteLUT());
    Rendering::ChunkRenderingStrategy::Context ctx_c(
        rstate, ticks, missing, rendered, 7, 0.0f, chunk, vkey, anim_items, false);
    strat.renderCached(chunk, ctx_c);
    sb.endTileBatch();
    glFinish();

    fbo_d.bindAndClear();
    sb.begin(mvp);
    Rendering::ChunkRenderingStrategy::Context ctx_d(
        rstate, ticks, missing, rendered, 7, 0.0f, chunk, vkey, anim_items, false);
    strat.renderDynamic(chunk, ctx_d);
    sb.end(sm.getAtlasManager());
    glFinish();

    const auto px_c = fbo_c.readPixels();
    const auto px_d = fbo_d.readPixels();
    require(countPixelDiffs(px_c, px_d) == 0,
            "Golden Rendering Rule violated: renderCached != renderDynamic");
    return px_c;
  };
  auto renderPair = [&](const Domain::Chunk &chunk, Rendering::TileRenderer &tr,
                        Rendering::RenderState &rstate, uint64_t vkey,
                        const Rendering::AnimationTicks &ticks, bool anim_items,
                        const Rendering::RenderOverlayUniforms &ov) {
    return renderPairWith(batch, chunk, tr, rstate, vkey, ticks, anim_items, ov);
  };

  // 1. P0-07 (Canary 4x3 fluids 18/19/20) + P0-05 (Podium look_type_ex + Tantugly remap + show_platform=false)
  //    + P1-03 (inverted [Wall(2), Border(1)] -> Wall on top of Border)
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
      map.getOrCreateTile(x, 1, 7)->emplaceGround(100, cd.getItemTypeByServerId(100));
    }
    // (1,1): Ink (18 -> slot 8 black), (2,1): Chocolate (20 -> slot 9 brown), (3,1): Candy (19 -> slot 10 pink-red)
    addItem(1, 1, 2874, Domain::SequentialFluids::kInk);
    addItem(2, 1, 2874, Domain::SequentialFluids::kChocolate);
    addItem(3, 1, 2874, Domain::SequentialFluids::kCandy);

    // (4,1): Podium with show_platform=false, look_type=0, look_type_ex=35105 (Canary remaps -> 39003 cyan)
    auto *pod = addItem(4, 1, 38112);
    pod->setPodiumData(Domain::PodiumData{
        .direction = 2u, .show_platform = false, .show_outfit = true,
        .show_mount = false, .look_type = 0u, .look_type_ex = 35105u});

    // (5,1): Inverted stack [Wall(order=2, blue), Border(order=1, red)] -> 2-pass must draw blue wall on top!
    addItem(5, 1, 202);
    addItem(5, 1, 201);

    // (6,1): Deprecated OnTop item (red sprite; TFS shows InvalidItem indicator, Canary draws red sprite)
    addItem(6, 1, 500);

    Domain::RenderParityFlags canary_flags{};
    canary_flags.fluid_mapping = Domain::FluidMapping::Canary;
    canary_flags.default_podium_direction = 2u;
    canary_flags.remap_tantugly_podium_ex = true;
    canary_flags.disallow_deprecated_items = false;

    Services::ViewSettings vs;
    vs.animate_items = false;
    Rendering::TileRenderer tr(batch, sm, &cd, &vs);
    tr.setRenderParityFlags(canary_flags);
    Rendering::RenderState rstate(&cd);
    const auto *chunk = map.getChunk(0, 0, 7);
    const uint64_t vk_canary = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, 0, canary_flags, true);
    Rendering::RenderOverlayUniforms ov{};
    ov.show_invalid_tiles = true;

    const auto px_canary = renderPair(*chunk, tr, rstate, vk_canary, {}, false, ov);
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
    require(p_pod[0] == 40 && p_pod[1] == 220 && p_pod[2] == 220,
            "P0-05: Canary Tantugly podium look_type_ex=35105 must render remapped 39003 (cyan)");
    require(p_wall[0] == 40 && p_wall[1] == 120 && p_wall[2] == 230,
            "P1-03: 2-pass OnBottom must draw order-2 wall (blue) over order-1 border (red)");
    require(p_dep_c[0] == 200 && p_dep_c[1] == 40 && p_dep_c[2] == 40,
            "P0-15: Canary (disallow_deprecated=false) must draw deprecated item sprite");

    // Flip to TFS flags (disallow_deprecated=true, remap_tantugly=false) -> invalidates cache via view_key!
    Domain::RenderParityFlags tfs_flags{};
    tfs_flags.disallow_deprecated_items = true;
    tfs_flags.remap_tantugly_podium_ex = false;
    tr.setRenderParityFlags(tfs_flags);
    const uint64_t vk_tfs = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, 0, tfs_flags, true);
    const auto px_tfs = renderPair(*chunk, tr, rstate, vk_tfs, {}, false, ov);
    const auto p_pod_tfs = samplePx(px_tfs, 4 * 32 + 16, 1 * 32 + 16);
    const auto p_dep_tfs = samplePx(px_tfs, 6 * 32 + 16, 1 * 32 + 16);
    require(p_pod_tfs[0] == 220 && p_pod_tfs[1] == 40 && p_pod_tfs[2] == 220,
            "P0-05: TFS podium look_type_ex=35105 must render raw 35105 (magenta)");
    require(!(p_dep_tfs[0] == 200 && p_dep_tfs[1] == 40 && p_dep_tfs[2] == 40),
            "P0-15: TFS (disallow_deprecated=true) must replace deprecated OnTop with InvalidItem indicator");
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
    const auto *chunk = map.getChunk(0, 0, 7);

    // At t=250ms, zoom=1.0f -> frame 1 (blue)
    const uint64_t vk_hi = Rendering::ChunkRenderingStrategy::computeViewKey(vs);
    const auto px_hi = renderPair(
        *chunk, tr, rstate, vk_hi, Rendering::AnimationTicks::calculate(250, 0),
        true, {});
    const auto p_hi = samplePx(px_hi, 1 * 32 + 16, 1 * 32 + 16);
    require(p_hi[0] == 40 && p_hi[1] == 120 && p_hi[2] == 230,
            "Zoom=1.0 animated item at t=250ms must show frame 1 (blue)");

    // Drop zoom to 0.10f (< 0.20f) -> view_key changes -> cached & dynamic BOTH reset to frame 0 (red)!
    vs.zoom = 0.10f;
    const uint64_t vk_lo = Rendering::ChunkRenderingStrategy::computeViewKey(vs);
    require(vk_lo != vk_hi, "Zoom crossing threshold must invalidate view_key");
    const auto px_lo = renderPair(
        *chunk, tr, rstate, vk_lo, Rendering::AnimationTicks::calculate(250, 0),
        false, {});
    const auto p_lo = samplePx(px_lo, 1 * 32 + 16, 1 * 32 + 16);
    require(p_lo[0] == 200 && p_lo[1] == 40 && p_lo[2] == 40,
            "P2-01: Below zoom threshold, cached chunk must reset to frame 0 (red) matching dynamic");
  }

  // 3. P2-01: non-ground isBlockingMultiTileCommon in ground slot preserves ground_alpha with ghost_items=true
  {
    Domain::ChunkedMap map;
    map.getOrCreateTile(1, 2, 7)->emplaceGround(1571, cd.getItemTypeByServerId(1571));
    auto *cr_tile = map.getOrCreateTile(2, 1, 7);
    cr_tile->emplaceGround(100, cd.getItemTypeByServerId(100));
    cr_tile->setCreature(std::make_unique<Domain::Creature>("Dummy", 60, 2, false));

    Services::ViewSettings vs;
    vs.ghost_items = true;
    vs.show_creatures = true;
    vs.animate_items = false;
    vs.animate_creatures = false;
    Rendering::TileRenderer tr(batch, sm, &cd, &vs);
    Rendering::RenderState rstate(&cd);
    const auto *chunk = map.getChunk(0, 0, 7);
    const uint64_t vkey = Rendering::ChunkRenderingStrategy::computeViewKey(vs);
    const auto px = renderPair(*chunk, tr, rstate, vkey, {}, false, {});
    const auto p_rail = samplePx(px, 1 * 32 + 16, 2 * 32 + 16);
    // With full alpha=1.0 over black FBO, tan=(180,140,60); ghost_alpha=0.5 would halve to ~(90,70,30)
    require(p_rail[0] > 160 && p_rail[1] > 120,
            "P2-01: non-ground blocking multi-tile in ground slot must keep ground_alpha (opaque)");
  }

  // 4. Wave 3 merge hook: ViewSettings::use_wall_hook_fallback propagates through
  //    MapRenderer -> TileRenderer -> createWorkerClone -> TerrainPass & GhostFloorRenderer
  {
    Domain::ChunkedMap map;
    for (int16_t z : {int16_t(6), int16_t(7)}) {
      auto *t = map.getOrCreateTile(2, 2, z);
      t->emplaceGround(100, cd.getItemTypeByServerId(100));
      auto wall = std::make_unique<Domain::Item>(1050);
      wall->setType(cd.getItemTypeByServerId(1050));
      t->addItem(std::move(wall));
      auto hang = std::make_unique<Domain::Item>(1051);
      hang->setType(cd.getItemTypeByServerId(1051));
      t->addItem(std::move(hang));
    }

    Services::ViewSettings vs;
    vs.current_floor = 7;
    vs.zoom = 1.0f;
    vs.show_all_floors = true;
    vs.ghost_higher_floors = true;
    vs.animate_items = false;
    vs.animate_creatures = false;
    vs.use_wall_hook_fallback = true;

    Rendering::MapRenderer map_renderer(&cd, &sm);
    require(map_renderer.initialize(),
            "WallHookFallback: MapRenderer::initialize failed");
    map_renderer.setViewSettings(&vs);
    map_renderer.setCameraPosition(2.0f, 2.0f);
    require(map_renderer.getUseWallHookFallback() &&
                map_renderer.getTileRenderer().getUseWallHookFallback() &&
                map_renderer.getTileRenderer()
                    .createWorkerClone()
                    .getUseWallHookFallback(),
            "WallHookFallback: initial enabled state did not propagate");

    Rendering::RenderState mr_state(&cd);
    map_renderer.render(map, mr_state, 256, 256, {});
    glFinish();

    const auto parity = Domain::resolveFormatRules(
                            map.getFormatProfile(), nullptr,
                            map.getVersion().items_major_version,
                            map.getVersion().items_minor_version)
                            .toRenderParityFlags();
    const uint64_t vk_on = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, cd.getCatalogEpoch(), parity);
    const auto *c7_on = mr_state.chunk_cache.get(0, 0, 7);
    const auto *c6_on = mr_state.chunk_cache.get(0, 0, 6);
    require(c7_on && c7_on->valid && c7_on->view_key == vk_on &&
                c6_on && c6_on->valid && c6_on->view_key == vk_on,
            "WallHookFallback: TerrainPass/GhostFloorRenderer view_key mismatch when enabled");

    const auto *chunk7 = map.getChunk(0, 0, 7);
    Rendering::RenderState pair_state(&cd);
    const auto px_on = renderPairWith(*map_renderer.getSpriteBatch(), *chunk7,
                                      map_renderer.getTileRenderer(),
                                      pair_state, vk_on, {}, false, {});
    const auto p_on = samplePx(px_on, 2 * 32 + 16, 2 * 32 + 16);
    require(p_on[0] == 40 && p_on[1] == 220 && p_on[2] == 220,
            "WallHookFallback=true must render hooked-south cyan sprite");

    // Toggle ViewSettings::use_wall_hook_fallback live and re-render via MapRenderer
    vs.use_wall_hook_fallback = false;
    map_renderer.render(map, mr_state, 256, 256, {});
    glFinish();

    require(!map_renderer.getUseWallHookFallback() &&
                !map_renderer.getTileRenderer().getUseWallHookFallback() &&
                !map_renderer.getTileRenderer()
                     .createWorkerClone()
                     .getUseWallHookFallback(),
            "WallHookFallback: disabled toggle did not propagate to MapRenderer/TileRenderer/workerClone");

    const uint64_t vk_off = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, cd.getCatalogEpoch(), parity);
    require(vk_off != vk_on,
            "WallHookFallback: toggling ViewSettings must change computeViewKey");
    const auto *c7_off = mr_state.chunk_cache.get(0, 0, 7);
    const auto *c6_off = mr_state.chunk_cache.get(0, 0, 6);
    require(c7_off && c7_off->valid && c7_off->view_key == vk_off &&
                c6_off && c6_off->valid && c6_off->view_key == vk_off,
            "WallHookFallback: TerrainPass/GhostFloorRenderer did not invalidate view_key on disable");

    // Second frame with disabled fallback must not thrash cache between TerrainPass & GhostFloorRenderer
    const uint32_t c7_base = c7_off->base_instance;
    const uint32_t c6_base = c6_off->base_instance;
    map_renderer.render(map, mr_state, 256, 256, {});
    glFinish();
    require(mr_state.chunk_cache.get(0, 0, 7)->base_instance == c7_base &&
                mr_state.chunk_cache.get(0, 0, 6)->base_instance == c6_base,
            "WallHookFallback: TerrainPass & GhostFloorRenderer thrashed cache after toggle");

    const auto px_off = renderPairWith(*map_renderer.getSpriteBatch(), *chunk7,
                                       map_renderer.getTileRenderer(),
                                       pair_state, vk_off, {}, false, {});
    const auto p_off = samplePx(px_off, 2 * 32 + 16, 2 * 32 + 16);
    require(p_off[0] == 240 && p_off[1] == 220 && p_off[2] == 40,
            "WallHookFallback=false must render unhooked yellow sprite (cached == dynamic)");

    // Explicit MapRenderer::setUseWallHookFallback override must survive render()
    // even when ViewSettings::use_wall_hook_fallback has the opposite value.
    vs.use_wall_hook_fallback = true;
    map_renderer.setUseWallHookFallback(false);
    map_renderer.render(map, mr_state, 256, 256, {});
    glFinish();
    require(!map_renderer.getUseWallHookFallback() &&
                !map_renderer.getTileRenderer().getUseWallHookFallback(),
            "Explicit setUseWallHookFallback(false) was overwritten by ViewSettings in render()");
    const uint64_t vk_override_off = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, cd.getCatalogEpoch(), parity, false);
    require(mr_state.chunk_cache.get(0, 0, 7)->view_key == vk_override_off,
            "TerrainPass did not hash explicit setUseWallHookFallback(false) override");

    vs.use_wall_hook_fallback = false;
    map_renderer.setUseWallHookFallback(true);
    map_renderer.render(map, mr_state, 256, 256, {});
    glFinish();
    require(map_renderer.getUseWallHookFallback() &&
                map_renderer.getTileRenderer().getUseWallHookFallback(),
            "Explicit setUseWallHookFallback(true) was overwritten by ViewSettings in render()");

    // Clearing the override resumes tracking ViewSettings::use_wall_hook_fallback.
    map_renderer.clearUseWallHookFallbackOverride();
    map_renderer.render(map, mr_state, 256, 256, {});
    glFinish();
    require(!map_renderer.getUseWallHookFallback() &&
                !map_renderer.getTileRenderer().getUseWallHookFallback(),
            "clearUseWallHookFallbackOverride() must resume tracking ViewSettings");
  }

  // 5. TileRenderer clamp_empty_splash_to_water cached==dynamic parity across
  //    both fast path (no creatures) and 4-stage creature-bearing diagonal path.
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
    const auto *chunk = map.getChunk(0, 0, 7);

    // Crystal/strict Canary flags: ClampEmptySplashToWater enabled -> blue water (slot 1)
    Domain::RenderParityFlags clamp_flags{};
    clamp_flags.fluid_mapping = Domain::FluidMapping::Canary;
    clamp_flags.stack_quirks = Domain::StackOrderQuirks::ClampEmptySplashToWater;
    tr.setRenderParityFlags(clamp_flags);
    const uint64_t vk_clamp = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, 0, clamp_flags, true);
    const auto px_clamp = renderPair(*chunk, tr, rstate, vk_clamp, {}, false, {});
    const auto p_fast_clamp = samplePx(px_clamp, 1 * 32 + 16, 1 * 32 + 16);
    const auto p_diag_clamp = samplePx(px_clamp, 2 * 32 + 16, 3 * 32 + 16);
    require(p_fast_clamp[0] == 40 && p_fast_clamp[1] == 120 && p_fast_clamp[2] == 230,
            "TileRenderer fast path must clamp empty splash to water when flag is set");
    require(p_diag_clamp[0] == 40 && p_diag_clamp[1] == 120 && p_diag_clamp[2] == 230,
            "TileRenderer diagonal path must clamp empty splash to water when flag is set");

    // Standard flags (ClampEmptySplashToWater off): empty splash stays slot 0 (red)
    Domain::RenderParityFlags no_clamp_flags{};
    no_clamp_flags.fluid_mapping = Domain::FluidMapping::Canary;
    tr.setRenderParityFlags(no_clamp_flags);
    const uint64_t vk_no_clamp = Rendering::ChunkRenderingStrategy::computeViewKey(
        vs, false, 0, no_clamp_flags, true);
    require(vk_no_clamp != vk_clamp,
            "ClampEmptySplashToWater flag change must invalidate computeViewKey");
    const auto px_raw = renderPair(*chunk, tr, rstate, vk_no_clamp, {}, false, {});
    const auto p_fast_raw = samplePx(px_raw, 1 * 32 + 16, 1 * 32 + 16);
    const auto p_diag_raw = samplePx(px_raw, 2 * 32 + 16, 3 * 32 + 16);
    require(p_fast_raw[0] == 200 && p_fast_raw[1] == 40 && p_fast_raw[2] == 40,
            "TileRenderer fast path must keep empty splash slot 0 when clamp flag is off");
    require(p_diag_raw[0] == 200 && p_diag_raw[1] == 40 && p_diag_raw[2] == 40,
            "TileRenderer diagonal path must keep empty splash slot 0 when clamp flag is off");
  }

  std::cout << "[PASS] VisualParityGlCases (cached==dynamic, wall hook override, empty splash clamp)\n";
}

} // namespace VisualParityGlCases
