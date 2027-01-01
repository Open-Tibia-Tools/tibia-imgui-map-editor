#include "Rendering/Selection/BucketRegionPreview.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/GroundFloodFill.h"
#include "Services/ViewSettings.h"
#include "Tests/TestEntry.h"
#include <algorithm>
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
  if (!cond) throw std::runtime_error(msg);
}

class SyntheticSpriteSource final : public IO::ISpriteSource {
public:
  void addSolid(uint32_t id, uint16_t w = 32, uint16_t h = 32) {
    addRect(id, w, h, 0, 0, w, h);
  }
  void addRect(uint32_t id, uint16_t w, uint16_t h, int x0, int y0, int x1, int y1) {
    IO::DecodedSprite sp;
    sp.width = w; sp.height = h;
    sp.rgba_data.assign(static_cast<size_t>(w) * h * 4u, 0u);
    for (int y = std::max(0, y0); y < std::min<int>(h, y1); ++y) {
      for (int x = std::max(0, x0); x < std::min<int>(w, x1); ++x) {
        const size_t i = (static_cast<size_t>(y) * w + x) * 4u;
        sp.rgba_data[i + 0] = sp.rgba_data[i + 1] = sp.rgba_data[i + 2] = sp.rgba_data[i + 3] = 255u;
      }
    }
    sprites_[id] = std::move(sp);
    max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0xF1115111u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
    auto it = sprites_.find(id);
    return it == sprites_.end() ? std::pair<uint16_t, uint16_t>{32u, 32u}
                                : std::pair<uint16_t, uint16_t>{it->second.width, it->second.height};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = sprites_.find(id);
    return it == sprites_.end() ? std::nullopt : std::optional<IO::DecodedSprite>(it->second);
  }

private:
  std::unordered_map<uint32_t, IO::DecodedSprite> sprites_;
  uint32_t max_id_ = 0;
};

struct TestEnv {
  std::shared_ptr<SyntheticSpriteSource> src = std::make_shared<SyntheticSpriteSource>();
  std::unique_ptr<Services::SpriteManager> sm;
  Services::ClientDataService cd;
  Brushes::BrushRegistry reg;
  Brushes::GroundBrush *grass = nullptr;
  Brushes::GroundBrush *sand = nullptr;
  Brushes::GroundBrush *water = nullptr;
  Brushes::WallBrush *wall = nullptr;
  Brushes::CarpetBrush *carpet = nullptr;
  Services::ViewSettings vs;

  static constexpr uint16_t kGrass = 4526, kSand = 231, kWater = 4608,
                            kSeaBorder = 4644, kFlower = 2740, kWall = 1050,
                            kCarpet = 3300;

