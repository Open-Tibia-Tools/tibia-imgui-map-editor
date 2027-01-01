#include "Application/EditorSession.h"
#include "Rendering/Selection/MagicWandSelector.h"
#include "Rendering/Selection/SmartSelectionStrategy.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapInstance.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Selection/LassoSelectionProcessor.h"
#include "Services/Selection/SelectionService.h"
#include "Services/SettingsRegistry.h"
#include "Services/ViewSettings.h"
#include "Tests/TestEntry.h"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

using MapEditor::Rendering::MagicWandPreviewCache;
using MapEditor::Rendering::MagicWandSelector;
using MapEditor::Rendering::SelectionPickContext;
using MapEditor::Rendering::SmartSelectionStrategy;
using MapEditor::Brushes::BrushRegistry;
using MapEditor::Brushes::EdgeType;
using MapEditor::Brushes::GroundBrush;
using MapEditor::Brushes::WallAlign;
using MapEditor::Brushes::WallBrush;
using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::Item;
using MapEditor::Domain::ItemDefinition;
using MapEditor::Domain::ItemFlag;
using MapEditor::Domain::ItemGroup;
using MapEditor::Domain::ItemTypeEnum;
using MapEditor::Domain::MagicWandMode;
using MapEditor::Domain::Position;
using MapEditor::Domain::SelectionSettings;
using MapEditor::Services::ClientDataService;
using MapEditor::Services::ConfigService;
using MapEditor::Services::SettingsRegistry;
using MapEditor::Services::Selection::SelectionService;

void require(bool cond, const char *msg) {
  if (!cond) throw std::runtime_error(msg);
}

void testSymmetricRawAndGroundBrush() {
  BrushRegistry registry;
  ClientDataService client_data;
  std::vector<ItemDefinition> defs;
  auto addDef = [&](uint16_t id, uint32_t client_id, uint32_t sprite_id,
                    const char *name, ItemGroup grp = ItemGroup::None) {
    ItemDefinition d; d.server_id = id; d.client_id = client_id; d.name = name; d.group = grp;
    if (sprite_id != 0) d.sprite_ids.push_back(sprite_id);
    defs.push_back(std::move(d));
  };

  addDef(384, 384, 9001, "dirt floor", ItemGroup::Ground);
  addDef(5640, 384, 9001, "stone wall", ItemGroup::None);
  addDef(6000, 6000, 9999, "stone wall", ItemGroup::None);
  addDef(100, 100, 1000, "grass", ItemGroup::Ground);
  addDef(101, 101, 1001, "Grass", ItemGroup::Ground);
  addDef(700, 777, 7000, "crate alpha", ItemGroup::None);
  addDef(701, 777, 7000, "crate beta", ItemGroup::None);
  client_data.getMutableItemDefinitionStore().setItems(std::move(defs));

  auto ropespot = std::make_unique<GroundBrush>("cave ropespot", 384, registry);
  ropespot->addGroundItem(384, 10);
  registry.addBrush(std::move(ropespot));
  // Mimic borders.xml listing 5640 to ensure ground-slot 5640 isn't hijacked.
  {
    MapEditor::Brushes::BorderBlock borderBlock;
    borderBlock.setGroup(1);
    borderBlock.addItem(EdgeType::N, 5640, 1);
    registry.registerBorderBlockMetadata(borderBlock);
  }

  auto grass = std::make_unique<GroundBrush>("grass", 100, registry);
  grass->addGroundItem(100, 10);
  registry.addBrush(std::move(grass));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  map.getOrCreateTile({5, 5, 7})->setGround(std::make_unique<Item>(384));
  map.getOrCreateTile({6, 5, 7})->setGround(std::make_unique<Item>(5640));
  map.getOrCreateTile({7, 5, 7})->addItem(std::make_unique<Item>(6000));

  map.getOrCreateTile({5, 10, 7})->setGround(std::make_unique<Item>(100));
  map.getOrCreateTile({6, 10, 7})->setGround(std::make_unique<Item>(101));

  map.getOrCreateTile({12, 12, 7})->addItem(std::make_unique<Item>(700));
  map.getOrCreateTile({15, 12, 7})->addItem(std::make_unique<Item>(701));

  SelectionService sel;
  SmartSelectionStrategy smart(&client_data);
  SelectionPickContext ctx{};
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 20, 20};

  for (MagicWandMode mode : {MagicWandMode::Viewport, MagicWandMode::Neighbour}) {
    MagicWandSelector::select(&map, sel, smart, {5, 5, 7}, {1, 1}, ctx, mode, vp, false, &registry, &client_data);
    require(sel.isGroundSelected({5, 5, 7}) && sel.isGroundSelected({6, 5, 7}), "384 must select visual duplicate ground 5640");
    require(!sel.isItemSelected({7, 5, 7}, 0), "384 must not select unrelated stone wall 6000");
    MagicWandSelector::select(&map, sel, smart, {6, 5, 7}, {1, 1}, ctx, mode, vp, false, &registry, &client_data);
    require(sel.isGroundSelected({5, 5, 7}) && sel.isGroundSelected({6, 5, 7}), "5640 must adopt GroundBrush and select 384");
    require(!sel.isItemSelected({7, 5, 7}, 0), "5640 visual-only adoption must not leak to stone wall 6000");
    MagicWandSelector::select(&map, sel, smart, {5, 10, 7}, {1, 1}, ctx, mode, vp, false, &registry, &client_data);
    require(sel.isGroundSelected({5, 10, 7}) && sel.isGroundSelected({6, 10, 7}), "100 must select same-name RAW ground 101");
    MagicWandSelector::select(&map, sel, smart, {6, 10, 7}, {1, 1}, ctx, mode, vp, false, &registry, &client_data);
    require(sel.isGroundSelected({5, 10, 7}) && sel.isGroundSelected({6, 10, 7}), "101 must adopt GroundBrush and select 100");
  }
  MagicWandSelector::select(&map, sel, smart, {12, 12, 7}, {1, 1}, ctx, MagicWandMode::Viewport, vp, false, &registry, &client_data);
  require(sel.isItemSelected({12, 12, 7}, 0) && sel.isItemSelected({15, 12, 7}, 0), "ItemFamily must match visual duplicates");
}

