#include "Rendering/Selection/PixelPerfectHitTester.h"
#include "Rendering/Selection/PixelPerfectSelectionStrategy.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include "Tests/TestEntry.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <unordered_map>

namespace {

using MapEditor::Rendering::HoverTargetInfo;
using MapEditor::Rendering::PixelPerfectHitTester;
using MapEditor::Rendering::PixelPerfectSelectionStrategy;
using MapEditor::Rendering::SelectionPickContext;
using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::Creature;
using MapEditor::Domain::Item;
using MapEditor::Domain::ItemFlag;
using MapEditor::Domain::ItemGroup;
using MapEditor::Domain::ItemType;
using MapEditor::Domain::Position;
using MapEditor::Domain::SelectionFloorScope;
using MapEditor::Domain::SelectionSettings;
using MapEditor::Domain::Spawn;
using MapEditor::Domain::Selection::EntityType;
using MapEditor::Domain::Selection::SelectionEntry;
using MapEditor::IO::DecodedSprite;
using MapEditor::IO::ISpriteSource;
using MapEditor::Services::ClientDataService;
using MapEditor::Services::SpriteManager;
using MapEditor::Services::ViewSettings;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class SyntheticSpriteSource final : public ISpriteSource {
public:
  mutable size_t decode_calls = 0;

  void addSolid(uint32_t id, uint16_t w, uint16_t h, uint8_t alpha = 255) {
    DecodedSprite sp;
    sp.width = w;
    sp.height = h;
    sp.rgba_data.assign(static_cast<size_t>(w) * h * 4u, 255u);
    for (size_t i = 3; i < sp.rgba_data.size(); i += 4) {
      sp.rgba_data[i] = alpha;
    }
    sprites_[id] = std::move(sp);
  }

  void addRect(uint32_t id, uint16_t w, uint16_t h, int x0, int y0, int x1,
               int y1, uint8_t alpha = 255) {
    DecodedSprite sp;
    sp.width = w;
    sp.height = h;
    sp.rgba_data.assign(static_cast<size_t>(w) * h * 4u, 0u);
    for (int y = y0; y < y1; ++y) {
      for (int x = x0; x < x1; ++x) {
        if (x >= 0 && x < w && y >= 0 && y < h) {
          const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
          sp.rgba_data[idx + 0] = 255u;
          sp.rgba_data[idx + 1] = 255u;
          sp.rgba_data[idx + 2] = 255u;
          sp.rgba_data[idx + 3] = alpha;
        }
      }
    }
    sprites_[id] = std::move(sp);
  }

  uint32_t getSpriteCount() const override { return static_cast<uint32_t>(sprites_.size()); }
  uint32_t getSignature() const override { return 1u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t sprite_id) const override {
    auto it = sprites_.find(sprite_id);
    return (it == sprites_.end()) ? std::pair<uint16_t, uint16_t>{32u, 32u}
                                  : std::pair<uint16_t, uint16_t>{it->second.width, it->second.height};
  }
  std::optional<DecodedSprite> loadDecodedSprite(uint32_t sprite_id) override {
    ++decode_calls; auto it = sprites_.find(sprite_id);
    return (it == sprites_.end()) ? std::nullopt : std::optional<DecodedSprite>(it->second);
  }

private:
  std::unordered_map<uint32_t, DecodedSprite> sprites_;
};

std::unique_ptr<Item> makeTypedItem(uint16_t id, const ItemType *type) {
  auto item = std::make_unique<Item>(id);
  item->setType(type);
  return item;
}

void testAlphaFallthroughAndTallSeOverhang() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  // 1001: solid 32x32 ground
  src->addSolid(1001, 32, 32);
  // 1002: common item opaque ONLY in [20..30, 20..30]
  src->addRect(1002, 32, 32, 20, 20, 30, 30);
  // 1003: tall 64x64 tree anchored SE at tile (11, 11, 7) -> covers [-32..32, -32..32]
  // Make upper-left quadrant [4..20, 4..20] opaque so it overhangs onto (10, 10, 7)
  src->addRect(1003, 64, 64, 4, 4, 20, 20);