  void init() {
    src->addSolid(101);
    src->addSolid(102);
    src->addSolid(103);
    src->addRect(104, 32, 32, 0, 0, 12, 32);
    src->addRect(105, 32, 32, 10, 10, 22, 22);
    src->addSolid(106);
    src->addRect(108, 32, 32, 4, 4, 28, 28);

    auto mkDef = [](uint16_t id, uint32_t spr, std::string name, bool ground,
                    bool border = false, bool wallFlag = false) {
      Domain::ItemDefinition d;
      d.server_id = id; d.client_id = id; d.name = std::move(name);
      d.sprite_ids = {spr};
      if (ground) d.group = Domain::ItemGroup::Ground;
      if (border) { d.flags = Domain::ItemFlag::AlwaysOnBottom; d.always_on_top_order = 1; }
      if (wallFlag) { d.flags = Domain::ItemFlag::AlwaysOnBottom | Domain::ItemFlag::Unpassable; d.always_on_top_order = 2; }
      return d;
    };
    cd.getMutableItemDefinitionStore().setItems({
        mkDef(kGrass, 101, "grass", true),
        mkDef(kSand, 102, "sand", true),
        mkDef(kWater, 103, "water", true),
        mkDef(kSeaBorder, 104, "sea border", false, true),
        mkDef(kFlower, 105, "flower", false),
        mkDef(kWall, 106, "stone wall", false, false, true),
        mkDef(kCarpet, 108, "carpet", false),
    });
    reg.setClientDataService(&cd);

    Brushes::BorderBlock seaBlk;
    seaBlk.addItem(static_cast<Brushes::EdgeType>(3), kSeaBorder, 10);
    reg.registerBorderTemplate(40, seaBlk);

    auto gPtr = std::make_unique<Brushes::GroundBrush>("grass", kGrass, reg);
    gPtr->addGroundItem(kGrass, 10); gPtr->setZOrder(20); grass = gPtr.get();
    reg.addBrush(std::move(gPtr));
    auto sPtr = std::make_unique<Brushes::GroundBrush>("sand", kSand, reg);
    sPtr->addGroundItem(kSand, 10); sPtr->setZOrder(25); sand = sPtr.get();
    reg.addBrush(std::move(sPtr));
    auto wPtr = std::make_unique<Brushes::GroundBrush>("water", kWater, reg);
    wPtr->addGroundItem(kWater, 10); wPtr->setZOrder(50);
    wPtr->addBorderRule({.block = *reg.getBorderTemplate(40), .outer = true, .targetName = "all"});
    water = wPtr.get(); reg.addBrush(std::move(wPtr));
    auto wlPtr = std::make_unique<Brushes::WallBrush>("stone wall", kWall, reg);
    wlPtr->addWallItem(Brushes::WallAlign::Horizontal, kWall, 10); wall = wlPtr.get();
    reg.addBrush(std::move(wlPtr));
    auto cPtr = std::make_unique<Brushes::CarpetBrush>("carpet", kCarpet, reg);
    cPtr->addAlignedItem(Brushes::EdgeType::Center, kCarpet, 10); carpet = cPtr.get();
    reg.addBrush(std::move(cPtr));

    sm = std::make_unique<Services::SpriteManager>(src, true);
    for (uint32_t id : {101u, 102u, 103u, 104u, 105u, 106u, 108u}) {
      require(sm->ensureAlphaMaskLoaded(id), "mask preload failed");
    }
    vs.show_all_floors = false;
  }

  std::unique_ptr<Domain::Item> item(uint16_t sid) const {
    auto it = std::make_unique<Domain::Item>(sid);
    it->setType(cd.getItemTypeByServerId(sid));
    return it;
  }
};

void testShorelineCutoutAndFlowerOcclusion(TestEnv &env) {
  Domain::ChunkedMap map; map.createNew(32, 32, 1098);
  const Domain::Position p{10, 10, 7};
  auto *t = map.getOrCreateTile(p);
  t->emplaceGround(TestEnv::kGrass, env.cd.getItemTypeByServerId(TestEnv::kGrass));
  t->addItemDirect(env.item(TestEnv::kSeaBorder));
  t->addItemDirect(env.item(TestEnv::kFlower));

  Services::BrushSettingsService bs;
  Rendering::BucketRegionPreviewCache cache;
  Rendering::BucketPreviewRequest req;
  req.map = &map; req.registry = &env.reg; req.brush_settings = &bs;
  req.client_data = &env.cd; req.sprite_manager = env.sm.get();
  req.view_settings = &env.vs; req.brush = env.sand; req.cursor_pos = p;
  req.viewport_bounds = {0, 0, 31, 31}; req.zoom = 1.0f;
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.use_sprite_silhouettes,
          "BucketRegionPreview failed on shoreline+flower tile");

  const auto &m = cache.preview.unified_mask;
  auto bitAt = [&](int lx, int ly) { return m.at(lx - m.min_x, ly - m.min_y); };
  require(bitAt(4, 16) == 0u, "Sea border pixels must be SurfaceCutout (0x00)");
  require(bitAt(12, 16) == Rendering::UnifiedMaskData::kBitOccluded,
          "Flower pixels must be OCCLUDED (0x02)");
  const uint8_t shore = bitAt(12, 4);
  require((shore & Rendering::UnifiedMaskData::kBitVisible) != 0u &&
              (shore & Rendering::UnifiedMaskData::kBitEdgeLeft) != 0u,
          "Grass right next to sea border must carry VISIBLE + EDGE_LEFT");
  const uint8_t nextFlower = bitAt(22, 16);
  require((nextFlower & Rendering::UnifiedMaskData::kBitVisible) != 0u &&
              (nextFlower & Rendering::UnifiedMaskData::kBitEdgeLeft) == 0u,
          "Interior seam beside flower must stay open (no EDGE_LEFT)");
}