void buildTwoRoomHouse(ChunkedMap &map, BrushRegistry &registry,
                       ClientDataService &client_data) {
  std::vector<ItemDefinition> defs;
  auto add = [&](uint16_t id, const char *name, ItemGroup grp, ItemFlag flags,
                 int8_t order, ItemTypeEnum itype = ItemTypeEnum::None) {
    ItemDefinition d; d.server_id = id; d.client_id = id; d.name = name;
    d.group = grp; d.flags = flags; d.always_on_top_order = order; d.item_type = itype;
    defs.push_back(std::move(d));
  };
  add(200, "wooden floor", ItemGroup::Ground, ItemFlag::None, 0);
  add(300, "blue bed", ItemGroup::None, ItemFlag::None, 0, ItemTypeEnum::Bed);
  add(400, "stone wall", ItemGroup::None,
      ItemFlag::Unpassable | ItemFlag::BlockMissiles, 2);
  add(401, "stone wall", ItemGroup::None,
      ItemFlag::Unpassable | ItemFlag::BlockMissiles, 2);
  add(500, "wooden door", ItemGroup::None, ItemFlag::None, 0,
      ItemTypeEnum::Door);
  client_data.getMutableItemDefinitionStore().setItems(std::move(defs));

  auto wood = std::make_unique<GroundBrush>("Wooden Floor", 200, registry);
  wood->addGroundItem(200, 10);
  registry.addBrush(std::move(wood));

  auto wall = std::make_unique<WallBrush>("Stone Wall", 400, registry);
  wall->addWallItem(WallAlign::Horizontal, 400, 10);
  wall->addWallItem(WallAlign::Vertical, 401, 10);
  registry.addBrush(std::move(wall));

  map.createNew(32, 32, 1098);
  for (int32_t y = 1; y <= 5; ++y) {
    for (int32_t x = 1; x <= 9; ++x) {
      auto *t = map.getOrCreateTile({x, y, 7});
      t->setGround(std::make_unique<Item>(200));
      const bool outer_wall = (x == 1 || x == 9 || y == 1 || y == 5);
      const bool mid_wall = (x == 5 && y != 3);
      if (outer_wall || mid_wall) {
        t->addItem(std::make_unique<Item>((y == 1 || y == 5) ? 400 : 401));
      } else if (x == 5 && y == 3) {
        t->addItem(std::make_unique<Item>(500));
      }
    }
  }
  // Outside wooden floor (must stay excluded when constrained to Room A).
  map.getOrCreateTile({1, 6, 7})->setGround(std::make_unique<Item>(200));
  map.getOrCreateTile({11, 3, 7})->setGround(std::make_unique<Item>(200));

  // Beds in Room A (two adjacent, one separate), Room B, and one on dividing wall.
  map.getOrCreateTile({2, 2, 7})->addItem(std::make_unique<Item>(300));
  map.getOrCreateTile({3, 2, 7})->addItem(std::make_unique<Item>(300));
  map.getOrCreateTile({3, 4, 7})->addItem(std::make_unique<Item>(300));
  map.getOrCreateTile({7, 2, 7})->addItem(std::make_unique<Item>(300));
  map.getOrCreateTile({8, 4, 7})->addItem(std::make_unique<Item>(300));
  map.getOrCreateTile({5, 2, 7})->addItem(std::make_unique<Item>(300));
}

