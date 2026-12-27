#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/Framebuffer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Passes/IngamePreviewTilePass.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorVisibilityCalculator.h"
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

namespace IngamePreviewParityGlCases {

template <typename SyntheticSpriteSourceT, typename RequireFn,
          typename ReadFboFn, typename SampleFn>
void runParityPreviewGlTests(RequireFn &&require, ReadFboFn &&readFbo,
                             SampleFn &&sampleTopDown) {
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
  splash_t.sprite_ids = {20, 21, 20, 20, 20, 20, 20, 20}; // slot 0 red, slot 1 blue water

  Domain::ItemType wall_no_hook{};
  wall_no_hook.server_id = 103; wall_no_hook.client_id = 103;
  wall_no_hook.flags = Domain::ItemFlag::AlwaysOnBottom;
  wall_no_hook.always_on_top_order = 2;
  wall_no_hook.sprite_ids = {10};

  Domain::ItemType hang_t{};
  hang_t.server_id = 104; hang_t.client_id = 104;
  hang_t.flags = Domain::ItemFlag::IsHangable;
  hang_t.pattern_x = 3;
  hang_t.sprite_ids = {23, 24, 24}; // px=0 yellow (unhooked), px=1/2 magenta (hooked)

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

  cd.getItemTypes() = {ground_t, dep_t, splash_t, wall_no_hook, hang_t,
                       common_elev, common_top, wall_red, wall_blue};
  cd.rebuildItemIndexes();
  cd.registerWallHookFallback(103u, 1u); // walls.xml fallback south (must be ignored in IngamePreview!)

  Rendering::SpriteBatch batch;
  require(batch.initialize(), "ParityGl: SpriteBatch::initialize failed");
  Rendering::IngamePreviewRenderer preview(batch, sm, &cd);
  Rendering::Framebuffer fbo;
  Rendering::AnimationTicks ticks{};
  Services::ViewSettings clean_vs =
      Rendering::IngamePreviewRenderer::makeCleanPreviewSettings();

  auto buildMap = [&](Domain::ServerFamily fam, bool use_attr_map) {
    Domain::ChunkedMap m;
    Domain::MapFormatProfile prof;
    prof.server_family = fam;
    prof.use_attribute_map = use_attr_map;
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
    require(fbo.resize(crop.fbo_width_px, crop.fbo_height_px), "ParityGl: FBO resize failed");
    fbo.bind();
    preview.renderGamePreview(m, st, clean_vs, 480, 352, ticks, false);
    fbo.unbind();
    const auto rgba = readFbo(fbo);
    return sampleTopDown(rgba, fbo.getWidth(), fbo.getHeight(),
                         (crop.virtual_center_x + (tx - 100)) * 32 + 16,
                         (crop.virtual_center_y + (ty - 100)) * 32 + 16);
  };

  // 1. P0-15 (TFS skips deprecated) + P1-27 (wall_hook_fallback=false -> yellow px=0)
  {
    auto map = buildMap(Domain::ServerFamily::Tfs, false);
    auto dep = std::make_unique<Domain::Item>(101);
    dep->setType(cd.getItemTypeByServerId(101));
    map.getTile(100, 100, 7)->addItem(std::move(dep));

    auto w = std::make_unique<Domain::Item>(103);
    w->setType(cd.getItemTypeByServerId(103));
    auto h = std::make_unique<Domain::Item>(104);
    h->setType(cd.getItemTypeByServerId(104));
    map.getTile(101, 100, 7)->addItem(std::move(w));
    map.getTile(101, 100, 7)->addItem(std::move(h));

    const auto p_dep = renderAndSample(map, 100, 100);
    require(p_dep[0] == 200 && p_dep[1] == 200 && p_dep[2] == 200,
            "P0-15: TFS IngamePreview must skip deprecated item so ground shows through");

    const auto p_hang = renderAndSample(map, 101, 100);
    require(p_hang[0] == 240 && p_hang[1] == 210 && p_hang[2] == 30,
            "P1-27: IngamePreview must disable wall_hook_fallback (render unhooked yellow px=0)");
  }

  // 2. P1-06: Canary strict (use_attribute_map=false) clamps empty splash (0) -> blue water (1)
  {
    auto map = buildMap(Domain::ServerFamily::Canary, false);
    auto sp = std::make_unique<Domain::Item>(102, 0u);
    sp->setType(cd.getItemTypeByServerId(102));
    map.getTile(100, 100, 7)->addItem(std::move(sp));

    const auto p_sp = renderAndSample(map, 100, 100);
    require(p_sp[0] == 30 && p_sp[1] == 120 && p_sp[2] == 240,
            "P1-06: Canary strict IngamePreview must clamp empty splash (0) to water (blue)");
  }

  // 3. P1-01: LifoEqualTopOrderHint reverses equal-order walls [wall_red, wall_blue]
  {
    auto map = buildMap(Domain::ServerFamily::Tfs, false);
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
    require(fbo.resize(crop.fbo_width_px, crop.fbo_height_px), "ParityGl: FBO resize failed");

    auto runPassWith = [&](Domain::RenderParityFlags flags) {
      pass.setRenderParityFlags(flags);
      pass.beginFrame();
      const glm::mat4 mvp = glm::ortho(
          0.0f, static_cast<float>(crop.fbo_width_px),
          static_cast<float>(crop.fbo_height_px), 0.0f, -1.0f, 1.0f);
      fbo.bind();
      glViewport(0, 0, crop.fbo_width_px, crop.fbo_height_px);
      glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT);
      batch.begin(mvp);
      Rendering::IngamePreviewTilePass::FloorPassParams fp{
          .z = 7, .cam_x = 100, .cam_y = 100, .cam_z = 7,
          .virtual_center_x = crop.virtual_center_x,
          .virtual_center_y = crop.virtual_center_y,
          .min_gx = 0, .min_gy = 0,
          .max_gx = crop.draw_w_tiles - 1, .max_gy = crop.draw_h_tiles - 1,
      };
      pass.renderFloor(map, st, fp, ticks);
      batch.end(sm.getAtlasManager());
      fbo.unbind();
      const auto rgba = readFbo(fbo);
      return sampleTopDown(rgba, fbo.getWidth(), fbo.getHeight(),
                           crop.virtual_center_x * 32 + 16,
                           crop.virtual_center_y * 32 + 16);
    };

    Domain::RenderParityFlags fifo_flags{};
    const auto p_fifo = runPassWith(fifo_flags);
    require(p_fifo[0] == 30 && p_fifo[1] == 120 && p_fifo[2] == 240,
            "Standard FIFO must draw wall_blue on top of wall_red");

    Domain::RenderParityFlags lifo_flags{};
    lifo_flags.stack_quirks = Domain::StackOrderQuirks::LifoEqualTopOrderHint;
    const auto p_lifo = runPassWith(lifo_flags);
    require(p_lifo[0] == 230 && p_lifo[1] == 30 && p_lifo[2] == 30,
            "LifoEqualTopOrderHint must draw wall_red on top of wall_blue");

    // 4. Production wiring: ViewSettings::lifo_equal_top_order_hint flows live
    //    through IngamePreviewRenderer -> IngamePreviewTilePass on TFS maps
    //    without any parity_flags_override (and leaves Canary maps unaffected).
    auto renderWithViewSettings = [&](const Domain::ChunkedMap &m,
                                      const Services::ViewSettings &vs) {
      Domain::GamePreviewState pst;
      pst.viewport = {15, 11};
      pst.floor_fade = {0, 50};
      pst.lighting_enabled = false;
      pst.locked_pos = {100, 100, 7};
      const auto pcrop = preview.computeGeometry(pst.viewport, 480, 352);
      require(fbo.resize(pcrop.fbo_width_px, pcrop.fbo_height_px),
              "ParityGl: FBO resize failed");
      fbo.bind();
      preview.renderGamePreview(m, pst, vs, 480, 352, ticks, false);
      fbo.unbind();
      const auto rgba = readFbo(fbo);
      return sampleTopDown(rgba, fbo.getWidth(), fbo.getHeight(),
                           pcrop.virtual_center_x * 32 + 16,
                           pcrop.virtual_center_y * 32 + 16);
    };

    Services::ViewSettings vs_lifo = clean_vs;
    vs_lifo.lifo_equal_top_order_hint = false;
    const auto p_prod_fifo = renderWithViewSettings(map, vs_lifo);
    require(p_prod_fifo[0] == 30 && p_prod_fifo[1] == 120 && p_prod_fifo[2] == 240,
            "Production IngamePreview with lifo_equal_top_order_hint=false must draw wall_blue on top");

    vs_lifo.lifo_equal_top_order_hint = true;
    const auto p_prod_lifo = renderWithViewSettings(map, vs_lifo);
    require(p_prod_lifo[0] == 230 && p_prod_lifo[1] == 30 && p_prod_lifo[2] == 30,
            "Production IngamePreview with lifo_equal_top_order_hint=true must draw wall_red on top on TFS");

    // Canary map must NOT apply TFS LIFO hint even when ViewSettings toggle is true.
    auto canary_map = buildMap(Domain::ServerFamily::Canary, true);
    auto c_wr = std::make_unique<Domain::Item>(107);
    c_wr->setType(cd.getItemTypeByServerId(107));
    auto c_wb = std::make_unique<Domain::Item>(108);
    c_wb->setType(cd.getItemTypeByServerId(108));
    canary_map.getTile(100, 100, 7)->addItem(std::move(c_wr));
    canary_map.getTile(100, 100, 7)->addItem(std::move(c_wb));
    const auto p_canary_lifo = renderWithViewSettings(canary_map, vs_lifo);
    require(p_canary_lifo[0] == 30 && p_canary_lifo[1] == 120 && p_canary_lifo[2] == 240,
            "Canary map must remain FIFO even when ViewSettings::lifo_equal_top_order_hint=true");

    // Direct IngamePreviewTilePass::setViewSettings() propagates toggle without override.
    pass.clearRenderParityFlagsOverride();
    pass.setViewSettings(&vs_lifo);
    pass.beginFrame();
    const glm::mat4 mvp_direct = glm::ortho(
        0.0f, static_cast<float>(crop.fbo_width_px),
        static_cast<float>(crop.fbo_height_px), 0.0f, -1.0f, 1.0f);
    fbo.bind();
    glViewport(0, 0, crop.fbo_width_px, crop.fbo_height_px);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    batch.begin(mvp_direct);
    Rendering::IngamePreviewTilePass::FloorPassParams direct_fp{
        .z = 7, .cam_x = 100, .cam_y = 100, .cam_z = 7,
        .virtual_center_x = crop.virtual_center_x,
        .virtual_center_y = crop.virtual_center_y,
        .min_gx = 0, .min_gy = 0,
        .max_gx = crop.draw_w_tiles - 1, .max_gy = crop.draw_h_tiles - 1,
    };
    pass.renderFloor(map, st, direct_fp, ticks);
    batch.end(sm.getAtlasManager());
    fbo.unbind();
    require(Domain::hasFlag(pass.getActiveRenderParityFlags().stack_quirks,
                            Domain::StackOrderQuirks::LifoEqualTopOrderHint),
            "IngamePreviewTilePass::setViewSettings must activate LifoEqualTopOrderHint on TFS");
    const auto p_direct_lifo = sampleTopDown(
        readFbo(fbo), fbo.getWidth(), fbo.getHeight(),
        crop.virtual_center_x * 32 + 16, crop.virtual_center_y * 32 + 16);
    require(p_direct_lifo[0] == 230 && p_direct_lifo[1] == 30 && p_direct_lifo[2] == 30,
            "IngamePreviewTilePass::setViewSettings must render wall_red on top on TFS");
  }

  std::cout << "[PASS] IngamePreview GL parity rules (deprecated, LIFO production wiring, empty splash, wall hooks)\n";
}

} // namespace IngamePreviewParityGlCases
