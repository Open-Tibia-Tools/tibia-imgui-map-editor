#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "IO/Readers/DatReaderBase.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileOcclusionRules.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "WallOcclusionOtbmTest.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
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
    uint16_t w = 32, h = 32;
    uint8_t r, g, b, a;
  };
  void add(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255,
           uint16_t w = 32, uint16_t h = 32) {
    entries_[id] = Entry{w, h, r, g, b, a};
    max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0xCAFE1571u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
    auto it = entries_.find(id);
    if (it == entries_.end()) {
      return {32, 32};
    }
    return {it->second.w, it->second.h};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = entries_.find(id);
    if (it == entries_.end()) {
      return std::nullopt;
    }
    IO::DecodedSprite s;
    s.width = it->second.w;
    s.height = it->second.h;
    const size_t px_count = static_cast<size_t>(s.width) * s.height;
    s.rgba_data.resize(px_count * 4u);
    for (size_t i = 0; i < px_count; ++i) {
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

class DummyDynamicSelection final : public Rendering::ISelectionDataProvider {
public:
  bool hasSelection() const override { return true; }
  size_t getSelectionCount() const override { return 1; }
  bool hasSelectionAt(const Domain::Position &) const override { return false; }
  bool isGroundSelected(const Domain::Position &) const override { return false; }
  bool isItemSelected(const Domain::Position &, uint32_t) const override { return false; }
  bool isCreatureSelected(const Domain::Position &) const override { return false; }
  bool isSpawnSelected(const Domain::Position &) const override { return false; }
  bool hasSelectionInChunk(int32_t cx, int32_t cy, int32_t z) const override {
    return z == 7 && cx == 3 && cy == 3;
  }
  Domain::Position getMinBound() const override { return {96, 96, 7}; }
  Domain::Position getMaxBound() const override { return {127, 127, 7}; }
  void forEachEntryOnFloor(int16_t, const EntryCallback &) const override {}
};

std::vector<uint8_t> readTarget(TestSupport::GpuTestContext &ctx,
                                const Rendering::GpuRenderTarget &target) {
  std::vector<uint8_t> out;
  require(target.isValid(), "Invalid GpuRenderTarget");
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), target.texture(),
              static_cast<uint32_t>(target.getWidth()),
              static_cast<uint32_t>(target.getHeight()), out),
          "GpuReadback failed");
  return out;
}

std::array<uint8_t, 3> sampleTopDown(const std::vector<uint8_t> &rgba, int w,
                                     int h, int px, int py) {
  require(px >= 0 && px < w && py >= 0 && py < h,
          "sampleTopDown coordinates out of bounds");
  const size_t idx = (static_cast<size_t>(py) * w + px) * 4u;
  return {rgba[idx + 0], rgba[idx + 1], rgba[idx + 2]};
}

bool nearColor(const std::array<uint8_t, 3> &p, uint8_t r, uint8_t g, uint8_t b,
               int tol = 12) {
  return std::abs(int(p[0]) - int(r)) <= tol &&
         std::abs(int(p[1]) - int(g)) <= tol &&
         std::abs(int(p[2]) - int(b)) <= tol;
}

std::string fmtRgb(const std::array<uint8_t, 3> &p) {
  return "(" + std::to_string(p[0]) + "," + std::to_string(p[1]) + "," +
         std::to_string(p[2]) + ")";
}

void fillGround(Domain::ChunkedMap &map, const Domain::ItemType *g) {
  for (int y = 92; y <= 108; ++y) {
    for (int x = 92; x <= 108; ++x) {
      map.getOrCreateTile(x, y, 7)->emplaceGround(g->server_id, g);
    }
  }
}

void addItem(Domain::ChunkedMap &map, int x, int y, const Domain::ItemType *t) {
  auto item = std::make_unique<Domain::Item>(static_cast<uint16_t>(t->server_id));
  item->setType(t);
  map.getOrCreateTile(x, y, 7)->addItem(std::move(item));
}