void testRoomConstraintTwoRoomHouse() {
  BrushRegistry registry;
  ClientDataService client_data;
  ChunkedMap map;
  buildTwoRoomHouse(map, registry, client_data);

  SelectionService sel;
  SmartSelectionStrategy smart(&client_data);
  SelectionPickContext ctx{};
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 20, 20};

  for (MagicWandMode mode : {MagicWandMode::Viewport, MagicWandMode::Neighbour}) {
    // 1) Beds constrained strictly inside Room A (not Room B, not on wall).
    MagicWandSelector::select(&map, sel, smart, {2, 2, 7}, {1, 1}, ctx, mode, vp, false, &registry, &client_data, true);
    const bool expect_distant_bed = (mode == MagicWandMode::Viewport);
    require(sel.isItemSelected({2, 2, 7}, 0) && sel.isItemSelected({3, 2, 7}, 0) &&
                sel.isItemSelected({3, 4, 7}, 0) == expect_distant_bed,
            "Constrained bed selection must respect mode inside Room A");
    require(!sel.isItemSelected({7, 2, 7}, 0) && !sel.isItemSelected({8, 4, 7}, 0),
            "Constrained bed selection must exclude Room B beds");
    require(!sel.isItemSelected({5, 2, 7}, 1), "Constrained non-ground selection must exclude wall tiles");
    // 2) Wooden floor includes Room A interior AND grounds under its walls/door/corners.
    MagicWandSelector::select(&map, sel, smart, {3, 3, 7}, {1, 1}, ctx, mode, vp, false, &registry, &client_data, true);
    for (int32_t y = 1; y <= 5; ++y)
      for (int32_t x = 1; x <= 5; ++x)
        require(sel.isGroundSelected({x, y, 7}), "Constrained floor must include Room A interior and wall ring");
    require(!sel.isGroundSelected({6, 3, 7}) && !sel.isGroundSelected({9, 3, 7}), "Must not leak into Room B");
    require(!sel.isGroundSelected({1, 6, 7}) && !sel.isGroundSelected({11, 3, 7}), "Must not leak outside walls");
    // 3) WallBrush is exempt from room constraint.
    MagicWandSelector::select(&map, sel, smart, {1, 2, 7}, {1, 1}, ctx, mode, vp, false, &registry, &client_data, true);
    require(sel.isItemSelected({1, 2, 7}, 0) && sel.isItemSelected({5, 2, 7}, 0) && sel.isItemSelected({9, 2, 7}, 0),
            "WallBrush must stay exempt from room constraint");
  }
  MagicWandSelector::select(&map, sel, smart, {2, 2, 7}, {1, 1}, ctx, MagicWandMode::Viewport, vp, false, &registry, &client_data, false);
  require(sel.isItemSelected({2, 2, 7}, 0) && sel.isItemSelected({7, 2, 7}, 0), "Unconstrained Viewport covers both rooms");
}