void testCarpetVoidAndClipGuard(TestEnv &env) {
  Domain::ChunkedMap map; map.createNew(32, 32, 1098);
  const Domain::Position p{10, 10, 7};
  auto *t = map.getOrCreateTile(p);
  t->emplaceGround(TestEnv::kGrass, env.cd.getItemTypeByServerId(TestEnv::kGrass));
  t->addItemDirect(env.item(TestEnv::kCarpet));
  Services::BrushSettingsService bs;
  bs.setCarpetStackMode(false);
  Rendering::BucketRegionPreviewCache cache;
  Rendering::BucketPreviewRequest req;
  req.map = &map; req.registry = &env.reg; req.brush_settings = &bs;
  req.client_data = &env.cd; req.sprite_manager = env.sm.get();
  req.view_settings = &env.vs; req.brush = env.carpet;
  req.cursor_pos = p; req.erase_mode = true;
  req.viewport_bounds = {0, 0, 31, 31}; req.zoom = 1.0f;
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.use_sprite_silhouettes,
          "Carpet erase silhouette build failed");
  const auto &cm = cache.preview.unified_mask;
  require((cm.at(16 - cm.min_x, 16 - cm.min_y) & Rendering::UnifiedMaskData::kBitVisible) != 0u,
          "Carpet center pixel must be visible");

  // Empty void tile must build solid synthetic silhouette.
  const Domain::Position voidPos{15, 15, 7};
  req.brush = env.sand; req.cursor_pos = voidPos; req.erase_mode = false;
  req.viewport_bounds = {14, 14, 16, 16};
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.region.has_synthetic_void_tiles &&
              cache.preview.use_sprite_silhouettes,
          "Empty-void Bucket silhouette build failed");

  // 100x100 viewport-clipped grass continent keeps step==1 and zero false clip edges.
  Domain::ChunkedMap bigMap; bigMap.createNew(128, 128, 1098);
  for (int32_t y = 10; y < 110; ++y)
    for (int32_t x = 10; x < 110; ++x)
      bigMap.getOrCreateTile({x, y, 7})->emplaceGround(
          TestEnv::kGrass, env.cd.getItemTypeByServerId(TestEnv::kGrass));
  req.map = &bigMap; req.cursor_pos = {60, 60, 7};
  req.viewport_bounds = {55, 55, 65, 65};
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.viewport_clipped &&
              cache.preview.unified_mask.step == 1,
          "Viewport-clipped 10k fill must keep step == 1 and set viewport_clipped");
  const uint8_t clipTop = cache.preview.unified_mask.at(
      cache.preview.unified_mask.width / 2, 0);
  require((clipTop & Rendering::UnifiedMaskData::kEdgeMask) == 0u,
          "Clip border must NOT emit false contour edges (guard ring check)");

  // Unchanged tiles pruned from GroundFloodFillPlanner affected_positions.
  Domain::ChunkedMap smallMap;
  smallMap.createNew(16, 16, 1098);
  auto *grassTile = smallMap.getOrCreateTile({5, 5, 7});
  grassTile->emplaceGround(TestEnv::kGrass,
                           env.cd.getItemTypeByServerId(TestEnv::kGrass));
  grassTile->getGround()->setOwnerBrushId(env.reg.getBrushId(env.grass));
  grassTile->setGroundBrushId(env.reg.getBrushId(env.grass));
  auto *sandTile = smallMap.getOrCreateTile({6, 5, 7});
  sandTile->emplaceGround(TestEnv::kSand,
                          env.cd.getItemTypeByServerId(TestEnv::kSand));
  sandTile->getGround()->setOwnerBrushId(env.reg.getBrushId(env.sand));
  sandTile->setGroundBrushId(env.reg.getBrushId(env.sand));
  Services::Autoborder::AutoborderEngine engine;
  Services::Map::GroundFloodFillOptions opts;
  opts.client_data = &env.cd;
  Brushes::DrawContext drawCtx{};
  drawCtx.brushRegistry = &env.reg;
  drawCtx.clientData = &env.cd;
  drawCtx.ownerBrushId = env.reg.getBrushId(env.grass);
  auto ffNoOp = Services::Map::planGroundFloodFill(
      smallMap, engine, *env.grass, {5, 5, 7}, drawCtx, 65536, nullptr,
      std::nullopt, &opts);
  require(!ffNoOp.valid && ffNoOp.affected_positions.empty(),
          "No-op fill must produce empty affected_positions");
  const Domain::Position mixedPos[2] = {{5, 5, 7}, {6, 5, 7}};
  auto ffMixed = Services::Map::planGroundFillForPositions(
      smallMap, engine, *env.grass, mixedPos, drawCtx, nullptr, false, false);
  require(ffMixed.valid && ffMixed.affected_positions.size() == 1 &&
              ffMixed.affected_positions.front() == Domain::Position(6, 5, 7),
          "Mixed fill must prune unchanged (5,5,7) from affected_positions");
}