  SpriteManager sm(src);
  ClientDataService cd;
  ItemType ground_t;
  ground_t.server_id = 100;
  ground_t.client_id = 100;
  ground_t.group = ItemGroup::Ground;
  ground_t.sprite_ids = {1001};

  ItemType item_t;
  item_t.server_id = 200;
  item_t.client_id = 200;
  item_t.sprite_ids = {1002};

  ItemType tall_t;
  tall_t.server_id = 300;
  tall_t.client_id = 300;
  tall_t.sprite_ids = {1003};

  cd.getMutableItemDefinitionStore().setItems({ground_t, item_t, tall_t});

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position p10{10, 10, 7};
  const Position p11{11, 11, 7};
  map.getOrCreateTile(p10)->setGround(
      makeTypedItem(100, cd.getItemTypeByServerId(100)));
  map.getTile(p10)->addItem(makeTypedItem(200, cd.getItemTypeByServerId(200)));
  map.getOrCreateTile(p11)->addItem(
      makeTypedItem(300, cd.getItemTypeByServerId(300)));

  PixelPerfectSelectionStrategy strategy(&cd);
  SelectionPickContext ctx;
  ctx.sprite_manager = &sm;
  ctx.current_floor = 7;

  // Click opaque part of common item at (24, 24) -> hits item (200)
  const SelectionEntry hit_item = strategy.selectAt(&map, p10, {24.0f, 24.0f}, ctx);
  require(hit_item.isValid() && hit_item.getType() == EntityType::Item &&
              hit_item.getPosition() == p10 && hit_item.item_id == 200,
          "click on opaque common item pixel failed");

  // Click transparent area of common item at (2, 2) -> falls through to Ground
  const SelectionEntry hit_ground =
      strategy.selectAt(&map, p10, {2.0f, 2.0f}, ctx);
  require(hit_ground.isValid() && hit_ground.getType() == EntityType::Ground &&
              hit_ground.getPosition() == p10,
          "transparent pixel must fall through to ground");

  // Click on (10, 10) at (10, 10) where tall tree from SE tile (11, 11) overhangs
  // Local to (11, 11): (-22, -22); 64x64 SE-anchored rect is [-32..32, -32..32],
  // so tex coord is (-22 - (-32), -22 - (-32)) = (10, 10) -> opaque!
  const SelectionEntry hit_tall =
      strategy.selectAt(&map, p10, {10.0f, 10.0f}, ctx);
  require(hit_tall.isValid() && hit_tall.getType() == EntityType::Item &&
              hit_tall.getPosition() == p11 && hit_tall.item_id == 300,
          "tall SE overhang must be picked from NW tile");
}