void testPreviewParityAndTomlRoundTrip() {
  BrushRegistry registry;
  ClientDataService client_data;
  ChunkedMap map;
  buildTwoRoomHouse(map, registry, client_data);

  SelectionService sel;
  SmartSelectionStrategy smart(&client_data);
  SelectionPickContext ctx{};
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 20, 20};
  MagicWandPreviewCache cache;

  // Constrained room floor preview must match select() entry-for-entry.
  MagicWandSelector::computePreview(&map, smart, {3, 3, 7}, {1, 1}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &client_data, true, cache);
  require(cache.preview.valid && cache.preview.tiles.size() == 25, "Room A floor preview must report 25 tiles");
  require(!cache.preview.target_label.empty() && !cache.preview.additive, "Preview must populate target label and replace flag");
  const size_t count = MagicWandSelector::select(&map, sel, smart, {3, 3, 7}, {1, 1}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &client_data, true);
  require(count == cache.preview.entries.size(), "Preview entry count must equal select() count");
  for (const auto &entry : cache.preview.entries) require(sel.isSelected(entry.id), "Every preview entry must be selected");
  MagicWandSelector::computePreview(&map, smart, {3, 3, 7}, {1, 1}, ctx, MagicWandMode::Neighbour, vp, true, &registry, &client_data, true, cache);
  require(cache.preview.valid && cache.preview.additive && cache.preview.tiles.size() == 25, "Cache hit must update additive flag");

  // TOML persistence round-trip for magic_wand_constrain_to_room.
  const auto uniq = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto tmp_path = std::filesystem::temp_directory_path() /
      ("tme_magic_wand_settings_test_" + std::to_string(uniq) + ".toml");
  {
    ConfigService empty_cfg; SelectionSettings defaults; defaults.magic_wand_constrain_to_room = true;
    SettingsRegistry::loadSelectionSettings(empty_cfg, defaults);
    require(!defaults.magic_wand_constrain_to_room, "missing config key must default false");
  }
  {
    SelectionSettings saved; saved.magic_wand_constrain_to_room = true;
    ConfigService write_cfg; write_cfg.setConfigPath(tmp_path);
    SettingsRegistry::saveSelectionSettings(write_cfg, saved);
    require(write_cfg.save(), "ConfigService::save failed");
  }
  {
    ConfigService read_cfg; read_cfg.setConfigPath(tmp_path);
    require(read_cfg.load(), "ConfigService::load failed");
    SelectionSettings reloaded; SettingsRegistry::loadSelectionSettings(read_cfg, reloaded);
    require(reloaded.magic_wand_constrain_to_room, "magic_wand_constrain_to_room round-trip failed");
  }
  std::error_code ec; std::filesystem::remove(tmp_path, ec);
}

