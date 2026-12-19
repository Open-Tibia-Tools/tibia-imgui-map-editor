#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/LightingSettings.h"
#include "Rendering/Light/LightColorPalette.h"
#include "Rendering/Light/LightGatherer.h"
#include "Rendering/Light/PreviewLightMap.h"
#include "Rendering/Passes/IngameFloorFade.h"
#include "Rendering/Visibility/FloorVisibilityCalculator.h"
#include "Services/ClientDataService.h"
#include "Services/LightingPolicy.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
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
  auto item = std::make_unique<Domain::Item>(static_cast<uint16_t>(type.server_id));
  item->setType(&type);
  return item;
}

void testPaletteAndPreviewLightMapFalloff() {
  uint8_t r = 0, g = 0, b = 0;
  Rendering::LightColorPalette::from8bit(0, r, g, b);
  require(r == 0 && g == 0 && b == 0, "Palette index 0 must be black");
  Rendering::LightColorPalette::from8bit(180, r, g, b);
  require(r == 255 && g == 0 && b == 0, "Palette index 180 must be pure red");
  Rendering::LightColorPalette::from8bit(30, r, g, b);
  require(r == 0 && g == 255 && b == 0, "Palette index 30 must be pure green");
  Rendering::LightColorPalette::from8bit(5, r, g, b);
  require(r == 0 && g == 0 && b == 255, "Palette index 5 must be pure blue");
  Rendering::LightColorPalette::from8bit(215, r, g, b);
  require(r == 255 && g == 255 && b == 255, "Palette index 215 must be white");
  Rendering::LightColorPalette::from8bit(216, r, g, b);
  require(r == 0 && g == 0 && b == 0, "Palette index >=216 must clamp to black");

  // Euclidean falloff clamp((-d + r) * 0.2f, 0, 1) + per-channel max
  Rendering::PreviewLightMap lmap;
  lmap.beginFrame(16, 16, 32, 0, 215);
  lmap.addLight(5.0f * 32.0f + 16.0f, 5.0f * 32.0f + 16.0f, 7, 180); // red
  lmap.addLight(7.0f * 32.0f + 16.0f, 5.0f * 32.0f + 16.0f, 7, 30);  // green
  lmap.resolvePixels();

  lmap.getTexelRGB(5, 5, r, g, b);
  const uint8_t exp_g_d2 = static_cast<uint8_t>(std::clamp((-2.0f + 7.0f) * 0.2f, 0.0f, 1.0f) * 255.0f);
  require(r == 255 && std::abs(int(g) - int(exp_g_d2)) <= 1 && b == 0,
          "Per-channel max at red center (5,5) mismatch");

  lmap.getTexelRGB(6, 5, r, g, b);
  const uint8_t exp_d1 = static_cast<uint8_t>(std::clamp((-1.0f + 7.0f) * 0.2f, 0.0f, 1.0f) * 255.0f);
  require(std::abs(int(r) - int(exp_d1)) <= 1 &&
              std::abs(int(g) - int(exp_d1)) <= 1 && b == 0,
          "Midpoint (6,5) should max red and green equally");

  lmap.getTexelRGB(5, 10, r, g, b);
  const uint8_t exp_r_d5 = static_cast<uint8_t>(std::clamp((-5.0f + 7.0f) * 0.2f, 0.0f, 1.0f) * 255.0f);
  const float d_green = std::sqrt(4.0f + 25.0f);
  const uint8_t exp_g_d5 = static_cast<uint8_t>(std::clamp((-d_green + 7.0f) * 0.2f, 0.0f, 1.0f) * 255.0f);
  require(std::abs(int(r) - int(exp_r_d5)) <= 1 &&
              std::abs(int(g) - int(exp_g_d5)) <= 1 && b == 0,
          "Euclidean falloff at (5,10) mismatch");

  lmap.getTexelRGB(14, 14, r, g, b);
  require(r == 0 && g == 0 && b == 0, "Far texel outside light radius must remain ambient");
  std::cout << "[PASS] LightColorPalette corners & PreviewLightMap Euclidean falloff + max\n";
}

