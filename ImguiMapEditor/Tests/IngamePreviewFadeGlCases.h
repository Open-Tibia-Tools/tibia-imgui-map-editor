#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/Framebuffer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewPathfinder.h"
#include "Services/GamePreview/PreviewPlayerSimulator.h"
#include "Services/ViewSettings.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <glad/glad.h>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace IngamePreviewFadeCases {

template <typename RequireFn>
void runFramebufferResizeGuards(RequireFn &&require) {
  MapEditor::Rendering::Framebuffer draw_fbo;
  MapEditor::Rendering::Framebuffer read_fbo;
  MapEditor::Rendering::Framebuffer target_fbo;
  require(draw_fbo.resize(64, 64) && read_fbo.resize(64, 64),
          "Guard helper FBO resize failed");

  // Bind distinct draw and read framebuffers, then resize a third FBO.
  draw_fbo.bind();
  GLint expected_draw = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &expected_draw);
  read_fbo.bind();
  GLint expected_read = 0;
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &expected_read);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(expected_draw));
  glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(expected_read));
  require(expected_draw != 0 && expected_read != 0 &&
              expected_draw != expected_read,
          "Expected distinct draw/read FBO bindings");

  require(target_fbo.resize(96, 96), "Target FBO initial resize failed");
  GLint got_draw = -1, got_read = -1;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &got_draw);
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &got_read);
  require(got_draw == expected_draw && got_read == expected_read,
          "Framebuffer::resize must preserve distinct draw & read bindings");

  // Failed resize (0x0) must also preserve bindings.
  require(!target_fbo.resize(0, 0), "0x0 resize must fail cleanly");
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &got_draw);
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &got_read);
  require(got_draw == expected_draw && got_read == expected_read,
          "Failed Framebuffer::resize must preserve draw & read bindings");

  // Self-resize while bound must never rebind a deleted FBO name.
  target_fbo.bind();
  require(target_fbo.resize(128, 128), "Self-resize must succeed");
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &got_draw);
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &got_read);
  require(got_draw == 0 && got_read == 0,
          "Self-resize of bound FBO must unbind to 0 instead of deleted handle");
  require(glGetError() == GL_NO_ERROR,
          "GL error during Framebuffer::resize guard checks");
  std::cout << "[PASS] Framebuffer::resize preserves draw/read FBO & handles self-resize\n";
}

template <typename SpriteSourceT, typename RequireFn, typename ReadFboFn,
          typename SampleTopDownFn, typename CountDiffsFn>