void testGravelPebblesOccludedAndRimBorderCutout() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addSolid(101);
  src->addSolid(110);
  src->addRect(111, 32, 32, 12, 12, 20, 20); // unregistered order=1 pebble
  src->addRect(112, 32, 32, 0, 0, 12, 32);   // registered grass rim border
  auto mk = [](uint16_t id, uint32_t spr, const char *name, bool ground, bool order1) {
    Domain::ItemDefinition d;
    d.server_id = id; d.client_id = id; d.name = name; d.sprite_ids = {spr};
    if (ground) d.group = Domain::ItemGroup::Ground;
    if (order1) { d.flags = Domain::ItemFlag::AlwaysOnBottom; d.always_on_top_order = 1; }
    return d;
  };
  constexpr uint16_t kGrass = 4526, kGravel = 4404, kPebble = 3610, kGrassRim = 4545;
  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      mk(kGrass, 101, "grass", true, false),
      mk(kGravel, 110, "gravel", true, false),
      mk(kPebble, 111, "pebbles", false, true),
      mk(kGrassRim, 112, "grass", false, true)});
  Brushes::BrushRegistry reg;
  Brushes::BorderBlock grassBlk;
  grassBlk.addItem(static_cast<Brushes::EdgeType>(3), kGrassRim, 10);
  reg.registerBorderTemplate(45, grassBlk);
  auto gPtr = std::make_unique<Brushes::GroundBrush>("grass", kGrass, reg);
  gPtr->addGroundItem(kGrass, 10); gPtr->setZOrder(20);
  gPtr->addBorderRule({.block = *reg.getBorderTemplate(45), .outer = true, .targetName = "all"});
  auto *grass = gPtr.get(); reg.addBrush(std::move(gPtr));
  auto rPtr = std::make_unique<Brushes::GroundBrush>("gravel", kGravel, reg);
  rPtr->addGroundItem(kGravel, 10); rPtr->setZOrder(10); reg.addBrush(std::move(rPtr));
  Services::SpriteManager sm(src, true);
  for (uint32_t id : {101u, 110u, 111u, 112u}) require(sm.ensureAlphaMaskLoaded(id), "mask load");
  auto mkItem = [&](uint16_t sid) {
    auto it = std::make_unique<Domain::Item>(sid); it->setType(cd.getItemTypeByServerId(sid)); return it;
  };

  Domain::ChunkedMap map; map.createNew(24, 24, 1098);
  const Domain::Position p0{10, 10, 7}, p1{11, 10, 7};
  map.getOrCreateTile({9, 10, 7})->emplaceGround(kGrass, cd.getItemTypeByServerId(kGrass));
  auto *t0 = map.getOrCreateTile(p0);
  t0->emplaceGround(kGravel, cd.getItemTypeByServerId(kGravel));
  t0->addItemDirect(mkItem(kGrassRim));
  t0->addItemDirect(mkItem(kPebble));
  auto *t1 = map.getOrCreateTile(p1);
  t1->emplaceGround(kGravel, cd.getItemTypeByServerId(kGravel));
  t1->addItemDirect(mkItem(kPebble));

  Services::BrushSettingsService bs;
  Services::ViewSettings vs; vs.show_all_floors = false;
  Rendering::BucketRegionPreviewCache cache;
  Rendering::BucketPreviewRequest req;
  req.map = &map; req.registry = &reg; req.brush_settings = &bs;
  req.client_data = &cd; req.sprite_manager = &sm; req.view_settings = &vs;
  req.brush = grass; req.cursor_pos = p0; req.viewport_bounds = {0, 0, 23, 23};
  req.zoom = 1.0f;
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.use_sprite_silhouettes,
          "Gravel silhouette build failed");
  const auto &m = cache.preview.unified_mask;
  auto bitAt = [&](int lx, int ly) { return m.at(lx - m.min_x, ly - m.min_y); };
  require(bitAt(16, 16) == Rendering::UnifiedMaskData::kBitOccluded,
          "Unregistered order=1 pebble must be OCCLUDED (0x02)");
  const uint8_t besidePebble = bitAt(20, 16);
  require((besidePebble & Rendering::UnifiedMaskData::kBitVisible) != 0u &&
              (besidePebble & Rendering::UnifiedMaskData::kBitEdgeLeft) == 0u,
          "Gravel beside pebble must emit zero EDGE_LEFT");
  require(bitAt(4, 16) == 0u, "Registered grass rim border must be SurfaceCutout (0x00)");
  const uint8_t besideRim = bitAt(12, 4);
  require((besideRim & Rendering::UnifiedMaskData::kBitVisible) != 0u &&
              (besideRim & Rendering::UnifiedMaskData::kBitEdgeLeft) != 0u,
          "Gravel beside grass rim border must emit VISIBLE + EDGE_LEFT");

  // Circling inside patch causes 0 rebuilds.
  const uint64_t revBefore = cache.preview.revision;
  req.cursor_pos = p1; Rendering::BucketRegionPreview::update(req, cache);
  req.cursor_pos = p0; Rendering::BucketRegionPreview::update(req, cache);
  require(cache.preview.revision == revBefore,
          "Hovering inside gravel patch must cause 0 rebuilds");
}