void testLightingPolicy() {
  using namespace Services;
  // Surface uses server light
  auto surf = computeEffectiveAmbient(7, Domain::WorldLight{40, 206}, 0);
  require(surf.intensity == 40 && surf.color == 206 && surf.is_dark,
          "Surface ambient should use server light");

  // Underground ignores server light and uses {0, 215}
  auto under = computeEffectiveAmbient(8, Domain::WorldLight{250, 206}, 0);
  require(under.intensity == 0 && under.color == 215 && under.is_dark,
          "Underground z>7 must ignore server light and use {0, 215}");

  // Client ambient slider takes max(clientMin, server) preserving color
  auto lifted = computeEffectiveAmbient(7, Domain::WorldLight{40, 206}, 50);
  require(lifted.intensity == 127 && lifted.color == 206 && lifted.is_dark,
          "Client ambient 50% must lift 40->127 preserving color 206");
  auto kept = computeEffectiveAmbient(7, Domain::WorldLight{180, 206}, 50);
  require(kept.intensity == 180 && kept.color == 206 && kept.is_dark,
          "Higher server intensity must win over lower client ambient");

  // >= 250 sets is_dark = false
  auto day = computeEffectiveAmbient(7, Domain::WorldLight{250, 215}, 0);
  require(!day.is_dark && day.intensity == 250, "Intensity 250 must set is_dark=false");
  auto full_slider = computeEffectiveAmbient(8, Domain::WorldLight{0, 215}, 100);
  require(!full_slider.is_dark && full_slider.intensity == 255,
          "100% client ambient underground must set is_dark=false");

  // Player light presets + dark aura fallback
  Domain::PlayerLightConfig cfg;
  cfg.preset = Domain::PlayerLightConfig::Preset::Off;
  require(computeEffectivePlayerLight(7, {250, 215}, cfg) == Domain::WorldLight{0, 215},
          "Off in bright surface must return {0, 215}");
  require(computeEffectivePlayerLight(7, {63, 206}, cfg) == Domain::WorldLight{2, 215},
          "Off in dark surface (<64) must return dark aura {2, 215}");
  require(computeEffectivePlayerLight(8, {250, 215}, cfg) == Domain::WorldLight{2, 215},
          "Off underground (z>7) must return dark aura {2, 215}");

  cfg.preset = Domain::PlayerLightConfig::Preset::UtevoLux;
  require(computeEffectivePlayerLight(7, {40, 215}, cfg) == Domain::WorldLight{6, 215},
          "UtevoLux mismatch");
  cfg.preset = Domain::PlayerLightConfig::Preset::UtevoGranLux;
  require(computeEffectivePlayerLight(7, {40, 215}, cfg) == Domain::WorldLight{8, 215},
          "UtevoGranLux mismatch");
  cfg.preset = Domain::PlayerLightConfig::Preset::UtevoVisLux;
  require(computeEffectivePlayerLight(7, {40, 215}, cfg) == Domain::WorldLight{9, 215},
          "UtevoVisLux mismatch");
  cfg.preset = Domain::PlayerLightConfig::Preset::Torch;
  require(computeEffectivePlayerLight(7, {40, 215}, cfg) == Domain::WorldLight{7, 206},
          "Torch mismatch");
  cfg.preset = Domain::PlayerLightConfig::Preset::Custom;
  cfg.custom_intensity = 10;
  cfg.custom_color = 180;
  require(computeEffectivePlayerLight(7, {40, 215}, cfg) == Domain::WorldLight{10, 180},
          "Custom player light mismatch");
  std::cout << "[PASS] LightingPolicy effective ambient & player light presets + dark aura\n";
}

void testPreviewLightMapResetShadeAndBarrier() {
  uint8_t r = 0, g = 0, b = 0;
  Rendering::PreviewLightMap lmap;
  lmap.beginFrame(8, 8, 32, 0, 215);

  // Lower-floor red torch at (3,3)
  lmap.addLight(3.0f * 32.0f + 16.0f, 3.0f * 32.0f + 16.0f, 6, 180);

  // Simulate opaque roof at (3,3) calling resetShade, opening at (4,3) un-reset,
  // and fading-out roof at (2,3) skipping resetShade.
  lmap.resetShade(3, 3);

  // Upper-floor green torch added after resetShade at (3,3) must survive barrier.
  lmap.addLight(3.0f * 32.0f + 16.0f, 3.0f * 32.0f + 16.0f, 6, 30);
  lmap.resolvePixels();

  lmap.getTexelRGB(3, 3, r, g, b);
  require(r == 0 && g == 255 && b == 0,
          "Covered roof texel (3,3) must block lower red light and keep upper green light");
  lmap.getTexelRGB(4, 3, r, g, b);
  require(r > 180 && g > 180,
          "Open texel (4,3) must receive both lower red and upper green light");
  lmap.getTexelRGB(2, 3, r, g, b);
  require(r > 180 && g > 180,
          "Texel (2,3) skipping resetShade (FADE_OUT roof) must retain lower red light");
  std::cout << "[PASS] PreviewLightMap resetShade occlusion, fade-out skip & addLight barrier\n";
}