void testConnectedBorderChainAndRemoteBorderOrigin() {
  BrushRegistry registry;
  ClientDataService client_data;
  std::vector<ItemDefinition> defs;
  auto addDef = [&](uint16_t id, const char *name, ItemGroup grp, bool is_border) {
    ItemDefinition d; d.server_id = id; d.client_id = id; d.name = name; d.group = grp;
    if (is_border) { d.flags = ItemFlag::AlwaysOnBottom; d.always_on_top_order = 1; }
    defs.push_back(std::move(d));
  };
  addDef(4526, "grass", ItemGroup::Ground, false);
  addDef(4554, "gravel", ItemGroup::Ground, false);
  addDef(4543, "grass border", ItemGroup::None, true);
  addDef(4544, "grass border", ItemGroup::None, true);
  client_data.getMutableItemDefinitionStore().setItems(std::move(defs));

  auto grass = std::make_unique<GroundBrush>("grass", 4526, registry);
  grass->addGroundItem(4526, 10);
  GroundBrush::BorderRule rule;
  rule.targetNone = true;
  rule.outer = true;
  rule.block.addItem(EdgeType::E, 4543, 10);
  rule.block.addItem(EdgeType::S, 4544, 10);
  grass->addBorderRule(rule);
  registry.addBrush(std::move(grass));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  map.getOrCreateTile({2, 2, 7})->setGround(std::make_unique<Item>(4526));
  auto putBorderTile = [&](int32_t x, uint16_t border_id) {
    auto *t = map.getOrCreateTile({x, 2, 7});
    t->setGround(std::make_unique<Item>(4554));
    t->addItem(std::make_unique<Item>(border_id));
  };
  putBorderTile(3, 4543);
  putBorderTile(4, 4544);
  putBorderTile(5, 4544);
  putBorderTile(6, 4543);
  map.getOrCreateTile({7, 2, 7})->setGround(std::make_unique<Item>(4526));
  map.getOrCreateTile({8, 2, 7})->setGround(std::make_unique<Item>(4554));
  putBorderTile(9, 4544);
  map.getOrCreateTile({10, 2, 7})->setGround(std::make_unique<Item>(4526));

  SelectionService sel;
  SmartSelectionStrategy smart(&client_data);
  SelectionPickContext ctx{};
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 20, 20};

  // Origin on grass (2,2), remote border (4,2), or second grass island (7,2)
  // must pull in both islands + border chain symmetrically without crossing bare gravel (8,2).
  for (int32_t sx : {2, 4, 7}) {
    MagicWandSelector::select(&map, sel, smart, {sx, 2, 7}, {1, 1}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &client_data);
    require(sel.isGroundSelected({2, 2, 7}) && sel.isGroundSelected({7, 2, 7}), "border bridge must connect grass islands");
    for (int32_t x = 3; x <= 6; ++x) require(sel.isItemSelected({x, 2, 7}, 0), "must select contiguous border chain");
    require(!sel.isItemSelected({9, 2, 7}, 0) && !sel.isGroundSelected({10, 2, 7}), "must not cross bare gravel gap");
  }
  for (int32_t dy = 0; dy < 2; ++dy)
    for (int32_t dx = 0; dx < 2; ++dx) {
      map.getOrCreateTile({2 + dx, 10 + dy, 7})->setGround(std::make_unique<Item>(4526));
      map.getOrCreateTile({5 + dx, 13 + dy, 7})->setGround(std::make_unique<Item>(4526));
    }
  auto putSandBorder = [&](int32_t x, int32_t y, uint16_t bid) {
    auto *t = map.getOrCreateTile({x, y, 7}); t->setGround(std::make_unique<Item>(4554)); t->addItem(std::make_unique<Item>(bid));
  };
  putSandBorder(4, 11, 4543); putSandBorder(4, 12, 4544);
  for (const Position seed : {Position{2, 10, 7}, Position{6, 14, 7}}) {
    MagicWandSelector::select(&map, sel, smart, seed, {1, 1}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &client_data);
    require(sel.size() == 10u && sel.isGroundSelected({2, 10, 7}) && sel.isGroundSelected({6, 14, 7}) &&
                sel.isItemSelected({4, 11, 7}, 0) && sel.isItemSelected({4, 12, 7}, 0), "pinched islands mismatch");
  }
}

void testNoArtificial16kFloodFillCap() {
  BrushRegistry registry;
  ClientDataService client_data;
  std::vector<ItemDefinition> defs;
  ItemDefinition d;
  d.server_id = 4526; d.client_id = 4526; d.name = "jungle grass"; d.group = ItemGroup::Ground;
  defs.push_back(std::move(d));
  client_data.getMutableItemDefinitionStore().setItems(std::move(defs));
  auto grass = std::make_unique<GroundBrush>("jungle grass", 4526, registry);
  grass->addGroundItem(4526, 10);
  registry.addBrush(std::move(grass));

  ChunkedMap map;
  map.createNew(256, 256, 1098);
  for (int32_t y = 10; y < 150; ++y) {
    for (int32_t x = 10; x < 150; ++x) {
      map.getOrCreateTile({x, y, 7})->setGround(std::make_unique<Item>(4526));
    }
  }
  SelectionService sel;
  SmartSelectionStrategy smart(&client_data);
  SelectionPickContext ctx{};
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 200, 200};
  const size_t expected = 140u * 140u;

  for (const auto &[mode, room] : std::vector<std::pair<MagicWandMode, bool>>{
           {MagicWandMode::Neighbour, false},
           {MagicWandMode::Neighbour, true},
           {MagicWandMode::Viewport, true}}) {
    const size_t n = MagicWandSelector::select(&map, sel, smart, {80, 80, 7},
        {1, 1}, ctx, mode, vp, false, &registry, &client_data, room);
    require(n == expected && sel.size() == expected,
            "Magic Wand must select all 19600 tiles without 16k cap or diamond clip");
  }

  MagicWandPreviewCache cache;
  MagicWandSelector::computePreview(&map, smart, {80, 80, 7}, {1, 1}, ctx,
      MagicWandMode::Neighbour, vp, false, &registry, &client_data, true, cache);
  require(cache.preview.valid && cache.preview.revision > 0 && cache.preview.tiles.size() == expected,
          "Preview must return all 19600 tiles with nonzero revision");
  for (size_t i = 1; i < cache.preview.tiles.size(); ++i) {
    const auto &a = cache.preview.tiles[i - 1], &b = cache.preview.tiles[i];
    require(a.y < b.y || (a.y == b.y && a.x < b.x), "Preview tiles must be sorted by (y, x)");
  }
}