void runFadeAlphaAndOverlayIsolation(RequireFn &&require, ReadFboFn &&readFbo,
                                     SampleTopDownFn &&sampleTopDown,
                                     CountDiffsFn &&countDiffs) {
  using namespace MapEditor;

  auto src = std::make_shared<SpriteSourceT>();
  src->add(20, 140, 140, 140, 255); // floor 7 neutral gray
  src->add(21, 200, 100, 60, 255);  // floor 6 & 5 warm roof
  src->add(22, 200, 40, 40, 128);   // semi-transparent red (a ~= 0.5)
  src->add(23, 40, 200, 40, 128);   // semi-transparent green (a ~= 0.5)

  Services::SpriteManager sm(src, true);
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
  // Stacked semi-transparent sprites on (99, 98, 6) over gray floor 7 at (98, 97, 7),
  // with no floor-5 roof above at (100, 99, 5).
  auto *semi_tile = fade_map.getOrCreateTile(99, 98, 6);
  auto sr = std::make_unique<Domain::Item>(142); sr->setType(&semi_red);
  auto sg = std::make_unique<Domain::Item>(143); sg->setType(&semi_green);
  semi_tile->addItem(std::move(sr));
  semi_tile->addItem(std::move(sg));

  Rendering::SpriteBatch batch;
  require(batch.initialize(), "SpriteBatch::initialize failed");
  Rendering::IngamePreviewRenderer preview(batch, sm, nullptr);
  Rendering::Framebuffer fbo;
  Rendering::AnimationTicks ticks{};
  Services::ViewSettings clean_vs;

  Domain::GamePreviewState fstate;
  fstate.viewport = {15, 11};
  fstate.floor_fade = {500, 50};
  fstate.lighting_enabled = false;
  fstate.locked_pos = {96, 96, 7};

  const auto c_fade = preview.computeGeometry(fstate.viewport, 480, 352);
  require(fbo.resize(c_fade.fbo_width_px, c_fade.fbo_height_px), "Fade FBO resize failed");

  // 1. Overlay isolation: dirty SpriteBatch overlay_uniforms must NOT tint pixels
  //    AND must be restored afterward.
  batch.setOverlayUniforms(Rendering::RenderOverlayUniforms::clean());
  fbo.bind();
  preview.renderGamePreview(fade_map, fstate, clean_vs, 480, 352, ticks, false, 0);
  fbo.unbind();
  const auto px_clean_ov = readFbo(fbo);

  Rendering::RenderOverlayUniforms dirty_ov;
  dirty_ov.show_houses = true;
  dirty_ov.show_blocking = true;
  dirty_ov.show_technical_items = true;
  dirty_ov.show_towns = true;
  dirty_ov.current_house_id = 7;
  batch.setOverlayUniforms(dirty_ov);
  fbo.bind();
  preview.renderGamePreview(fade_map, fstate, clean_vs, 480, 352, ticks, false, 0);
  fbo.unbind();
  const auto px_dirty_ov = readFbo(fbo);
  require(countDiffs(px_clean_ov, px_dirty_ov) == 0,
          "Dirty SpriteBatch overlay_uniforms leaked into IngamePreviewRenderer pixels");
  require(batch.getOverlayUniforms().show_houses &&
              batch.getOverlayUniforms().show_blocking &&
              batch.getOverlayUniforms().current_house_id == 7,
          "IngamePreviewRenderer must restore caller SpriteBatch overlay_uniforms");
  batch.setOverlayUniforms(Rendering::RenderOverlayUniforms::clean());

  // 2. Multi-floor opaque fade at alpha = 0.50: strict lerp, zero additive brightening.
  fstate.locked_pos = {97, 97, 7};
  fbo.bind();
  preview.renderGamePreview(fade_map, fstate, clean_vs, 480, 352, ticks, false, 50);
  fbo.unbind();

  fstate.locked_pos = {99, 99, 7}; // triggers first_vis 0 -> 7
  fbo.bind();
  preview.renderGamePreview(fade_map, fstate, clean_vs, 480, 352, ticks, false, 100);
  fbo.unbind();

  fbo.bind();
  preview.renderGamePreview(fade_map, fstate, clean_vs, 480, 352, ticks, false, 350);
  fbo.unbind();
  const auto px_mid = readFbo(fbo);
  // Tile (102, 102, 7) covered by (103, 103, 6) AND (104, 104, 5):
  //   base=(140,140,140) -> over z=6(0.5)=(170,120,100) -> over z=5(0.5)=(185,110,80)
  const auto p_mid = sampleTopDown(
      px_mid, fbo.getWidth(), fbo.getHeight(),
      (c_fade.virtual_center_x + 3) * 32 + 16,
      (c_fade.virtual_center_y + 3) * 32 + 16);
  require(std::abs(int(p_mid[0]) - 185) <= 4 &&
              std::abs(int(p_mid[1]) - 110) <= 4 &&
              std::abs(int(p_mid[2]) - 80) <= 4,
          "Multi-floor fade at alpha=0.5 must lerp to ~(185,110,80), got (" +
              std::to_string(p_mid[0]) + "," + std::to_string(p_mid[1]) + "," +
              std::to_string(p_mid[2]) + ")");

  // 3. Semi-transparent stacked sprites inside floor_fade_fbo_ (Porter-Duff over):
  //    On (99, 98, 6) -> screen offset from cam(99,99) is (-1, -2):
  //    In floor_fade_fbo_: red(200,40,40, a=0.502) then green(40,200,40, a=0.502):
  //      premul rgb ~= (70.1, 110.4, 30.1), a ~= 0.752
  //    Composite with uAlpha=0.5 over gray(140,140,140):
  //      out = 0.5*premul + (1 - 0.5*0.752)*140 ~= (122.4, 142.6, 102.4)
  const auto p_semi = sampleTopDown(
      px_mid, fbo.getWidth(), fbo.getHeight(),
      (c_fade.virtual_center_x - 1) * 32 + 16,
      (c_fade.virtual_center_y - 2) * 32 + 16);
  require(std::abs(int(p_semi[0]) - 122) <= 6 &&
              std::abs(int(p_semi[1]) - 143) <= 6 &&
              std::abs(int(p_semi[2]) - 102) <= 6,
          "Semi-transparent premultiplied fade accumulation mismatch, got (" +
              std::to_string(p_semi[0]) + "," + std::to_string(p_semi[1]) + "," +
              std::to_string(p_semi[2]) + ")");
  require(glGetError() == GL_NO_ERROR, "GL error in fade alpha/overlay tests");
  std::cout << "[PASS] Multi-floor fade FBO alpha compositing, semi-transparent stacking & overlay isolation\n";
}

template <typename SpriteSourceT, typename RequireFn, typename ReadFboFn,
          typename SampleTopDownFn>