void testLightGathererOffsetsAndLayers() {
  using Rendering::LightGatherer;
  require(LightGatherer::floorOffsetTiles(5, 5) == 2, "Single-floor z=5 offset must be 2");
  require(LightGatherer::floorOffsetTiles(5, 7) == 0, "Multi-floor z=7 offset must be 0");
  require(LightGatherer::floorOffsetTiles(5, 6) == 1, "Multi-floor z=6 offset must be 1");
  require(LightGatherer::floorOffsetTiles(10, 10) == 0, "Underground self offset must be 0");
  require(LightGatherer::floorOffsetTiles(10, 8) == 2, "Underground z=8 from 10 offset must be 2");
  require(LightGatherer::floorOffsetTiles(10, 12) == -2, "Underground z=12 from 10 offset must be -2");

  Domain::ItemType ground, torch;
  ground.server_id = 100; ground.group = Domain::ItemGroup::Ground;
  ground.flags = Domain::ItemFlag::FullTile;
  torch.server_id = 101; torch.light_level = 6; torch.light_color = 215;

  Domain::ChunkedMap map;
  map.getOrCreateTile(35, 35, 6)->emplaceGround(100, &ground);
  map.getOrCreateTile(35, 35, 6)->addItem(makeItem(torch));
  map.getOrCreateTile(36, 36, 5)->emplaceGround(100, &ground);

  Services::ClientDataService dummy_cd;
  LightGatherer gatherer;
  std::vector<LightGatherer::ColdSourceJob> jobs;
  gatherer.collectColdSourceJobs(map, 0, 0, 2, 2, 5, 7, 5, jobs);
  for (auto &job : jobs) {
    LightGatherer::extractChunkData(*job.chunk, &dummy_cd, job.floor, job.sources,
                                    job.shade_mask, job.has_any_shade, job.max_radius);
  }
  gatherer.commitSourceJobs(jobs);

  std::vector<Rendering::FloorLightLayer> layers;
  gatherer.gatherLayersForChunkFromCache(1, 1, 5, 7, 5, layers);
  require(layers.size() == 3, "Expected 3 layers (7,6,5)");
  require(layers[1].floor == 6 && layers[1].lights.size() == 1 &&
              layers[1].lights[0].x == 34 && layers[1].lights[0].y == 34,
          "Floor-6 torch at (35,35) must shift by offset 1 to (34,34)");
  require(layers[2].floor == 5 && layers[2].has_any_shade &&
              ((layers[2].shade_mask[2] & (1u << 2)) != 0),
          "Floor-5 opaque tile at (36,36) must shift by offset 2 to local (2,2) in chunk (1,1)");
  std::cout << "[PASS] LightGatherer floorOffsetTiles & shifted multi-floor shade layers\n";
}

