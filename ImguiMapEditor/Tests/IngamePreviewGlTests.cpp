#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/LightTypes.h"
#include "IO/ISpriteSource.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Light/LightManager.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/TileTraversalRules.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "Tests/IngamePreviewFadeGlCases.h"
#include "Tests/IngamePreviewParityGlCases.h"
#include "Tests/TeleportPreviewGlCases.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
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

class SyntheticSpriteSource final : public IO::ISpriteSource {
public:
  struct Entry {
    uint8_t r = 255, g = 255, b = 255, a = 255;
  };
  void add(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    entries_[id] = Entry{r, g, b, a};
    max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0xBEEF1234u; }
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

std::vector<uint8_t> readTarget(TestSupport::GpuTestContext &ctx,
                                const Rendering::GpuRenderTarget &target) {
  std::vector<uint8_t> out;
  require(target.isValid(), "Cannot read invalid GpuRenderTarget");
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), target.texture(),
              static_cast<uint32_t>(target.getWidth()),
              static_cast<uint32_t>(target.getHeight()), out),
          "GpuReadback::downloadTextureRgba failed");
  return out;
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

size_t countDiffs(const std::vector<uint8_t> &a,
                  const std::vector<uint8_t> &b) {
  require(a.size() == b.size(), "Render target size mismatch");
  size_t diffs = 0;
  for (size_t i = 0; i < a.size(); i += 4) {
    if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2] ||
        a[i + 3] != b[i + 3]) {
      ++diffs;
    }
  }
  return diffs;
}