void testReverseFourStagePriorityAndVisibilityGating() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  for (uint32_t sid : {2001u, 2002u, 2003u, 2004u, 2005u}) {
    src->addSolid(sid, 32, 32);
  }
  src->addSolid(2006u, 64, 64); // Stage-D blocking multi-tile common

  SpriteManager sm(src);
  ClientDataService cd;

  ItemType ground_t;
  ground_t.server_id = 100;
  ground_t.client_id = 100;
  ground_t.group = ItemGroup::Ground;
  ground_t.sprite_ids = {2001};

  ItemType bottom_t;
  bottom_t.server_id = 101;
  bottom_t.client_id = 101;
  bottom_t.flags = ItemFlag::AlwaysOnBottom;
  bottom_t.always_on_top_order = 1;
  bottom_t.sprite_ids = {2002};

  ItemType common_t;
  common_t.server_id = 102;
  common_t.client_id = 102;
  common_t.sprite_ids = {2003};

  ItemType stage_d_t;
  stage_d_t.server_id = 103;
  stage_d_t.client_id = 103;
  stage_d_t.flags = ItemFlag::Unpassable;
  stage_d_t.sprite_ids = {2006}; // 64x64 blocking -> Stage D

  ItemType ontop_t;
  ontop_t.server_id = 104;
  ontop_t.client_id = 104;
  ontop_t.flags = ItemFlag::OnTop;
  ontop_t.sprite_ids = {2004};

  cd.getMutableItemDefinitionStore().setItems(
      {ground_t, bottom_t, common_t, stage_d_t, ontop_t});

  // Register a creature outfit (1x1 solid sprite 2005)
  MapEditor::IO::ClientItem outfit;
  outfit.id = 50;
  outfit.width = 1;
  outfit.height = 1;
  outfit.layers = 1;
  outfit.pattern_x = 1;
  outfit.pattern_y = 1;
  outfit.pattern_z = 1;
  outfit.frames = 1;
  outfit.sprite_ids = {2005};
  cd.registerOutfitData(outfit);

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position p{15, 15, 7};
  auto *tile = map.getOrCreateTile(p);

  tile->setGround(makeTypedItem(100, cd.getItemTypeByServerId(100)));
  Spawn sp;
  sp.radius = 2;
  tile->setSpawn(std::make_unique<Spawn>(sp));
  tile->addItem(makeTypedItem(101, cd.getItemTypeByServerId(101))); // idx 0: OnBottom
  tile->addItem(makeTypedItem(103, cd.getItemTypeByServerId(103))); // idx 1: Stage-D
  tile->addItem(makeTypedItem(102, cd.getItemTypeByServerId(102))); // idx 2: Common (placed AFTER Stage-D!)
  tile->addItem(makeTypedItem(104, cd.getItemTypeByServerId(104))); // idx 3: OnTop

  Creature cr;
  cr.name = "Hero";
  cr.outfit.lookType = 50;
  tile->setCreature(std::make_unique<Creature>(cr));

  PixelPerfectSelectionStrategy strategy(&cd);
  ViewSettings view;
  view.show_creatures = true;
  view.show_spawns = true;
  SelectionPickContext ctx;
  ctx.sprite_manager = &sm;
  ctx.view_settings = &view;
  ctx.current_floor = 7;

  // 1) OnTop wins over everything (including Creature & Stage-D)
  SelectionEntry hit = strategy.selectAt(&map, p, {16.0f, 16.0f}, ctx);
  require(hit.getType() == EntityType::Item && hit.item_id == 104,
          "1) OnTop must have highest priority");

  // Remove OnTop -> 2) Creature wins
  tile->removeItem(3);
  hit = strategy.selectAt(&map, p, {16.0f, 16.0f}, ctx);
  require(hit.getType() == EntityType::Creature,
          "2) Creature must beat Stage-D/Common/OnBottom/Spawn/Ground");

  // Hide creatures -> 3) Stack order preserved: Common(102) above Stage-D(103) wins.
  view.show_creatures = false;
  hit = strategy.selectAt(&map, p, {16.0f, 16.0f}, ctx);
  require(hit.getType() == EntityType::Item && hit.item_id == 102,
          "3) Common placed above Stage-D must beat Stage-D (creature hidden)");

  // Remove creature -> defer_common=true, yet Common(102) above Stage-D(103) still wins.
  tile->setCreature(nullptr);
  hit = strategy.selectAt(&map, p, {16.0f, 16.0f}, ctx);
  require(hit.getType() == EntityType::Item && hit.item_id == 102,
          "3b) Common placed above Stage-D must beat Stage-D when deferred together");

  // Reversed order [OnBottom(101), Common(102), Stage-D(103)] -> Stage-D(103) wins.
  tile->removeItem(2);
  tile->addItem(makeTypedItem(102, cd.getItemTypeByServerId(102)));
  tile->removeItem(1);
  tile->addItem(makeTypedItem(103, cd.getItemTypeByServerId(103)));
  hit = strategy.selectAt(&map, p, {16.0f, 16.0f}, ctx);
  require(hit.getType() == EntityType::Item && hit.item_id == 103,
          "3c) Stage-D placed above Common must win");

  // Remove Stage-D (idx 2) -> 4) Common wins (idx 1)
  tile->removeItem(2);
  hit = strategy.selectAt(&map, p, {16.0f, 16.0f}, ctx);
  require(hit.getType() == EntityType::Item && hit.item_id == 102,
          "4) Common must beat OnBottom/Spawn/Ground");

  // Remove Common -> 5) OnBottom wins
  tile->removeItem(1);
  hit = strategy.selectAt(&map, p, {16.0f, 16.0f}, ctx);
  require(hit.getType() == EntityType::Item && hit.item_id == 101,
          "5) OnBottom must beat Spawn/Ground");

  // Remove OnBottom -> 6) Spawn(0,0) beats Ground when show_spawns=true
  tile->removeItem(0);
  hit = strategy.selectAt(&map, p, {16.0f, 16.0f}, ctx);
  require(hit.getType() == EntityType::Spawn,
          "6) Spawn must beat Ground when show_spawns=true");

  // Hide spawns -> 7) Ground wins
  view.show_spawns = false;
  hit = strategy.selectAt(&map, p, {16.0f, 16.0f}, ctx);
  require(hit.getType() == EntityType::Ground && hit.item_id == 100,
          "7) Ground must be picked when spawns hidden");
}