void testCrossBrushIsolationAndCacheInvalidation() {
  BrushRegistry registry; ClientDataService cd;
  auto mk = [](uint16_t id, const char *n, ItemGroup g = ItemGroup::None, ItemTypeEnum t = ItemTypeEnum::None) {
    ItemDefinition d; d.server_id = id; d.client_id = id; d.name = n; d.group = g; d.item_type = t; return d;
  };
  cd.getMutableItemDefinitionStore().setItems({
      mk(400, "stone wall"), mk(500, "closed door", ItemGroup::None, ItemTypeEnum::Door),
      mk(410, "wood wall"), mk(510, "closed door", ItemGroup::None, ItemTypeEnum::Door),
      mk(100, "grass", ItemGroup::Ground), mk(101, "gravel", ItemGroup::Ground), mk(103, "grass")});
  auto sw = std::make_unique<WallBrush>("stone wall", 400, registry);
  sw->addWallItem(WallAlign::Horizontal, 400, 10);
  MapEditor::Brushes::DoorNode d1; d1.type = MapEditor::Brushes::DoorType::Normal; d1.items = {500};
  sw->addDoorItem(WallAlign::Horizontal, d1); registry.addBrush(std::move(sw));
  auto ww = std::make_unique<WallBrush>("wood wall", 410, registry);
  ww->addWallItem(WallAlign::Horizontal, 410, 10);
  MapEditor::Brushes::DoorNode d2; d2.type = MapEditor::Brushes::DoorType::Normal; d2.items = {510};
  ww->addDoorItem(WallAlign::Horizontal, d2); registry.addBrush(std::move(ww));
  auto gr = std::make_unique<GroundBrush>("grass", 100, registry); gr->addGroundItem(100, 10); registry.addBrush(std::move(gr));

  ChunkedMap map; map.createNew(32, 32, 1098);
  map.getOrCreateTile({2, 2, 7})->addItem(std::make_unique<Item>(500));
  map.getOrCreateTile({3, 2, 7})->addItem(std::make_unique<Item>(510));
  map.getOrCreateTile({2, 6, 7})->setGround(std::make_unique<Item>(100));
  auto *nb = map.getOrCreateTile({3, 6, 7});
  nb->setGround(std::make_unique<Item>(101)); nb->addItem(std::make_unique<Item>(103));

  SelectionService sel; SmartSelectionStrategy smart(&cd);
  MapEditor::Services::ViewSettings vs; SelectionPickContext ctx{}; ctx.view_settings = &vs;
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 10, 10};
  MagicWandSelector::select(&map, sel, smart, {2, 2, 7}, {1, 1}, ctx, MagicWandMode::Viewport, vp, false, &registry, &cd);
  require(sel.isItemSelected({2, 2, 7}, 0) && !sel.isItemSelected({3, 2, 7}, 0), "door name must not leak across WallBrushes");
  MagicWandSelector::select(&map, sel, smart, {2, 6, 7}, {1, 1}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &cd);
  require(sel.isGroundSelected({2, 6, 7}) && !sel.isItemSelected({3, 6, 7}, 0), "non-border item sharing ground name must not bridge");

  MagicWandPreviewCache cache; ctx.map_mutation_epoch = 1;
  MagicWandSelector::computePreview(&map, smart, {2, 2, 7}, {1, 1}, ctx, MagicWandMode::Viewport, vp, false, &registry, &cd, false, cache);
  const uint64_t r1 = cache.preview.revision;
  ctx.map_mutation_epoch = 2;
  MagicWandSelector::computePreview(&map, smart, {2, 2, 7}, {1, 1}, ctx, MagicWandMode::Viewport, vp, false, &registry, &cd, false, cache);
  const uint64_t r2 = cache.preview.revision;
  vs.show_creatures = false;
  MagicWandSelector::computePreview(&map, smart, {2, 2, 7}, {1, 1}, ctx, MagicWandMode::Viewport, vp, false, &registry, &cd, false, cache);
  require(r2 > r1 && cache.preview.revision > r2, "preview cache must invalidate on map_mutation_epoch and show_creatures");
}