void runLitMultiFloorFadeParity(RequireFn &&require, ReadFboFn &&readFbo,
                                SampleTopDownFn &&sampleTopDown) {
  using namespace MapEditor;

  auto src = std::make_shared<SpriteSourceT>();
  src->add(10, 220, 220, 220, 255); // white ground
  src->add(13, 255, 180, 40, 255);  // torch

  Services::SpriteManager sm(src, true);
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");
  require(sm.preloadSprite(10) != nullptr && sm.preloadSprite(13) != nullptr,
          "preloadSprite failed");
  sm.syncLUTWithAtlas();

  Domain::ItemType white_g, torch_t;
  white_g.server_id = 100; white_g.client_id = 100; white_g.group = Domain::ItemGroup::Ground;
  white_g.flags = Domain::ItemFlag::FullTile; white_g.sprite_ids = {10};
  torch_t.server_id = 103; torch_t.client_id = 103; torch_t.light_level = 8;
  torch_t.light_color = 215; torch_t.sprite_ids = {13};

  // 3-floor lit building: floor 7 torch-lit interior, dark opaque roofs on z=6 and z=5.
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
  require(batch.initialize(), "SpriteBatch::initialize failed");
  Rendering::IngamePreviewRenderer preview(batch, sm, nullptr);
  Rendering::Framebuffer fbo;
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
  require(fbo.resize(crop.fbo_width_px, crop.fbo_height_px), "Lit fade FBO resize failed");

  auto renderAndSample = [&](int64_t t_ms, int off_x, int off_y) {
    fbo.bind();
    preview.renderGamePreview(lit_map, st, clean_vs, 480, 352, ticks, false, t_ms);
    fbo.unbind();
    return sampleTopDown(readFbo(fbo), fbo.getWidth(), fbo.getHeight(),
                         (crop.virtual_center_x + off_x) * 32 + 16,
                         (crop.virtual_center_y + off_y) * 32 + 16);
  };

  // Steady outside: dark roof over torch at (102,102,7) -> offset (+6,+6).
  const auto p_steady = renderAndSample(0, 6, 6);
  require(p_steady[0] < 15, "Steady dark roof must block indoor torch, got r=" + std::to_string(p_steady[0]));

  // Walk smoothly into coverage: (96,96) -> (97,97) -> (99,99) triggers z=6 & z=5 fade-out.
  st.locked_pos = {97, 97, 7};
  (void)renderAndSample(50, 5, 5);
  st.locked_pos = {99, 99, 7};
  (void)renderAndSample(100, 3, 3);

  // High-refresh-rate frame 1: t=104 (4/500ms -> alpha=0.992 >= 0.99!).
  // Must stay dark (no [0.99, 1.0) threshold flash!).
  const auto p_240hz = renderAndSample(104, 3, 3);
  require(p_240hz[0] < 20,
          "240Hz frame-1 fade-out (alpha=0.992) must not flash bright, got r=" +
              std::to_string(p_240hz[0]));

  // Mid-fade: t=350 (alpha=0.50 on both z=6 and z=5):
  //   lit z=7 (~220) -> over dark z=6(0.5) (~110) -> over dark z=5(0.5) (~55).
  const auto p_mid = renderAndSample(350, 3, 3);
  require(p_mid[0] >= 35 && p_mid[0] <= 80,
          "3-floor lit fade-out mid (alpha=0.50) must be smoothly shaded ~55, got r=" +
              std::to_string(p_mid[0]));

  // Completed fade-out: t=700 (alpha=0.0): fully lit interior.
  const auto p_inside = renderAndSample(700, 3, 3);
  require(p_inside[0] > 180,
          "Completed fade-out must reveal lit interior, got r=" + std::to_string(p_inside[0]));

  // Step back out: (99,99) -> (97,97) at t=800 -> fade-in (0.0 -> 1.0).
  st.locked_pos = {97, 97, 7};
  (void)renderAndSample(800, 5, 5);

  // Fade-in start: t=810 (alpha=0.02): must stay bright (no instant black snap!).
  const auto p_fadein_start = renderAndSample(810, 5, 5);
  require(p_fadein_start[0] > 165,
          "Fade-in start (alpha=0.02) must not snap interior to black, got r=" +
              std::to_string(p_fadein_start[0]));

  require(glGetError() == GL_NO_ERROR, "GL error in 3-floor lit fade tests");
  std::cout << "[PASS] 3-floor lit fade (240Hz alpha=0.992, mid-fade, fade-in) smooth without flash/snap\n";
}

// Verifies that toggling a wall lamp via PreviewPlayerSimulator immediately updates
// GPU dynamic lighting in PreviewLightMap, and swimming renders the swim lookType sprite.
template <typename SpriteSourceT, typename RequireFn, typename ReadFboFn,
          typename SampleTopDownFn>