void testElevationClampFluidRadiusMultiFloorAndZeroIoHover() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  // 3001: solid 32x32 elevator parcel (elevation 16 each -> 2 stacked clamp to 24px!)
  src->addSolid(3001, 32, 32);
  // 3002: top item placed on elevated stack (only [0..32, 0..32])
  src->addSolid(3002, 32, 32);
  // 3003: fluid item with single opaque pixel at (16, 16) -> Chebyshev r=4 reaches (12, 12)
  src->addRect(3003, 32, 32, 16, 16, 17, 17);
  // 3004: solid ground on floor 7
  src->addSolid(3004, 32, 32);
  // 3005: solid roof on floor 5 (only left half opaque [0..16, 0..32])
  src->addRect(3005, 32, 32, 0, 0, 16, 32);
  // 3006: uncached item for hover zero-I/O check
  src->addSolid(3006, 32, 32);

  SpriteManager sm(src);
  ClientDataService cd;

  ItemType elev_t;
  elev_t.server_id = 401;
  elev_t.client_id = 401;
  elev_t.flags = ItemFlag::HasElevation;
  elev_t.elevation = 16;
  elev_t.sprite_ids = {3001};

  ItemType top_t;
  top_t.server_id = 402;
  top_t.client_id = 402;
  top_t.sprite_ids = {3002};

  ItemType fluid_t;
  fluid_t.server_id = 403;
  fluid_t.client_id = 403;
  fluid_t.group = ItemGroup::Fluid;
  fluid_t.sprite_ids = {3003};

  ItemType ground_t;
  ground_t.server_id = 404;
  ground_t.client_id = 404;
  ground_t.group = ItemGroup::Ground;
  ground_t.sprite_ids = {3004};

  ItemType roof_t;
  roof_t.server_id = 405;
  roof_t.client_id = 405;
  roof_t.group = ItemGroup::Ground;
  roof_t.sprite_ids = {3005};

  ItemType uncached_t;
  uncached_t.server_id = 406;
  uncached_t.client_id = 406;
  uncached_t.sprite_ids = {3006};

  cd.getMutableItemDefinitionStore().setItems(
      {elev_t, top_t, fluid_t, ground_t, roof_t, uncached_t});

  ChunkedMap map;
  map.createNew(64, 64, 1098);

  // Elevation clamp <= 24px: 2x elev(16) = 32 -> clamped to 24px
  // Top item rect is [-24..8, -24..8] on tile (20, 20, 7).
  // From NW tile (19, 19, 7), local offset (10, 10) -> tile (20,20) local (-22, -22) -> inside [-24..8)!
  // Whereas (6, 6) -> tile (20,20) local (-26, -26) -> OUTSIDE [-24..8) because clamped at 24!
  const Position elev_pos{20, 20, 7};
  auto *etile = map.getOrCreateTile(elev_pos);
  etile->addItem(makeTypedItem(401, cd.getItemTypeByServerId(401)));
  etile->addItem(makeTypedItem(401, cd.getItemTypeByServerId(401)));
  etile->addItem(makeTypedItem(402, cd.getItemTypeByServerId(402)));

  PixelPerfectSelectionStrategy strategy(&cd);
  SelectionPickContext ctx;
  ctx.sprite_manager = &sm;
  ctx.current_floor = 7;

  const SelectionEntry hit_elev =
      strategy.selectAt(&map, {19, 19, 7}, {10.0f, 10.0f}, ctx);
  require(hit_elev.isValid() && hit_elev.item_id == 402 &&
              hit_elev.getPosition() == elev_pos,
          "elevated item shifted by 24px must be hit at (-22,-22)");

  const SelectionEntry miss_over_clamp =
      strategy.selectAt(&map, {19, 19, 7}, {6.0f, 6.0f}, ctx);
  require(!miss_over_clamp.isValid(),
          "elevation must clamp at 24px (pixel -26,-26 must miss)");

  // Fluid Chebyshev r = 4: opaque at (16, 16) -> (12, 12) hits, (10, 16) misses
  const Position fluid_pos{25, 25, 7};
  map.getOrCreateTile(fluid_pos)->addItem(
      makeTypedItem(403, cd.getItemTypeByServerId(403)));
  const SelectionEntry hit_fluid =
      strategy.selectAt(&map, fluid_pos, {12.0f, 12.0f}, ctx);
  require(hit_fluid.isValid() && hit_fluid.item_id == 403,
          "fluid item must hit within Chebyshev r=4");
  const SelectionEntry miss_fluid =
      strategy.selectAt(&map, fluid_pos, {10.0f, 16.0f}, ctx);
  require(!miss_fluid.isValid(), "fluid item must miss at distance 6");

  // Single-click & hover stay strictly on active_floor (REDUX parity):
  // Even with VisibleFloors/AllFloors and show_all_floors=true, a transparent
  // pixel on floor 5 MUST NOT fall through to floor 7.
  map.getOrCreateTile({30, 30, 5})
      ->setGround(makeTypedItem(405, cd.getItemTypeByServerId(405)));
  map.getOrCreateTile({28, 28, 7})
      ->setGround(makeTypedItem(404, cd.getItemTypeByServerId(404)));

  SelectionSettings sel_settings;
  ViewSettings view;
  view.show_all_floors = true;
  ctx.selection_settings = &sel_settings;
  ctx.view_settings = &view;
  ctx.current_floor = 5;

  for (SelectionFloorScope scope :
       {SelectionFloorScope::VisibleFloors, SelectionFloorScope::AllFloors}) {
    sel_settings.floor_scope = scope;
    const SelectionEntry hit_upper =
        strategy.selectAt(&map, {30, 30, 5}, {8.0f, 16.0f}, ctx);
    require(hit_upper.isValid() && hit_upper.getPosition() == Position{30, 30, 5},
            "active floor opaque pixel must win");

    const SelectionEntry miss_lower =
        strategy.selectAt(&map, {30, 30, 5}, {24.0f, 16.0f}, ctx);
    require(!miss_lower.isValid(),
            "single-click must NOT fall through to lower floor");

    const HoverTargetInfo hover_lower =
        strategy.pickHoverTarget(&map, {30, 30, 5}, {24.0f, 16.0f}, ctx);
    require(!hover_lower.isValid(),
            "hover must NOT fall through to lower floor");
  }

  // pickHoverTarget MUST NOT trigger lazy decode (allow_lazy_decode = false)
  const Position hover_pos{40, 40, 7};
  map.getOrCreateTile(hover_pos)->addItem(
      makeTypedItem(406, cd.getItemTypeByServerId(406)));
  sel_settings.floor_scope = SelectionFloorScope::CurrentFloor;
  ctx.current_floor = 7;

  const size_t decodes_before = src->decode_calls;
  const HoverTargetInfo hover_miss =
      strategy.pickHoverTarget(&map, hover_pos, {16.0f, 16.0f}, ctx);
  require(!hover_miss.isValid(),
          "uncached sprite must not hit during 0-I/O hover");
  require(src->decode_calls == decodes_before,
          "pickHoverTarget MUST perform zero sprite decodes");

  // Click (allow_lazy_decode = true) decodes and populates mask cache
  const SelectionEntry click_hit =
      strategy.selectAt(&map, hover_pos, {16.0f, 16.0f}, ctx);
  require(click_hit.isValid() && click_hit.item_id == 406,
          "click should lazily decode and hit");
  require(src->decode_calls == decodes_before + 1,
          "click should decode uncached sprite once");

  // Subsequent hover hits from cache with zero additional decodes
  const size_t decodes_after_click = src->decode_calls;
  const HoverTargetInfo hover_hit =
      strategy.pickHoverTarget(&map, hover_pos, {16.0f, 16.0f}, ctx);
  require(hover_hit.isValid() && hover_hit.entry.item_id == 406,
          "cached sprite must hit during hover");
  require(src->decode_calls == decodes_after_click,
          "cached hover must perform zero decodes");
}