void testIsolationUndergroundLightingAndPresets(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging) {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->add(10, 220, 220, 220); // white ground
  src->add(11, 255, 40, 40);   // red marker
  src->add(12, 40, 220, 40);   // green marker
  src->add(13, 255, 180, 40);  // torch sprite

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 11u, 12u, 13u}) {
    require(sm.preloadSprite(id) != nullptr, "preloadSprite failed");
  }
  sm.syncLUTWithAtlas();

  Domain::ItemType white_g, red_g, green_g, torch_t, blocking_item;
  white_g.server_id = 100; white_g.client_id = 100; white_g.group = Domain::ItemGroup::Ground; white_g.flags = Domain::ItemFlag::FullTile; white_g.sprite_ids = {10};
  red_g.server_id = 101; red_g.client_id = 101; red_g.group = Domain::ItemGroup::Ground; red_g.flags = Domain::ItemFlag::FullTile; red_g.sprite_ids = {11};
  green_g.server_id = 102; green_g.client_id = 102; green_g.group = Domain::ItemGroup::Ground; green_g.flags = Domain::ItemFlag::FullTile; green_g.sprite_ids = {12};
  torch_t.server_id = 103; torch_t.client_id = 103; torch_t.light_level = 8; torch_t.light_color = 215; torch_t.sprite_ids = {13};
  blocking_item.server_id = 104; blocking_item.client_id = 104; blocking_item.flags = Domain::ItemFlag::Unpassable; blocking_item.sprite_ids = {11};

  Domain::ChunkedMap map;
  for (int y = 90; y <= 112; ++y) {
    for (int x = 90; x <= 112; ++x) {
      auto *t7 = map.getOrCreateTile(x, y, 7);
      t7->emplaceGround(100, &white_g);
      auto *t8 = map.getOrCreateTile(x, y, 8);
      t8->emplaceGround(100, &white_g);
    }
  }
  auto *t_ov = map.getTile(100, 100, 7);
  t_ov->setHouseId(42);
  auto blk = std::make_unique<Domain::Item>(104);
  blk->setType(&blocking_item);
  t_ov->addItem(std::move(blk));
  map.getTile(101, 100, 8)->emplaceGround(101, &red_g, 1, true);
  map.getTile(102, 100, 8)->emplaceGround(102, &green_g, 1, true);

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

  auto runPreview = [&](Rendering::IngamePreviewRenderer &r,
                        const Domain::ChunkedMap &m,
                        const Domain::GamePreviewState &st,
                        const Services::ViewSettings &vs, bool show_player,
                        std::optional<int64_t> now_ms = std::nullopt) {
    staging.reset();
    require(staging.mapBatch(true), "IngamePreview: mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    batch.setCommandBuffer(cmd);
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    const auto crop = r.renderGamePreview(frame, target, m, st, vs, 480, 352,
                                          ticks, show_player, now_ms);
    frame.endFrame();
    batch.setCommandBuffer(nullptr);
    staging.unmapAll();
    ctx.submitAndWait(cmd);
    return crop;
  };

  // 1. Viewport bounds [15..33] x [11..33] odd snapping & Classic geometry
  const auto vp_min = Domain::sanitizeViewportConfig({3, 3});
  require(vp_min.visible_width == 15 && vp_min.visible_height == 11,
          "Viewport min must clamp to 15x11");
  const auto vp_even = Domain::sanitizeViewportConfig({16, 12});
  require(vp_even.visible_width == 17 && vp_even.visible_height == 13,
          "Even viewport dims must round up to odd");
  const auto vp_max = Domain::sanitizeViewportConfig({50, 50});
  require(vp_max.visible_width == 33 && vp_max.visible_height == 33,
          "Viewport max must clamp to 33x33");
  for (const auto &cfg :
       std::vector<Domain::ViewportConfig>{{15, 11}, {19, 15}, {33, 33}}) {
    const auto crop = preview.computeGeometry(cfg, 800, 450);
    require(crop.visible_w_tiles == cfg.visible_width &&
                crop.visible_h_tiles == cfg.visible_height,
            "Classic viewport must keep exact configured visible dims");
    require((crop.visible_w_tiles % 2) == 1 && (crop.visible_h_tiles % 2) == 1,
            "Viewport visible dims must be odd");
    require(crop.draw_w_tiles == crop.visible_w_tiles + 3 &&
                crop.draw_h_tiles == crop.visible_h_tiles + 3,
            "Viewport draw dims must equal visible + (3,3)");
    require(crop.fbo_width_px == crop.draw_w_tiles * 32 &&
                crop.fbo_height_px == crop.draw_h_tiles * 32,
            "Viewport target pixel dimensions mismatch");
  }
  require(Domain::GamePreviewState{}.player.light.preset ==
              Domain::PlayerLightConfig::Preset::Torch,
          "Default player light preset must be Torch");
  std::cout << "[PASS] Viewport bounds (15x11..33x33 Classic) & default Torch light\n";

  // 2. Editor ViewSettings isolation (bit-exact OFF vs all editor overlays ON)
  Domain::GamePreviewState pstate;
  pstate.viewport = {15, 11};
  pstate.floor_fade = {0, 50};
  pstate.lighting_enabled = false;
  pstate.locked_pos = {100, 100, 7};

  const auto c_iso = preview.computeGeometry(pstate.viewport, 480, 352);
  require(target.resize(c_iso.fbo_width_px, c_iso.fbo_height_px),
          "Target resize failed");

  Services::ViewSettings clean_vs;
  (void)runPreview(preview, map, pstate, clean_vs, false);
  const auto px_clean = readTarget(ctx, target);

  Services::ViewSettings dirty_vs;
  dirty_vs.show_blocking = true;
  dirty_vs.show_as_minimap = true;
  dirty_vs.ghost_items = true;
  dirty_vs.show_houses = true;
  dirty_vs.highlight_items = true;
  (void)runPreview(preview, map, pstate, dirty_vs, false);
  const auto px_dirty = readTarget(ctx, target);
  require(countDiffs(px_clean, px_dirty) == 0,
          "IngamePreviewRenderer leaked editor ViewSettings flags!");
  std::cout << "[PASS] IngamePreviewRenderer isolates editor ViewSettings\n";

  // 3. Underground z=8 has NO cam_x % 2 jump between x=100 and x=101
  pstate.locked_pos = {100, 100, 8};
  const auto c_u100 = runPreview(preview, map, pstate, clean_vs, false);
  const auto px_u100 = readTarget(ctx, target);
  const auto col_red_at_100 = sampleTopDown(
      px_u100, target.getWidth(), target.getHeight(),
      (c_u100.virtual_center_x + 1) * 32 + 16,
      c_u100.virtual_center_y * 32 + 16);

  pstate.locked_pos = {101, 100, 8};
  const auto c_u101 = runPreview(preview, map, pstate, clean_vs, false);
  const auto px_u101 = readTarget(ctx, target);
  const auto col_red_at_101 = sampleTopDown(
      px_u101, target.getWidth(), target.getHeight(),
      c_u101.virtual_center_x * 32 + 16,
      c_u101.virtual_center_y * 32 + 16);
  const auto col_green_at_101 = sampleTopDown(
      px_u101, target.getWidth(), target.getHeight(),
      (c_u101.virtual_center_x + 1) * 32 + 16,
      c_u101.virtual_center_y * 32 + 16);
  require(col_red_at_100[0] > 200 && col_red_at_100[1] < 80,
          "Expected red tile at (101,100,8) when cam_x=100");
  require(col_red_at_101[0] > 200 && col_red_at_101[1] < 80,
          "Underground cam_x=101 must center red tile (no %2 jump)");
  require(col_green_at_101[1] > 180 && col_green_at_101[0] < 80,
          "Expected green tile immediately east at cam_x=101");
  std::cout << "[PASS] Underground z=8 has no cam_x % 2 jitter\n";

  // 4. PreviewLightMap + player utevo lux + resetShade occlusion of lower torch
  Domain::ChunkedMap light_map;
  for (int y = 90; y <= 110; ++y) {
    for (int x = 90; x <= 110; ++x) {
      light_map.getOrCreateTile(x, y, 7)->emplaceGround(100, &white_g);
      if (x != 97 || y != 97) {
        light_map.getOrCreateTile(x, y, 6)->emplaceGround(100, &white_g);
      }
    }
  }
  auto torch = std::make_unique<Domain::Item>(103);
  torch->setType(&torch_t);
  light_map.getTile(98, 98, 7)->addItem(std::move(torch));

  Domain::GamePreviewState lstate;
  lstate.viewport = {15, 11};
  lstate.floor_fade = {0, 50};
  lstate.lighting_enabled = true;
  lstate.server_light = {0, 215};
  lstate.client_ambient_percent = 0;
  lstate.player.pos = {100, 100, 6};
  lstate.player.spawned = true;
  lstate.player.light.preset = Domain::PlayerLightConfig::Preset::Off;
  preview.resetFloorFade();

  const auto c_dark = runPreview(preview, light_map, lstate, clean_vs, true);
  const auto px_dark = readTarget(ctx, target);
  const auto p_player_dark = sampleTopDown(
      px_dark, target.getWidth(), target.getHeight(),
      c_dark.virtual_center_x * 32 + 16, c_dark.virtual_center_y * 32 + 16);
  const auto p_hole = sampleTopDown(
      px_dark, target.getWidth(), target.getHeight(),
      (c_dark.virtual_center_x - 3) * 32 + 16,
      (c_dark.virtual_center_y - 3) * 32 + 16);
  const auto p_covered_roof = sampleTopDown(
      px_dark, target.getWidth(), target.getHeight(),
      (c_dark.virtual_center_x - 2) * 32 + 16,
      (c_dark.virtual_center_y - 3) * 32 + 16);
  require(p_hole[0] > 150,
          "Opening (97,97,6) should show floor-7 torch light, got r=" +
              std::to_string(p_hole[0]) + " g=" + std::to_string(p_hole[1]) +
              " b=" + std::to_string(p_hole[2]));
  require(p_covered_roof[0] < 30,
          "Covered roof (98,97,6) must block lower torch via resetShade, got r=" +
              std::to_string(p_covered_roof[0]) +
              " g=" + std::to_string(p_covered_roof[1]) +
              " b=" + std::to_string(p_covered_roof[2]) +
              " (hole r=" + std::to_string(p_hole[0]) +
              ", player_dark r=" + std::to_string(p_player_dark[0]) + ")");

  lstate.player.light.preset = Domain::PlayerLightConfig::Preset::UtevoLux;
  (void)runPreview(preview, light_map, lstate, clean_vs, true);
  const auto px_lux = readTarget(ctx, target);
  const auto p_player_lux = sampleTopDown(
      px_lux, target.getWidth(), target.getHeight(),
      c_dark.virtual_center_x * 32 + 16, c_dark.virtual_center_y * 32 + 16);
  require(p_player_lux[0] > p_player_dark[0] + 100,
          "Player utevo lux must brighten pixels around player");
  std::cout << "[PASS] PreviewLightMap utevo lux & inter-floor resetShade occlusion\n";

  // 5. LightManager does not bleed upper-floor lights (end_z=7 excludes z=6)
  {
    Domain::ChunkedMap bleed_map;
    for (int y = 0; y < 32; ++y) {
      for (int x = 0; x < 32; ++x) {
        bleed_map.getOrCreateTile(x, y, 7)->emplaceGround(100, &white_g);
      }
    }
    auto upper_torch = std::make_unique<Domain::Item>(103);
    upper_torch->setType(&torch_t);
    bleed_map.getOrCreateTile(16, 16, 6)->addItem(std::move(upper_torch));

    Services::ClientDataService bleed_cd;
    Rendering::LightManager lm(&bleed_cd);
    require(lm.initialize(ctx.device(), pipelines),
            "LightManager::initialize failed");
    lm.setConfig(true);
    Domain::LightConfig lcfg{true, 0, 215};

    Rendering::GpuRenderTarget lt_target(ctx.device().handle());
    lt_target.setClearColorHint(1.0f, 1.0f, 1.0f, 1.0f);
    require(lt_target.resize(256, 256), "Light bleed target resize failed");
    staging.reset();
    require(staging.mapBatch(true), "Light bleed mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
    lm.prepare(bleed_map, 256, 256, 16.0f, 16.0f, 1.0f, 7, 7, 7, lcfg, cp,
               staging);
    SDL_EndGPUCopyPass(cp);
    staging.unmapAll();

    const SDL_GPUColorTargetInfo ct =
        lt_target.makeClearColorTargetInfo(1.0f, 1.0f, 1.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed");
    lm.record(cmd, rp, lt_target.format(), 256, 256, 16.0f, 16.0f, 1.0f);
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);

    const auto map_rgba = readTarget(ctx, lt_target);
    const auto p_bleed = sampleTopDown(map_rgba, 256, 256, 128 - 16, 128 - 16);
    require(p_bleed[0] < 10 && p_bleed[1] < 10 && p_bleed[2] < 10,
            "Upper-floor torch on z=6 bled onto active floor z=7!");
    lm.shutdown();
  }
  std::cout << "[PASS] LightManager does not bleed upper-floor lights (end_z=7)\n";

  // 6-8: 2-pass walk-north visibility, real open-door swap, underground shadow quad.
  src->add(14, 255, 0, 255);
  require(sm.preloadSprite(14) != nullptr, "preloadSprite(14) failed");
  sm.syncLUTWithAtlas();

  Services::ClientDataService p_cd;
  Domain::ItemType disguise_t, d_closed_t, d_open_t;
  disguise_t.server_id = 105; disguise_t.client_id = 105; disguise_t.sprite_ids = {14};
  d_closed_t.server_id = 1209; d_closed_t.client_id = 1209; d_closed_t.group = Domain::ItemGroup::Door;
  d_closed_t.item_type = Domain::ItemTypeEnum::Door; d_closed_t.flags = Domain::ItemFlag::Unpassable; d_closed_t.sprite_ids = {11};
  d_open_t.server_id = 1211; d_open_t.client_id = 1211; d_open_t.group = Domain::ItemGroup::Door;
  d_open_t.item_type = Domain::ItemTypeEnum::Door; d_open_t.sprite_ids = {12};
  p_cd.getItemTypes() = {white_g, disguise_t, d_closed_t, d_open_t};
  p_cd.rebuildItemIndexes();
  p_cd.registerDoorTogglePair(1209, 1211);

  Domain::ChunkedMap walk_map;
  for (int y = 90; y <= 112; ++y) {
    for (int x = 90; x <= 112; ++x) {
      walk_map.getOrCreateTile(x, y, 7)->emplaceGround(100, p_cd.getItemTypeByServerId(100));
      walk_map.getOrCreateTile(x, y, 8)->emplaceGround(100, p_cd.getItemTypeByServerId(100));
      walk_map.getOrCreateTile(x, y, 9)->emplaceGround(100, p_cd.getItemTypeByServerId(100));
    }
  }
  auto d_item = std::make_unique<Domain::Item>(1209);
  d_item->setType(p_cd.getItemTypeByServerId(1209));
  walk_map.getTile(102, 100, 7)->addItem(std::move(d_item));

  Rendering::IngamePreviewRenderer preview_cd(ctx.device(), pipelines, staging,
                                            batch, sm, &p_cd);
  Domain::GamePreviewState wstate;
  wstate.viewport = {15, 11};
  wstate.floor_fade = {0, 50};
  wstate.lighting_enabled = false;
  wstate.player.pos = {100, 99, 7}; wstate.player.spawned = true;
  wstate.player.walking = true; wstate.player.walk_offset_y = 24.0f;
  wstate.player.outfit.lookType = 0; wstate.player.outfit.lookItem = 105;

  const auto c_walk = runPreview(preview_cd, walk_map, wstate, clean_vs, true);
  const auto p_on_south_ground = sampleTopDown(
      readTarget(ctx, target), target.getWidth(), target.getHeight(),
      c_walk.virtual_center_x * 32 + 16,
      (c_walk.virtual_center_y + 1) * 32 + 12);
  require(p_on_south_ground[0] > 200 && p_on_south_ground[1] < 40 &&
              p_on_south_ground[2] > 200,
          "Player walking North covered by (100,100) ground");
  std::cout << "[PASS] Ground-first 2-pass keeps player walking North visible\n";

  wstate.player.walking = false;
  wstate.player.walk_offset_y = 0.0f;
  wstate.player.pos = {100, 100, 7};
  wstate.locked_pos = {100, 100, 7};
  wstate.player.preview_overrides.toggleItem(
      Services::GamePreview::packTilePos({102, 100, 7}), 1209, 1211);
  const auto c_door = runPreview(preview_cd, walk_map, wstate, clean_vs, false);
  const auto p_door = sampleTopDown(
      readTarget(ctx, target), target.getWidth(), target.getHeight(),
      (c_door.virtual_center_x + 2) * 32 + 16,
      c_door.virtual_center_y * 32 + 16);
  require(p_door[1] > 180 && p_door[0] < 80,
          "Opened door did not render opaque open-door sprite");
  std::cout << "[PASS] Opened door renders real opaque open-door sprite\n";

  walk_map.removeTile(102, 100, 8);
  wstate.locked_pos = {100, 100, 8};
  preview_cd.resetFloorFade();
  const auto c_ug50 = runPreview(preview_cd, walk_map, wstate, clean_vs, false);
  const auto px_ug50 = readTarget(ctx, target);
  const auto p_lower_shaded = sampleTopDown(
      px_ug50, target.getWidth(), target.getHeight(),
      (c_ug50.virtual_center_x + 2) * 32 + 16,
      c_ug50.virtual_center_y * 32 + 16);
  const auto p_cur_floor = sampleTopDown(
      px_ug50, target.getWidth(), target.getHeight(),
      c_ug50.virtual_center_x * 32 + 16, c_ug50.virtual_center_y * 32 + 16);
  require(p_lower_shaded[0] < 140 && p_cur_floor[0] > 190,
          "Underground z=8 must darken z=9 while keeping z=8 bright");

  // 9. 64x64 mountain ground south of wall must cover the wall (Pass 2 diagonal order).
  src->add(15, 130, 90, 40);
  src->add(16, 230, 200, 40);
  require(sm.preloadSprite(15) && sm.preloadSprite(16),
          "preloadSprite(15/16) failed");
  sm.syncLUTWithAtlas();
  Domain::ItemType mtn_t, wall_t;
  mtn_t.server_id = 919; mtn_t.client_id = 919; mtn_t.group = Domain::ItemGroup::Ground;
  mtn_t.width = 2; mtn_t.height = 2; mtn_t.sprite_ids = {15, 15, 15, 15};
  wall_t.server_id = 1050; wall_t.client_id = 1050; wall_t.flags = Domain::ItemFlag::AlwaysOnBottom;
  wall_t.sprite_ids = {16};
  p_cd.getItemTypes().push_back(mtn_t);
  p_cd.getItemTypes().push_back(wall_t);
  p_cd.rebuildItemIndexes();
  auto w_item = std::make_unique<Domain::Item>(1050);
  w_item->setType(p_cd.getItemTypeByServerId(1050));
  walk_map.getTile(100, 100, 7)->addItem(std::move(w_item));
  walk_map.getTile(100, 101, 7)->emplaceGround(919, p_cd.getItemTypeByServerId(919));
  wstate.locked_pos = {100, 100, 7};
  const auto c_mtn = runPreview(preview_cd, walk_map, wstate, clean_vs, false);
  const auto p_mtn_over_wall = sampleTopDown(
      readTarget(ctx, target), target.getWidth(), target.getHeight(),
      c_mtn.virtual_center_x * 32 + 16, c_mtn.virtual_center_y * 32 + 16);
  require(p_mtn_over_wall[0] == 130 && p_mtn_over_wall[1] == 90 &&
              p_mtn_over_wall[2] == 40,
          "64x64 mountain ground south of wall must occlude north wall in Pass 2");
  std::cout << "[PASS] Underground z=8 shadow & 64x64 mountain-over-wall draw order\n";

  preview_cd.releaseGpuResources();
  preview.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
}

void testShowCreaturesSuppression(TestSupport::GpuTestContext &ctx,
                                  Rendering::GpuPipelineCache &pipelines,
                                  Rendering::GpuStagingRing &staging) {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->add(10, 220, 220, 220);
  src->add(14, 255, 0, 255);
  src->add(16, 230, 200, 40);
  src->add(17, 20, 210, 230);

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 14u, 16u, 17u}) {
    require(sm.preloadSprite(id) != nullptr, "preloadSprite failed");
  }
  sm.syncLUTWithAtlas();

  Services::ClientDataService cd;
  Domain::ItemType white_g{};
  white_g.server_id = 100; white_g.client_id = 100;
  white_g.group = Domain::ItemGroup::Ground;
  white_g.flags = Domain::ItemFlag::FullTile;
  white_g.sprite_ids = {10};

  Domain::ItemType disguise_t{};
  disguise_t.server_id = 105; disguise_t.client_id = 105;
  disguise_t.sprite_ids = {14};

  Domain::ItemType railing_t{};
  railing_t.server_id = 1571; railing_t.client_id = 1571;
  railing_t.flags = Domain::ItemFlag::Unpassable;
  railing_t.width = 2; railing_t.height = 2;
  railing_t.sprite_ids = {16, 16, 16, 16};

  cd.getItemTypes() = {white_g, disguise_t, railing_t};
  cd.rebuildItemIndexes();

  IO::ClientItem orc_outfit{};
  orc_outfit.id = 50;
  orc_outfit.category = IO::DatCategory::Outfit;
  orc_outfit.sprite_ids = {17};
  cd.registerOutfitData(orc_outfit);

  Domain::ChunkedMap map;
  for (int y = 90; y <= 112; ++y) {
    for (int x = 90; x <= 112; ++x) {
      map.getOrCreateTile(x, y, 7)->emplaceGround(
          100, cd.getItemTypeByServerId(100));
    }
  }
  {
    auto orc = std::make_unique<Domain::Creature>("TestOrc", 60, 2, false);
    orc->outfit.lookType = 50;
    map.getTile(101, 100, 7)->setCreature(std::move(orc));
  }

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

  Domain::GamePreviewState state;
  state.viewport = {15, 11};
  state.floor_fade = {0, 50};
  state.lighting_enabled = false;
  state.player.pos = {100, 100, 7};
  state.player.spawned = true;
  state.player.outfit.lookType = 0;
  state.player.outfit.lookItem = 105;

  const auto c_init = preview.computeGeometry(state.viewport, 480, 352);
  require(target.resize(c_init.fbo_width_px, c_init.fbo_height_px),
          "Target resize failed");

  auto runFrame = [&](const Services::ViewSettings &vs) {
    staging.reset();
    require(staging.mapBatch(true), "Creatures: mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    batch.setCommandBuffer(cmd);
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    const auto crop = preview.renderGamePreview(frame, target, map, state, vs,
                                                480, 352, ticks, true);
    frame.endFrame();
    batch.setCommandBuffer(nullptr);
    staging.unmapAll();
    ctx.submitAndWait(cmd);
    return crop;
  };

  Services::ViewSettings vs =
      Rendering::IngamePreviewRenderer::makeCleanPreviewSettings();
  vs.show_creatures = true;
  const auto c_on = runFrame(vs);
  const auto px_on = readTarget(ctx, target);
  const auto orc_on = sampleTopDown(
      px_on, target.getWidth(), target.getHeight(),
      (c_on.virtual_center_x + 1) * 32 + 16, c_on.virtual_center_y * 32 + 16);
  const auto player_on = sampleTopDown(
      px_on, target.getWidth(), target.getHeight(),
      c_on.virtual_center_x * 32 + 16, c_on.virtual_center_y * 32 + 16);
  require(orc_on[0] == 20 && orc_on[1] == 210 && orc_on[2] == 230,
          "show_creatures=true must render map creature sprite");
  require(player_on[0] == 255 && player_on[1] == 0 && player_on[2] == 255,
          "show_creatures=true must render local player sprite");

  vs.show_creatures = false;
  const auto c_off = runFrame(vs);
  const auto px_off = readTarget(ctx, target);
  const auto orc_off = sampleTopDown(
      px_off, target.getWidth(), target.getHeight(),
      (c_off.virtual_center_x + 1) * 32 + 16,
      c_off.virtual_center_y * 32 + 16);
  const auto player_off = sampleTopDown(
      px_off, target.getWidth(), target.getHeight(),
      c_off.virtual_center_x * 32 + 16, c_off.virtual_center_y * 32 + 16);
  require(orc_off[0] == 220 && orc_off[1] == 220 && orc_off[2] == 220,
          "show_creatures=false must suppress map creature sprite to ground");
  require(player_off[0] == 255 && player_off[1] == 0 && player_off[2] == 255,
          "show_creatures=false must NOT suppress local player sprite");

  auto railing = std::make_unique<Domain::Item>(1571);
  railing->setType(cd.getItemTypeByServerId(1571));
  map.getTile(101, 100, 7)->addItem(std::move(railing));
  state.player.pos = {100, 101, 7};
  state.player.walking = true;
  state.player.walk_offset_y = -16.0f;

  vs.show_creatures = true;
  const auto c_blk_on = runFrame(vs);
  const auto px_blk_on = readTarget(ctx, target);
  const auto overlap_on = sampleTopDown(
      px_blk_on, target.getWidth(), target.getHeight(),
      c_blk_on.virtual_center_x * 32 + 16, c_blk_on.virtual_center_y * 32 - 8);
  require(overlap_on[0] == 255 && overlap_on[1] == 0 && overlap_on[2] == 255,
          "With visible map creature on blocking tile, common item draws before Stage 2c");

  vs.show_creatures = false;
  const auto c_blk_off = runFrame(vs);
  const auto px_blk_off = readTarget(ctx, target);
  const auto tile_blk_off = sampleTopDown(
      px_blk_off, target.getWidth(), target.getHeight(),
      (c_blk_off.virtual_center_x + 1) * 32 + 16,
      (c_blk_off.virtual_center_y - 1) * 32 + 16);
  const auto overlap_off = sampleTopDown(
      px_blk_off, target.getWidth(), target.getHeight(),
      c_blk_off.virtual_center_x * 32 + 16,
      c_blk_off.virtual_center_y * 32 - 8);
  require(tile_blk_off[0] == 230 && tile_blk_off[1] == 200 &&
              tile_blk_off[2] == 40,
          "show_creatures=false must leave blocking item visible without map creature");
  require(overlap_off[0] == 230 && overlap_off[1] == 200 &&
              overlap_off[2] == 40,
          "With show_creatures=false, blocking 2x2 common item defers to Stage 2d over player");

  preview.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[PASS] show_creatures=false suppresses map creature sprites & updates occlusion deferral\n";
}

} // namespace