void testNonGroundClipGuardsAndCreatureAnimBucket(TestEnv &env) {
  Domain::ChunkedMap map; map.createNew(40, 40, 1098);
  for (int32_t y = 5; y <= 25; ++y)
    for (int32_t x = 5; x <= 25; ++x)
      map.getOrCreateTile({x, y, 7})->emplaceGround(
          TestEnv::kGrass, env.cd.getItemTypeByServerId(TestEnv::kGrass));

  // Clipped FlagBrush (non-Ground, is_ground_like) emits zero false top clip edge.
  Brushes::FlagBrush pz(Domain::TileFlag::ProtectionZone, "PZ");
  Services::BrushSettingsService bs;
  Services::ViewSettings vs = env.vs;
  vs.show_creatures = true;
  vs.animate_items = false;
  vs.animate_creatures = true;
  Rendering::BucketRegionPreviewCache cache;
  Rendering::BucketPreviewRequest req;
  req.map = &map; req.registry = &env.reg; req.brush_settings = &bs;
  req.client_data = &env.cd; req.sprite_manager = env.sm.get();
  req.view_settings = &vs; req.brush = &pz;
  req.cursor_pos = {15, 15, 7}; req.viewport_bounds = {10, 10, 20, 20};
  req.zoom = 1.0f; req.anim_creature_ms = 0;
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.viewport_clipped && cache.preview.use_sprite_silhouettes,
          "Clipped FlagBrush silhouette build failed");
  const uint8_t flagClipTop = cache.preview.unified_mask.at(
      cache.preview.unified_mask.width / 2, 0);
  require((flagClipTop & Rendering::UnifiedMaskData::kEdgeMask) == 0u,
          "Clipped FlagBrush must NOT emit false contour edges at clip border");

  // Advancing animation timestamps must NOT invalidate cache (matches Tab Magic Wand).
  const uint64_t revAnim0 = cache.preview.revision;
  req.anim_item_ms = 150;
  req.anim_creature_ms = 250;
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.revision == revAnim0,
          "advancing anim_item_ms/anim_creature_ms must not cause 10 Hz rebuilds");
  req.anim_item_ms = 350;
  req.anim_creature_ms = 500;
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.revision == revAnim0,
          "continued animation playback must keep 0 rebuilds");
  // Toggling animate_creatures setting itself still invalidates cache.
  vs.animate_creatures = false;
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.revision > revAnim0,
          "toggling animate_creatures must invalidate cache");
  vs.animate_creatures = true;

  // Clipped WallBrush swap (non-ground) emits zero false right clip edge.
  Brushes::WallBrush wallDst("dst wall", 1099, env.reg);
  for (int32_t x = 5; x <= 25; ++x)
    map.getTile({x, 15, 7})->addItemDirect(env.item(TestEnv::kWall));
  req.brush = &wallDst; req.cursor_pos = {15, 15, 7};
  req.viewport_bounds = {10, 10, 20, 20};
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.viewport_clipped && cache.preview.use_sprite_silhouettes,
          "Clipped WallBrush swap silhouette build failed");
  const auto &wm = cache.preview.unified_mask;
  const uint8_t wallClipRight = wm.at(wm.width - 1, wm.height / 2);
  require((wallClipRight & Rendering::UnifiedMaskData::kBitEdgeRight) == 0u,
          "Clipped WallBrush swap must NOT emit false EDGE_RIGHT at clip border");
}