void testBottomOrderSplitAndColocatedMonsterNpc() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addSolid(4001u, 32, 32);                 // ground / order-1 border / order-2 wall
  src->addRect(4002u, 32, 32, 0, 0, 12, 32);    // monster: left strip [0..12)
  src->addRect(4003u, 32, 32, 20, 0, 32, 32);   // npc: right strip [20..32)
  src->addSolid(4004u, 64, 64);                 // tall 64x64 npc overlapping monster

  SpriteManager sm(src);
  ClientDataService cd;

  ItemType ground_t;
  ground_t.server_id = 500;
  ground_t.client_id = 500;
  ground_t.group = ItemGroup::Ground;
  ground_t.sprite_ids = {4001};

  ItemType order1_t;
  order1_t.server_id = 501;
  order1_t.client_id = 501;
  order1_t.flags = ItemFlag::AlwaysOnBottom | ItemFlag::HasElevation;
  order1_t.always_on_top_order = 1;
  order1_t.elevation = 8;
  order1_t.sprite_ids = {4001};

  ItemType order2_t;
  order2_t.server_id = 502;
  order2_t.client_id = 502;
  order2_t.flags = ItemFlag::AlwaysOnBottom;
  order2_t.always_on_top_order = 2;
  order2_t.sprite_ids = {4001};

  cd.getMutableItemDefinitionStore().setItems({ground_t, order1_t, order2_t});

  auto registerOutfit = [&](uint16_t look_type, uint32_t sprite_id) {
    MapEditor::IO::ClientItem outfit;
    outfit.id = look_type;
    outfit.width = 1;
    outfit.height = 1;
    outfit.layers = 1;
    outfit.pattern_x = 1;
    outfit.pattern_y = 1;
    outfit.pattern_z = 1;
    outfit.frames = 1;
    outfit.sprite_ids = {sprite_id};
    cd.registerOutfitData(outfit);
  };
  registerOutfit(60, 4002u);
  registerOutfit(61, 4003u);
  registerOutfit(62, 4004u);

  ChunkedMap map;
  map.createNew(64, 64, 1098);

  // 1) 2-pass AlwaysOnBottom order split: order-2 placed at stack idx 0 before
  // order-1 (idx 1, elev=8) must still render and hit ON TOP of order-1 and
  // inherit order-1's 8px elevation.
  const Position p_bot{12, 12, 7};
  auto *btile = map.getOrCreateTile(p_bot);
  btile->addItemDirect(makeTypedItem(502, cd.getItemTypeByServerId(502)));
  btile->addItemDirect(makeTypedItem(501, cd.getItemTypeByServerId(501)));

  PixelPerfectSelectionStrategy strategy(&cd);
  ViewSettings view;
  view.show_creatures = true;
  SelectionPickContext ctx;
  ctx.sprite_manager = &sm;
  ctx.view_settings = &view;
  ctx.current_floor = 7;

  const SelectionEntry hit_order2 =
      strategy.selectAt(&map, p_bot, {16.0f, 16.0f}, ctx);
  require(hit_order2.isValid() && hit_order2.item_id == 502 &&
              hit_order2.getStackIndex() == 0u,
          "order-2 AlwaysOnBottom must beat order-1 regardless of raw stack order");

  // Order-2 is shifted by order-1's 8px elevation -> rect [-8..24, -8..24].
  const SelectionEntry hit_order2_elev =
      strategy.selectAt(&map, {11, 11, 7}, {28.0f, 28.0f}, ctx);
  require(hit_order2_elev.isValid() && hit_order2_elev.getPosition() == p_bot &&
              hit_order2_elev.item_id == 502,
          "order-2 AlwaysOnBottom must inherit order-1 cumulative elevation");

  // Pixel (28, 28) is outside elevated order-2 [-8..24) -> falls through to order-1.
  const SelectionEntry hit_order1 =
      strategy.selectAt(&map, p_bot, {28.0f, 28.0f}, ctx);
  require(hit_order1.isValid() && hit_order1.item_id == 501 &&
              hit_order1.getStackIndex() == 1u,
          "order-1 AlwaysOnBottom must be hit where elevated order-2 does not cover");

  // 2) Co-located Monster + NPC: both creatures must be hit-testable, with NPC
  // tested before Monster (reverse painter's order).
  const Position p_co{20, 20, 7};
  auto *ctile = map.getOrCreateTile(p_co);
  ctile->setGround(makeTypedItem(500, cd.getItemTypeByServerId(500)));

  Creature monster;
  monster.name = "Orc";
  monster.is_npc = false;
  monster.outfit.lookType = 60;
  ctile->setMonster(std::make_unique<Creature>(monster));

  Creature npc;
  npc.name = "Merchant";
  npc.is_npc = true;
  npc.outfit.lookType = 61;
  ctile->setNpc(std::make_unique<Creature>(npc));

  const SelectionEntry hit_npc_only =
      strategy.selectAt(&map, p_co, {24.0f, 16.0f}, ctx);
  require(hit_npc_only.isValid() &&
              hit_npc_only.getType() == EntityType::Creature &&
              hit_npc_only.getPosition() == p_co,
          "clicking co-located NPC-only pixel must hit creature");

  const SelectionEntry hit_mon_only =
      strategy.selectAt(&map, p_co, {6.0f, 16.0f}, ctx);
  require(hit_mon_only.isValid() &&
              hit_mon_only.getType() == EntityType::Creature &&
              hit_mon_only.getPosition() == p_co,
          "clicking co-located Monster-only pixel must hit creature");

  const SelectionEntry hit_gap =
      strategy.selectAt(&map, p_co, {16.0f, 16.0f}, ctx);
  require(hit_gap.isValid() && hit_gap.getType() == EntityType::Ground &&
              hit_gap.getPosition() == p_co,
          "transparent gap between co-located Monster and NPC must hit ground");

  // Overlap: 64x64 NPC drawn over 32x32 Monster -> NPC bounds [-32..32) win.
  Creature tall_npc;
  tall_npc.name = "TallNpc";
  tall_npc.is_npc = true;
  tall_npc.outfit.lookType = 62;
  ctile->setNpc(std::make_unique<Creature>(tall_npc));
  const PixelPerfectHitTester tester(&cd, &sm, nullptr, ctx);
  const HoverTargetInfo overlap_hit =
      tester.findHitOnTile(ctile, p_co, {6.0f, 16.0f}, true);
  require(overlap_hit.isValid() &&
              overlap_hit.entry.getType() == EntityType::Creature &&
              overlap_hit.rect_min_local_px.x == -32.0f &&
              overlap_hit.rect_min_local_px.y == -32.0f,
          "overlapping co-located NPC must be hit before Monster");
}

} // namespace

TME_TEST_MAIN(PixelPerfectSelectionTests) {
  try {
    testAlphaFallthroughAndTallSeOverhang();
    testReverseFourStagePriorityAndVisibilityGating();
    testElevationClampFluidRadiusMultiFloorAndZeroIoHover();
    testBottomOrderSplitAndColocatedMonsterNpc();
    std::cout << "PixelPerfectSelectionTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "PixelPerfectSelectionTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