void testFloorVisibilityCalculator() {
  Domain::ItemType ground, translucent_g, bottom_block, window, full_item;
  ground.server_id = 100; ground.group = Domain::ItemGroup::Ground;
  ground.flags = Domain::ItemFlag::FullTile;
  translucent_g.server_id = 101; translucent_g.group = Domain::ItemGroup::Ground;
  translucent_g.flags = Domain::ItemFlag::FullTile | Domain::ItemFlag::Translucent;
  bottom_block.server_id = 102;
  bottom_block.flags = Domain::ItemFlag::AlwaysOnBottom | Domain::ItemFlag::BlockMissiles;
  window.server_id = 103;
  window.flags = Domain::ItemFlag::AlwaysOnBottom; // does not block projectiles
  full_item.server_id = 104;
  full_item.flags = Domain::ItemFlag::FullTile;

  Rendering::FloorVisibilityCalculator calc(nullptr);

  // Groundless roof (!getGround() with blocking AlwaysOnBottom item)
  Domain::ChunkedMap map;
  auto *roof_tile = map.getOrCreateTile(10, 10, 6);
  roof_tile->addItem(makeItem(bottom_block));
  require(calc.calcFirstVisibleFloor(map, 10, 10, 7) == 7,
          "Groundless roof with blocking AlwaysOnBottom item must limit view to floor 7");

  // OTClient v8 parity: tileLimitsFloorsView checks ONLY firstThing.
  Domain::ChunkedMap first_thing_map;
  auto *mixed_tile = first_thing_map.getOrCreateTile(10, 10, 6);
  mixed_tile->addItem(makeItem(window));       // non-blocking AlwaysOnBottom as firstThing
  mixed_tile->addItem(makeItem(bottom_block)); // blocking item behind firstThing
  require(!calc.tileLimitsFloorsView(mixed_tile, false),
          "tileLimitsFloorsView must inspect only firstThing (window first -> false)");
  require(calc.tileLimitsFloorsView(mixed_tile, true),
          "Free-view tileLimitsFloorsView returns true when firstThing is AlwaysOnBottom");

  // Underground unclipped floor range stays within [max(cam_z - 2, 8), cam_z]
  require(calc.calcFirstVisibleFloor(map, 10, 10, 12) == 10,
          "Underground cam_z=12 must start at cam_z - 2 = 10");
  require(calc.calcFirstVisibleFloor(map, 10, 10, 9) == 8,
          "Underground cam_z=9 must clamp unclipped first floor to 8");

  // Translucent sunlight from floor 7 projects (intensity=1, color=215) to floor 8
  Domain::ChunkedMap sun_map;
  sun_map.getOrCreateTile(10, 10, 7)->emplaceGround(101, &translucent_g);
  sun_map.getOrCreateTile(10, 10, 8)->emplaceGround(100, &ground);
  Services::ClientDataService sun_cd;
  std::vector<Domain::LightSource> sun_sources;
  std::array<uint32_t, 32> sun_shade{};
  bool sun_any_shade = false;
  uint8_t sun_max_r = 0;
  Rendering::LightGatherer::extractChunkData(
      *sun_map.getChunk(0, 0, 8), &sun_cd, 8, sun_sources, sun_shade,
      sun_any_shade, sun_max_r, sun_map.getChunk(0, 0, 7));
  require(sun_sources.size() == 1 && sun_sources[0].x == 10 &&
              sun_sources[0].y == 10 && sun_sources[0].intensity == 1 &&
              sun_sources[0].color == 215,
          "Translucent floor 7 tile must project sunlight (1, 215) to floor 8");

  // Translucent ground ignored for tileCanShade / roof covering
  Domain::ChunkedMap trans_map;
  trans_map.getOrCreateTile(10, 10, 6)->emplaceGround(101, &translucent_g);
  require(!calc.tileCanShade(trans_map.getTile(10, 10, 6), nullptr),
          "Translucent ground must not shade");
  require(calc.calcFirstVisibleFloor(trans_map, 10, 10, 7) == 0,
          "Translucent ground alone must not clip surface floor 0");

  // isLookPossible on open cardinal vs blocked diagonal
  Domain::ChunkedMap look_map;
  look_map.getOrCreateTile(10, 10, 7)->emplaceGround(100, &ground);
  look_map.getOrCreateTile(11, 10, 7)->emplaceGround(100, &ground);
  look_map.getOrCreateTile(11, 10, 7)->addItem(makeItem(window));
  look_map.getOrCreateTile(11, 11, 7)->emplaceGround(100, &ground);
  look_map.getOrCreateTile(11, 11, 7)->addItem(makeItem(bottom_block));
  require(calc.isLookPossible(look_map, 11, 10, 7),
          "Open cardinal window tile must be look-possible");
  require(!calc.isLookPossible(look_map, 11, 11, 7),
          "Blocked diagonal tile must not be look-possible");

  // Underground z >= 8 never mixes with surface z <= 7
  require(calc.calcLastVisibleFloor(7) == 7, "Surface last floor must be 7");
  require(calc.calcFirstVisibleFloor(map, 10, 10, 8) >= 8,
          "Underground z=8 must never include surface floors <= 7");
  require(calc.calcLastVisibleFloor(8) == 10, "Underground z=8 last floor must be 10");

  // isTileCovered and tileCanShade (upper floor tile at (+1, +1, -1) covers tile)
  Domain::ChunkedMap cov_map;
  cov_map.getOrCreateTile(10, 10, 7)->emplaceGround(100, &ground);
  cov_map.getOrCreateTile(11, 11, 6)->emplaceGround(100, &ground);
  require(calc.isTileCovered(cov_map, 10, 10, 7, 6),
          "Tile covered by opaque ground at (11,11,6) must report covered");
  require(!calc.isTileCovered(cov_map, 10, 10, 7, 7),
          "Tile must not report covered when first_visible_floor == z");
  auto *full_tile = cov_map.getOrCreateTile(20, 20, 7);
  full_tile->addItem(makeItem(full_item));
  require(calc.tileCanShade(full_tile, nullptr),
          "Non-translucent FullTile item must report tileCanShade=true");
  std::cout << "[PASS] FloorVisibilityCalculator (groundless roof, translucent, look, underground, cover)\n";
}