void runLightToggleAndSwimmingGl(RequireFn &&require, ReadFboFn &&readFbo,
                                 SampleTopDownFn &&sampleTopDown) {
  using namespace MapEditor;

  auto src = std::make_shared<SpriteSourceT>();
  src->add(10, 220, 220, 220); // white stone ground
  src->add(11, 70, 70, 70);    // unlit wall lamp
  src->add(12, 255, 220, 120); // lit wall lamp
  src->add(13, 30, 110, 220);  // shallow water
  src->add(14, 220, 40, 220);  // normal player outfit (magenta)
  src->add(15, 40, 230, 210);  // swimming outfit 267 (cyan)

  Services::SpriteManager sm(src, true);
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
  require(batch.initialize(), "SpriteBatch::initialize failed");
  Rendering::IngamePreviewRenderer preview(batch, sm, &cd);
  Rendering::Framebuffer fbo;
  Rendering::AnimationTicks ticks{};
  const Services::ViewSettings clean_vs =
      Rendering::IngamePreviewRenderer::makeCleanPreviewSettings();

  Domain::GamePreviewState st;
  st.viewport = {15, 11};
  st.floor_fade = {0, 50};
  st.lighting_enabled = true;
  st.server_light = {0, 215}; // pitch black night
  st.client_ambient_percent = 0;
  st.locked_pos = {100, 100, 7};
  st.player.pos = {100, 100, 7};
  st.player.spawned = true;
  st.player.outfit.lookType = 128;
  st.player.light.preset = Domain::PlayerLightConfig::Preset::Off;

  const auto geom = preview.computeGeometry(st.viewport, 480, 352);
  require(fbo.resize(geom.fbo_width_px, geom.fbo_height_px), "FBO resize failed");

  auto sampleAt = [&](int dx_tile, int dy_tile, bool show_player) {
    fbo.bind();
    const auto crop = preview.renderGamePreview(map, st, clean_vs, 480, 352, ticks, show_player);
    fbo.unbind();
    return sampleTopDown(readFbo(fbo), fbo.getWidth(), fbo.getHeight(),
                         (crop.virtual_center_x + dx_tile) * 32 + 16,
                         (crop.virtual_center_y + dy_tile) * 32 + 16);
  };

  // 1) Lamp OFF in pitch black -> adjacent ground (102,100) is dark.
  const auto p_dark = sampleAt(2, 0, false);
  require(p_dark[0] < 20, "Dark room with unlit lamp must stay dark, got r=" + std::to_string(p_dark[0]));

  // 2) RMB toggles lamp ON -> dynamic PreviewLightMap illuminates (102,100)!
  require(Services::GamePreview::PreviewPlayerSimulator::executeRmbActionNow(
              st, {101, 100, 7}, map, &cd),
          "RMB lamp toggle ON failed");
  const auto p_lit = sampleAt(2, 0, false);
  require(p_lit[0] > 120, "Lit wall lamp must brighten adjacent tile via PreviewLightMap, got r=" +
                              std::to_string(p_lit[0]));

  // 3) RMB toggles lamp OFF again -> back to pitch black!
  require(Services::GamePreview::PreviewPlayerSimulator::executeRmbActionNow(
              st, {101, 100, 7}, map, &cd),
          "RMB lamp toggle OFF failed");
  const auto p_dark_again = sampleAt(2, 0, false);
  require(p_dark_again[0] < 20,
          "Extinguished wall lamp must darken room again, got r=" + std::to_string(p_dark_again[0]));

  // 4) Step South into shallow water (100,101) -> GPU renders cyan swimming sprite (267)!
  st.lighting_enabled = false;
  const auto p_dry = sampleAt(0, 0, true);
  require(p_dry[0] > 180 && p_dry[1] < 60 && p_dry[2] > 180,
          "Dry land player must render normal magenta outfit (128)");
  require(Services::GamePreview::PreviewPlayerSimulator::requestStep(
              st, Services::GamePreview::DIR_SOUTH, map, &cd, 1098),
          "Step into shallow water failed");
  Services::GamePreview::PreviewPlayerSimulator::update(st, map, &cd, 1098, 2000);
  const auto p_swim = sampleAt(0, 0, true);
  require(p_swim[0] < 60 && p_swim[1] > 190 && p_swim[2] > 180,
          "Swimming player must render cyan swimming outfit (267)");

  require(glGetError() == GL_NO_ERROR, "GL error in light toggle & swimming test");
  std::cout << "[PASS] GPU light toggle (PreviewLightMap) & swimming outfit rendering\n";
}

} // namespace IngamePreviewFadeCases