struct TestCamera final : MapEditor::Domain::ICoordinateTransformer {
  Position screenToTile(const glm::vec2 &p) const override { return {int32_t(p.x) / 32, int32_t(p.y) / 32, 7}; }
  glm::vec2 tileToScreen(const Position &p) const override { return {float(p.x) * 32.0f, float(p.y) * 32.0f}; }
  glm::vec2 getCameraPosition() const override { return {0.0f, 0.0f}; }
  float getZoom() const override { return 1.0f; }
  int getCurrentFloor() const override { return 7; }
  glm::vec2 getViewportPos() const override { return {0.0f, 0.0f}; }
  glm::vec2 getViewportSize() const override { return {512.0f, 512.0f}; }
};

void testLassoConcaveAndModes() {
  using MapEditor::Services::Selection::LassoSelectionProcessor;
  auto map = std::make_unique<ChunkedMap>(); map->createNew(16, 16, 1098);
  for (int32_t y = 2; y <= 6; ++y)
    for (int32_t x = 2; x <= 7; ++x)
      map->getOrCreateTile({x, y, 7})->setGround(std::make_unique<Item>(100));
  MapEditor::AppLogic::EditorSession session(std::make_unique<MapEditor::Domain::MapInstance>(std::move(map)), 1);
  TestCamera cam; SelectionSettings ss; MapEditor::Services::ViewSettings vs;
  // U-shaped polygon wrapping arms [2..3] and [6..7] and bar [y=5..6], leaving notch [4..5, y=2..4] outside.
  const std::vector<glm::vec2> u_poly = {{66, 66}, {120, 66}, {120, 168}, {200, 168}, {200, 66}, {254, 66}, {254, 222}, {66, 222}};
  LassoSelectionProcessor::process(&session, cam, &ss, u_poly, LassoSelectionProcessor::SelectionMode::Replace, &vs);
  auto &sel = session.getSelectionService();
  require(sel.isGroundSelected({2, 2, 7}) && sel.isGroundSelected({7, 2, 7}) && sel.isGroundSelected({4, 6, 7}) &&
              !sel.isGroundSelected({4, 2, 7}) && !sel.isGroundSelected({5, 3, 7}), "Lasso Replace must respect concave U-notch");
  const std::vector<glm::vec2> notch_box = {{130, 66}, {158, 66}, {158, 94}, {130, 94}};
  LassoSelectionProcessor::process(&session, cam, &ss, notch_box, LassoSelectionProcessor::SelectionMode::Add, &vs);
  require(sel.isGroundSelected({4, 2, 7}) && sel.isGroundSelected({7, 2, 7}), "Lasso Add must union notch tile");
  const std::vector<glm::vec2> arm_box = {{66, 66}, {94, 66}, {94, 94}, {66, 94}};
  LassoSelectionProcessor::process(&session, cam, &ss, arm_box, LassoSelectionProcessor::SelectionMode::Subtract, &vs);
  require(!sel.isGroundSelected({2, 2, 7}) && sel.isGroundSelected({4, 2, 7}) && sel.isGroundSelected({7, 2, 7}), "Lasso Subtract must remove arm tile only");
}

} // namespace

TME_TEST_MAIN(MagicWandTests) {
  try {
    testSymmetricRawAndGroundBrush();
    testRoomConstraintTwoRoomHouse();
    testPreviewParityAndTomlRoundTrip();
    testConnectedBorderChainAndRemoteBorderOrigin();
    testNoArtificial16kFloodFillCap();
    testCrossBrushIsolationAndCacheInvalidation();
    testLassoConcaveAndModes();
    std::cout << "MagicWandTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MagicWandTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