int main() {
  try {
    TestSupport::GpuTestContext ctx(true);
    Rendering::GpuPipelineCache pipelines;
    const auto shader_dir = Services::StoragePaths::findBundledShadersDir();
    require(pipelines.initialize(ctx.device().handle(), shader_dir),
            "GpuPipelineCache::initialize failed");
    Rendering::GpuStagingRing staging;
    require(staging.initialize(ctx.device().handle()),
            "GpuStagingRing::initialize failed");

    auto readFn = [&](const Rendering::GpuRenderTarget &t) {
      return readTarget(ctx, t);
    };

    testIsolationUndergroundLightingAndPresets(ctx, pipelines, staging);
    testShowCreaturesSuppression(ctx, pipelines, staging);
    IngamePreviewFadeCases::runGpuRenderTargetResizeGuards(ctx, require);
    IngamePreviewFadeCases::runFadeAlphaAndOverlayIsolation<
        SyntheticSpriteSource>(ctx, pipelines, staging, require, readFn,
                               sampleTopDown, countDiffs);
    IngamePreviewFadeCases::runLitMultiFloorFadeParity<SyntheticSpriteSource>(
        ctx, pipelines, staging, require, readFn, sampleTopDown);
    IngamePreviewFadeCases::runLightToggleAndSwimmingGl<SyntheticSpriteSource>(
        ctx, pipelines, staging, require, readFn, sampleTopDown);
    TeleportPreviewGlCases::runTeleportGamePreviewGlTests<
        SyntheticSpriteSource>(ctx, pipelines, staging, require, sampleTopDown);
    IngamePreviewParityGlCases::runParityPreviewGlTests<SyntheticSpriteSource>(
        ctx, pipelines, staging, require, readFn, sampleTopDown);

    staging.shutdown();
    pipelines.shutdown();
    ctx.assertZeroValidationErrors();
    std::cout << "All IngamePreviewGlTests passed.\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