void runAllTests() {
  TestSupport::GpuTestContext ctx(true);
  const auto shader_dir = Services::StoragePaths::findBundledShadersDir();
  Rendering::GpuPipelineCache pipelines;
  require(pipelines.initialize(ctx.device().handle(), shader_dir),
          "GpuPipelineCache::initialize failed");
  Rendering::GpuStagingRing staging;
  require(staging.initialize(ctx.device().handle()),
          "GpuStagingRing::initialize failed");

  auto src = std::make_shared<SyntheticSpriteSource>();
  src->add(10, 180, 180, 180); // gray ground
  src->add(11, 240, 40, 40);   // red 1571 horiz railing
  src->add(12, 40, 220, 60);   // green 1573 vert railing
  src->add(13, 240, 220, 40);  // yellow 1061 AlwaysOnBottom wall
  src->add(14, 240, 40, 240);  // magenta cup
  src->add(15, 250, 140, 30);  // orange parcel
  src->add(20, 30, 80, 240);   // blue mount 901
  src->add(21, 30, 220, 220);  // cyan rider 128

  Services::SpriteManager sm(src, true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 11u, 12u, 13u, 14u, 15u, 20u, 21u}) {
    require(sm.preloadSprite(id) != nullptr, "preloadSprite failed");
  }
  sm.syncLUTWithAtlas();

  Services::ClientDataService cd;
  Domain::ItemType ground_t, rail_h, rail_v, wall_bot, cup_t, parcel_t;
  ground_t.server_id = 100; ground_t.client_id = 100; ground_t.group = Domain::ItemGroup::Ground;
  ground_t.flags = Domain::ItemFlag::FullTile; ground_t.sprite_ids = {10};

  rail_h.server_id = 1571; rail_h.client_id = 2210; rail_h.flags = Domain::ItemFlag::Unpassable;
  rail_h.width = 2; rail_h.height = 2; rail_h.sprite_ids = {11, 11, 11, 11};

  rail_v.server_id = 1573; rail_v.client_id = 2212; rail_v.flags = Domain::ItemFlag::Unpassable;
  rail_v.width = 2; rail_v.height = 2; rail_v.sprite_ids = {12, 12, 12, 12};

  wall_bot.server_id = 1061; wall_bot.client_id = 1306;
  wall_bot.flags = Domain::ItemFlag::AlwaysOnBottom | Domain::ItemFlag::Unpassable;
  wall_bot.width = 2; wall_bot.height = 2; wall_bot.sprite_ids = {13, 13, 13, 13};

  cup_t.server_id = 2001; cup_t.client_id = 2001; cup_t.sprite_ids = {14};
  parcel_t.server_id = 2595; parcel_t.client_id = 2595; parcel_t.sprite_ids = {15};

  cd.getItemTypes() = {ground_t, rail_h, rail_v, wall_bot, cup_t, parcel_t};
  cd.rebuildItemIndexes();

  IO::ClientItem rider_dat;
  rider_dat.id = 128;
  rider_dat.width = 2; rider_dat.height = 2; rider_dat.layers = 1;
  rider_dat.pattern_x = 1; rider_dat.pattern_y = 1; rider_dat.pattern_z = 2;
  rider_dat.frames = 1; rider_dat.has_offset = true;
  rider_dat.offset_x = 8; rider_dat.offset_y = 8;
  rider_dat.sprite_ids = {21, 21, 21, 21, 21, 0, 0, 0};

  IO::ClientItem mount_dat;
  mount_dat.id = 901;
  mount_dat.width = 2; mount_dat.height = 2; mount_dat.layers = 1;
  mount_dat.pattern_x = 1; mount_dat.pattern_y = 1; mount_dat.pattern_z = 1;
  mount_dat.frames = 1; mount_dat.has_offset = false;
  mount_dat.sprite_ids = {20, 20, 20, 20};

  cd.registerOutfitData(rider_dat);
  cd.registerOutfitData(mount_dat);

  const Domain::ItemType *pG = cd.getItemTypeByServerId(100);
  const Domain::ItemType *pRH = cd.getItemTypeByServerId(1571);
  const Domain::ItemType *pRV = cd.getItemTypeByServerId(1573);
  const Domain::ItemType *pWB = cd.getItemTypeByServerId(1061);
  const Domain::ItemType *pCup = cd.getItemTypeByServerId(2001);
  const Domain::ItemType *pPar = cd.getItemTypeByServerId(2595);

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
  Services::ViewSettings clean_vs =
      Rendering::IngamePreviewRenderer::makeCleanPreviewSettings();

  auto makePlayerState = []() {
    Domain::GamePreviewState st;
    st.viewport = {15, 11};
    st.floor_fade = {0, 50};
    st.lighting_enabled = false;
    st.player.spawned = true;
    st.player.outfit.lookType = 128;
    st.player.outfit.lookMount = 901;
    st.player.direction = 1;
    return st;
  };

  auto renderPreview = [&](const Domain::ChunkedMap &m,
                           const Domain::GamePreviewState &st) {
    const auto crop = preview.computeGeometry(
        st.viewport, 480, 352, st.player.walk_offset_x, st.player.walk_offset_y);
    require(target.resize(crop.fbo_width_px, crop.fbo_height_px),
            "Target resize failed");
    staging.reset();
    require(staging.mapBatch(true), "renderPreview: mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    batch.setCommandBuffer(cmd);
    Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    preview.renderGamePreview(frame, target, m, st, clean_vs, 480, 352, ticks,
                              true);
    frame.endFrame();
    batch.setCommandBuffer(nullptr);
    staging.unmapAll();
    ctx.submitAndWait(cmd);
    return std::pair{crop, readTarget(ctx, target)};
  };

  // 1. IngamePreview: horizontal railing 1571 (standing, WalkE -23/-16, WalkW +4 disp test)
  {
    Domain::ChunkedMap map;
    fillGround(map, pG);
    addItem(map, 99, 101, pRH);
    addItem(map, 100, 101, pRH);

    auto st = makePlayerState();
    st.player.pos = {100, 100, 7};
    auto [c0, px0] = renderPreview(map, st);
    auto col_stand = sampleTopDown(
        px0, target.getWidth(), target.getHeight(),
        (c0.virtual_center_x - 1) * 32 + 16, c0.virtual_center_y * 32 + 16);
    require(nearColor(col_stand, 240, 40, 40),
            "Standing player must be occluded by 1571 at (99,101), got " +
                fmtRgb(col_stand));

    for (float ox : {-23.0f, -16.0f}) {
      st.player.pos = {101, 100, 7};
      st.player.walking = true;
      st.player.walk_offset_x = ox;
      auto [ce, pxe] = renderPreview(map, st);
      const int sx = ce.virtual_center_x * 32 + static_cast<int>(ox) - 8;
      auto col_e = sampleTopDown(pxe, target.getWidth(), target.getHeight(), sx,
                                 ce.virtual_center_y * 32 + 16);
      require(nearColor(col_e, 240, 40, 40),
              "WalkE ox=" + std::to_string(ox) +
                  " must be occluded by 1571, got " + fmtRgb(col_e));
    }
    std::cout << "[PASS] IngamePreview 1571 horizontal railing occlusion (stand & WalkE)\n";

    Domain::ChunkedMap map_disp;
    fillGround(map_disp, pG);
    addItem(map_disp, 101, 100, pWB);
    st.player.pos = {100, 100, 7};
    st.player.walking = true;
    st.player.walk_offset_x = 4.0f;
    auto [cw, pxw] = renderPreview(map_disp, st);
    auto col_w4 = sampleTopDown(
        pxw, target.getWidth(), target.getHeight(),
        cw.virtual_center_x * 32 + 16, cw.virtual_center_y * 32 + 16);
    require(nearColor(col_w4, 240, 220, 40),
            "WalkW ox=+4 must use lookType disp (8,8) so (101,100) wall occludes player, got " +
                fmtRgb(col_w4));
    std::cout << "[PASS] IngamePreview computeWalkingTile uses lookType displacement (WalkW +4)\n";
  }

  // 2. IngamePreview: vertical railing 1573 occludes mount top cell (standing & WalkS -16)
  {
    Domain::ChunkedMap map;
    fillGround(map, pG);
    addItem(map, 101, 99, pRV);
    addItem(map, 101, 100, pRV);
    auto st = makePlayerState();
    st.player.pos = {100, 100, 7};
    auto [c0, px0] = renderPreview(map, st);
    auto col_s = sampleTopDown(
        px0, target.getWidth(), target.getHeight(),
        c0.virtual_center_x * 32 + 16, (c0.virtual_center_y - 1) * 32 + 16);
    require(nearColor(col_s, 40, 220, 60),
            "Standing player must be occluded by 1573 at (101,99), got " +
                fmtRgb(col_s));

    st.player.pos = {100, 101, 7};
    st.player.walking = true;
    st.player.walk_offset_y = -16.0f;
    auto [cs, pxs] = renderPreview(map, st);
    auto col_ws = sampleTopDown(
        pxs, target.getWidth(), target.getHeight(),
        cs.virtual_center_x * 32 + 16, cs.virtual_center_y * 32 - 20);
    require(nearColor(col_ws, 40, 220, 60),
            "WalkS oy=-16 must be occluded by 1573, got " + fmtRgb(col_ws));
    std::cout << "[PASS] IngamePreview 1573 vertical railing occlusion (stand & WalkS)\n";
  }

  // 3. IngamePreview: AlwaysOnBottom wall 1061 at (101,99) stays BEHIND player at (100,100)
  {
    Domain::ChunkedMap map;
    fillGround(map, pG);
    addItem(map, 101, 99, pWB);
    auto st = makePlayerState();
    st.player.pos = {100, 100, 7};
    auto [c0, px0] = renderPreview(map, st);
    auto col = sampleTopDown(
        px0, target.getWidth(), target.getHeight(),
        c0.virtual_center_x * 32 + 16, (c0.virtual_center_y - 1) * 32 + 16);
    require(nearColor(col, 30, 80, 240),
            "Player mount must draw IN FRONT of AlwaysOnBottom 1061 at (101,99), got " +
                fmtRgb(col));
    std::cout << "[PASS] IngamePreview AlwaysOnBottom 1061 stays behind player\n";
  }

  // 4 & 5. Item stack on 1571, parcel under player, No-Clip player on 1571
  {
    Domain::ChunkedMap map;
    fillGround(map, pG);
    addItem(map, 99, 101, pRH);
    addItem(map, 99, 101, pCup);
    addItem(map, 100, 100, pPar);
    auto st = makePlayerState();
    st.player.pos = {100, 100, 7};
    auto [c0, px0] = renderPreview(map, st);
    auto col_cup = sampleTopDown(
        px0, target.getWidth(), target.getHeight(),
        (c0.virtual_center_x - 1) * 32 + 16,
        (c0.virtual_center_y + 1) * 32 + 16);
    auto col_par = sampleTopDown(
        px0, target.getWidth(), target.getHeight(),
        c0.virtual_center_x * 32 + 16, c0.virtual_center_y * 32 + 16);
    require(nearColor(col_cup, 240, 40, 240),
            "Cup stacked on 1571 must draw on top, got " + fmtRgb(col_cup));
    require(nearColor(col_par, 30, 220, 220),
            "Player standing on parcel must draw on top, got " +
                fmtRgb(col_par));

    Domain::ChunkedMap map_nc;
    fillGround(map_nc, pG);
    addItem(map_nc, 100, 100, pRH);
    st.player.no_clip = true;
    auto [cn, pxn] = renderPreview(map_nc, st);
    auto col_nc = sampleTopDown(
        pxn, target.getWidth(), target.getHeight(),
        cn.virtual_center_x * 32 + 16, cn.virtual_center_y * 32 + 16);
    require(nearColor(col_nc, 30, 220, 220),
            "No-Clip player standing on 1571 tile must draw on top, got " +
                fmtRgb(col_nc));
    std::cout << "[PASS] IngamePreview cup-on-railing, player-on-parcel, and No-Clip on 1571\n";
  }

  // 6. Map Canvas (MapRenderer) cached vs dynamic parity (1571, 1573, AlwaysOnBottom 1061)
  {
    auto verifyMapCanvas = [&](bool use_dynamic, const std::string &label) {
      Domain::ChunkedMap map;
      fillGround(map, pG);
      addItem(map, 99, 101, pRH);
      addItem(map, 101, 99, pRV);
      auto cr = std::make_unique<Domain::Creature>();
      cr->outfit.lookType = 128;
      cr->outfit.lookMount = 901;
      cr->direction = 1;
      map.getOrCreateTile(100, 100, 7)->setCreature(std::move(cr));

      Rendering::MapRenderer mr(&cd, &sm);
      require(mr.initialize(ctx.device(), pipelines, staging),
              "MapRenderer::initialize failed");
      Services::ViewSettings vs;
      vs.show_all_floors = false;
      vs.show_shade = false;
      vs.show_wall_outline = false;
      vs.show_spawns = false;
      vs.show_creatures = true;
      vs.show_tooltips = false;
      vs.animate_creatures = false;
      vs.animate_items = false;
      mr.setViewSettings(&vs);
      mr.setCameraPosition(100.5f, 100.5f);
      mr.setZoom(1.0f);
      mr.setFloor(7);

      DummyDynamicSelection sel;
      if (use_dynamic) {
        mr.setSelectionProvider(&sel);
      }

      Rendering::RenderState rstate(nullptr);
      auto runMr = [&]() {
        staging.reset();
        require(staging.mapBatch(true), label + ": mapBatch failed");
        SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
        Rendering::GpuFrameContext frame;
        frame.beginFrame(ctx.device().handle(), cmd, &staging);
        mr.render(frame, map, rstate, 256, 256, ticks);
        frame.endFrame();
        staging.unmapAll();
        ctx.submitAndWait(cmd);
        return readTarget(ctx, mr.getRenderTarget());
      };

      const auto px_rails = runMr();
      auto col_rh = sampleTopDown(px_rails, 256, 256, 128 - 32, 128);
      auto col_rv = sampleTopDown(px_rails, 256, 256, 128, 128 - 32);
      require(nearColor(col_rh, 240, 40, 40),
              label + ": 1571 must occlude creature at (99,100), got " +
                  fmtRgb(col_rh));
      require(nearColor(col_rv, 40, 220, 60),
              label + ": 1573 must occlude creature at (100,99), got " +
                  fmtRgb(col_rv));

      map.getTile(101, 99, 7)->clearItems();
      addItem(map, 101, 99, pWB);
      const auto px_wall = runMr();
      auto col_wb = sampleTopDown(px_wall, 256, 256, 128, 128 - 32);
      require(nearColor(col_wb, 30, 80, 240),
              label + ": mount must draw in front of 1061 at (100,99), got " +
                  fmtRgb(col_wb));

      rstate.releaseGpuResources();
      mr.releaseGpuResources();
      return std::array<std::array<uint8_t, 3>, 3>{col_rh, col_rv, col_wb};
    };

    const auto cached_cols = verifyMapCanvas(false, "Cached");
    const auto dyn_cols = verifyMapCanvas(true, "Dynamic");
    require(cached_cols == dyn_cols,
            "Map Canvas cached and dynamic paths diverged!");
    std::cout << "[PASS] Map Canvas cached & dynamic parity (1571, 1573, AlwaysOnBottom 1061)\n";
  }

  // 7. P2-02: Mixed-size Protobuf sprite_ids (32x32 first, 64x64 second)
  {
    src->add(30, 100, 100, 100, 255, 32, 32);
    src->add(31, 100, 100, 100, 255, 64, 64);
    Domain::ItemType mixed_proto{};
    mixed_proto.server_id = 9100;
    mixed_proto.client_id = 9100;
    mixed_proto.width = 1;
    mixed_proto.height = 1;
    mixed_proto.flags = Domain::ItemFlag::Unpassable;
    mixed_proto.sprite_ids = {30u, 31u};
    require(!Rendering::isSingleTileSurface(&mixed_proto, sm),
            "P2-02: mixed 32x32+64x64 item must not classify as single-tile surface");
    require(Rendering::isBlockingMultiTileCommon(&mixed_proto, sm),
            "P2-02: mixed 32x32+64x64 blocking item must classify as blocking multi-tile common");
    std::cout << "[PASS] Mixed-size sprite_ids TileOcclusionRules scan (P2-02)\n";
  }

  WallOcclusionTest::runGroundlessRailingsOtbmTest(cd, target, renderPreview,
                                                   require);

  preview.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  staging.shutdown();
  pipelines.shutdown();
  ctx.assertZeroValidationErrors();
}

} // namespace

int main() {
  try {
    runAllTests();
    std::cout << "All WallOcclusionGlTests passed.\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