void testIngameFloorFade() {
  Rendering::IngameFloorFade fade;
  // Initial snap
  auto u0 = fade.update(Domain::FloorViewMode::Fade, 500, 0, 7, 10, 10, 7, 0, 0);
  require(u0.render_end_z == 0 && fade.getFloorAlpha(5) == 1.0f,
          "Initial update must snap immediately");

  // Walk 1 tile under roof -> first_vis 0 -> 6; floor 5 fades out over 500ms
  (void)fade.update(Domain::FloorViewMode::Fade, 500, 6, 7, 11, 10, 7, 100, 0);
  auto u_mid = fade.update(Domain::FloorViewMode::Fade, 500, 6, 7, 11, 10, 7, 300, 0);
  require(std::fabs(fade.getFloorAlpha(5) - 0.6f) < 0.02f,
          "Floor 5 alpha should be ~0.6 after 200/500ms fade out");
  require(fade.isFloorFadingOut(5), "Floor 5 must report isFloorFadingOut=true mid-fade");
  require(u_mid.render_end_z == 0, "render_end_z must extend while roofs are still fading");

  // Mid-fade reversal back to open sky (first_vis 6 -> 0) stays continuous at ~0.6
  (void)fade.update(Domain::FloorViewMode::Fade, 500, 0, 7, 10, 10, 7, 300, 0);
  require(std::fabs(fade.getFloorAlpha(5) - 0.6f) < 0.02f,
          "Mid-fade reversal must preserve continuous alpha (~0.6)");
  (void)fade.update(Domain::FloorViewMode::Fade, 500, 0, 7, 10, 10, 7, 500, 0);
  require(std::fabs(fade.getFloorAlpha(5) - 1.0f) < 0.01f,
          "Reversed fade should reach 1.0 after remaining 200ms");

  // Instant snap on teleport (dist >= 3)
  (void)fade.update(Domain::FloorViewMode::Fade, 500, 6, 7, 20, 10, 7, 600, 0);
  require(fade.getFloorAlpha(5) == 0.0f && !fade.isFloorFadingOut(5),
          "Teleport dist >= 3 must snap instantly");

  // Instant snap on z change
  (void)fade.update(Domain::FloorViewMode::Fade, 500, 8, 10, 20, 10, 8, 700, 8);
  require(fade.getFloorAlpha(8) == 1.0f && fade.getFloorAlpha(7) == 0.0f,
          "Floor z change must snap instantly");

  // AlwaysTransparent mode
  auto ut = fade.update(Domain::FloorViewMode::AlwaysTransparent, 500, 6, 7, 20, 10, 7, 800, 0);
  require(ut.render_end_z == 0 && fade.isFloorTransparentMode(5) &&
              std::fabs(fade.getFloorAlpha(5) - Rendering::IngameFloorFade::TRANSPARENT_FAR_ALPHA) < 0.01f,
          "AlwaysTransparent must render upper floors at TRANSPARENT_FAR_ALPHA");
  std::cout << "[PASS] IngameFloorFade (reversal, snaps, isFloorFadingOut, AlwaysTransparent)\n";
}

} // namespace

int main() {
  try {
    testPaletteAndPreviewLightMapFalloff();
    testLightingPolicy();
    testPreviewLightMapResetShadeAndBarrier();
    testLightGathererOffsetsAndLayers();
    testFloorVisibilityCalculator();
    testIngameFloorFade();
    std::cout << "All LightingParityTests passed.\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