void testZoomOutOpaqueFastPathAndStandbyLru() {
  struct ZoomSrc final : IO::ISpriteSource {
    uint32_t getSpriteCount() const override { return 200u; }
    uint32_t getSignature() const override { return 1u; }
    bool isTransparent() const override { return true; }
    std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override {
      return {32u, 32u};
    }
    std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
      IO::DecodedSprite sp;
      sp.width = 32;
      sp.height = 32;
      sp.rgba_data.assign(32u * 32u * 4u, 0u);
      auto fillRect = [&](int x0, int y0, int x1, int y1) {
        for (int y = y0; y < y1; ++y) {
          for (int x = x0; x < x1; ++x) {
            sp.rgba_data[(static_cast<size_t>(y) * 32u + x) * 4u + 3u] = 255u;
          }
        }
      };
      if (id == 101u || id == 110u || id == 113u || id == 114u || id == 115u) {
        fillRect(0, 0, 32, 32);
      } else if (id == 111u) {
        fillRect(12, 12, 21, 21);
      } else if (id == 112u) {
        fillRect(0, 0, 9, 32);
      }
      return sp;
    }
  };
  auto src = std::make_shared<ZoomSrc>();
  auto mk = [](uint16_t id, uint32_t spr, const char *name, bool ground,
               bool order1) {
    Domain::ItemDefinition d;
    d.server_id = id;
    d.client_id = id;
    d.name = name;
    d.sprite_ids = {spr};
    if (ground) {
      d.group = Domain::ItemGroup::Ground;
    }
    if (order1) {
      d.flags = Domain::ItemFlag::AlwaysOnBottom;
      d.always_on_top_order = 1;
    }
    return d;
  };
  constexpr uint16_t kGrass = 4526;
  constexpr uint16_t kGravel = 4404;
  constexpr uint16_t kSand = 231;
  constexpr uint16_t kDirt = 351;
  constexpr uint16_t kStone = 100;
  constexpr uint16_t kPebble = 3610;
  constexpr uint16_t kRim = 4545;
  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      mk(kGrass, 101, "grass", true, false),
      mk(kGravel, 110, "gravel", true, false),
      mk(kSand, 113, "sand", true, false),
      mk(kDirt, 114, "dirt", true, false),
      mk(kStone, 115, "stone", true, false),
      mk(kPebble, 111, "pebbles", false, true),
      mk(kRim, 112, "grass", false, true),
  });
  Brushes::BrushRegistry reg;
  Brushes::BorderBlock rimBlk;
  rimBlk.addItem(static_cast<Brushes::EdgeType>(3), kRim, 10);
  reg.registerBorderTemplate(45, rimBlk);
  auto addG = [&](const char *n, uint16_t gid, uint8_t z) {
    auto b = std::make_unique<Brushes::GroundBrush>(n, gid, reg);
    b->addGroundItem(gid, 10);
    b->setZOrder(z);
    if (gid == kGrass) {
      b->addBorderRule({.block = *reg.getBorderTemplate(45),
                        .outer = true,
                        .targetName = "all"});
    }
    auto *p = b.get();
    reg.addBrush(std::move(b));
    return p;
  };
  auto *grass = addG("grass", kGrass, 20);
  addG("gravel", kGravel, 10);
  addG("sand", kSand, 15);
  addG("dirt", kDirt, 5);
  addG("stone", kStone, 8);
  Services::SpriteManager sm(src, true);
  for (uint32_t id : {101u, 110u, 111u, 112u, 113u, 114u, 115u}) {
    require(sm.ensureAlphaMaskLoaded(id), "mask load");
  }
  Domain::ChunkedMap map;
  map.createNew(40, 40, 1098);
  auto fillPatch = [&](int x0, int y0, int x1, int y1, uint16_t sid) {
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        map.getOrCreateTile({x, y, 7})->emplaceGround(
            sid, cd.getItemTypeByServerId(sid));
      }
    }
  };
  fillPatch(2, 2, 10, 10, kGravel);
  fillPatch(14, 2, 20, 8, kSand);
  fillPatch(2, 14, 8, 20, kDirt);
  fillPatch(14, 14, 20, 20, kStone);
  auto mkIt = [&](uint16_t sid) {
    auto it = std::make_unique<Domain::Item>(sid);
    it->setType(cd.getItemTypeByServerId(sid));
    return it;
  };
  map.getTile({5, 5, 7})->addItemDirect(mkIt(kRim));
  map.getTile({5, 5, 7})->addItemDirect(mkIt(kPebble));
  Services::BrushSettingsService bs;
  Services::ViewSettings vs;
  vs.show_all_floors = false;
  Rendering::BucketRegionPreviewCache cache;
  Rendering::BucketPreviewRequest req;
  req.map = &map;
  req.registry = &reg;
  req.brush_settings = &bs;
  req.client_data = &cd;
  req.sprite_manager = &sm;
  req.view_settings = &vs;
  req.brush = grass;
  req.viewport_bounds = {0, 0, 39, 39};
  req.zoom = 0.16f;
  req.cursor_pos = {5, 5, 7};
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.use_sprite_silhouettes &&
              cache.preview.unified_mask.step == 3,
          "Zoom-out 0.16f silhouette must use step=3");
  const auto &m = cache.preview.unified_mask;
  auto atPx = [&](int lx, int ly) {
    return m.at((lx - m.min_x) / m.step, (ly - m.min_y) / m.step);
  };
  require(atPx(16, 16) == Rendering::UnifiedMaskData::kBitOccluded,
          "step=3 pebble center OCCLUDED");
  require((atPx(4, 16) & Rendering::UnifiedMaskData::kBitVisible) == 0u,
          "step=3 rim border SurfaceCutout");
  require((atPx(10, 16) & (Rendering::UnifiedMaskData::kBitVisible |
                           Rendering::UnifiedMaskData::kBitEdgeLeft)) ==
              (Rendering::UnifiedMaskData::kBitVisible |
               Rendering::UnifiedMaskData::kBitEdgeLeft),
          "step=3 gravel edge");
  // Verify 4-slot LRU (1 active + 3 standby): A -> B -> C -> D -> A hits standby slot without rebuild.
  auto hasSlot = [&](Domain::Position p) {
    for (const auto &s : cache.standby_slots) {
      if (s.occupied && s.cursor_pos == p) {
        return true;
      }
    }
    return false;
  };
  const size_t countA = cache.preview.total_matched_count;
  const uint8_t *ptrA = cache.preview.unified_mask.packed_r8.data();
  req.cursor_pos = {16, 4, 7};
  require(Rendering::BucketRegionPreview::update(req, cache), "B");
  req.cursor_pos = {4, 16, 7};
  require(Rendering::BucketRegionPreview::update(req, cache), "C");
  req.cursor_pos = {16, 16, 7};
  require(Rendering::BucketRegionPreview::update(req, cache), "D");
  require(hasSlot({5, 5, 7}) && hasSlot({16, 4, 7}) && hasSlot({4, 16, 7}),
          "standby must hold A,B,C");
  const uint64_t revD = cache.preview.revision;
  const uint8_t *ptrD = cache.preview.unified_mask.packed_r8.data();
  req.cursor_pos = {5, 5, 7};
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.unified_mask.packed_r8.data() == ptrA &&
              cache.preview.total_matched_count == countA &&
              cache.preview.revision > revD && hasSlot({16, 4, 7}) &&
              hasSlot({4, 16, 7}) && hasSlot({16, 16, 7}) &&
              !hasSlot({5, 5, 7}),
          "Returning to A must swap standby buffer in O(1) and park B,C,D");
  for (auto &s : cache.standby_slots) {
    if (s.occupied && s.cursor_pos == Domain::Position{16, 16, 7}) {
      s.had_missing_masks = true;
    }
  }
  require(sm.ensureAlphaMaskLoaded(116u), "load extra mask");
  req.cursor_pos = {16, 16, 7};
  require(Rendering::BucketRegionPreview::update(req, cache) &&
              cache.preview.unified_mask.packed_r8.data() != ptrD &&
              !cache.silhouette_result.had_missing_masks,
          "stale missing-mask standby slot must rebuild");
  vs.show_creatures = false;
  require(Rendering::BucketRegionPreview::update(req, cache), "env change");
  for (const auto &s : cache.standby_slots) {
    require(!s.occupied, "env_match==false must clear standby slots");
  }
}

} // namespace

TME_TEST_MAIN(FillSilhouetteTests) {
  try {
    TestEnv env;
    env.init();
    testShorelineCutoutAndFlowerOcclusion(env);
    testCarpetVoidAndClipGuard(env);
    testGravelPebblesOccludedAndRimBorderCutout();
    testNonGroundClipGuardsAndCreatureAnimBucket(env);
    testZoomOutOpaqueFastPathAndStandbyLru();
    std::cout << "FillSilhouetteTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "FillSilhouetteTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
