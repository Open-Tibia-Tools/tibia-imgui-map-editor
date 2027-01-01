#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/EntityBrushResolver.h"
#include "Tests/TestEntry.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;

void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

bool hasMode(const std::vector<EntityBrushGroup> &groups, BrushPickMode mode,
             const IBrush *expected = nullptr) {
  for (const auto &g : groups) {
    if (g.mode == mode && !g.candidates.empty()) {
      if (!expected || g.candidates.front().brush == expected) {
        return true;
      }
    }
  }
  return false;
}

void testRegistryOnlyBrushResolution() {
  BrushRegistry reg;

  BorderBlock border_tpl;
  border_tpl.setTemplateId(1u);
  border_tpl.addItem(EdgeType::N, 110u, 10u);
  reg.registerBorderTemplate(1u, border_tpl);

  auto gb = std::make_unique<GroundBrush>("Grass", 100u, reg);
  gb->addGroundItem(100u, 10u);
  GroundBrush::BorderRule br;
  br.block = border_tpl;
  gb->addBorderRule(br);
  IBrush *gb_ptr = gb.get();
  reg.addBrush(std::move(gb));

  IBrush *bb_ptr = reg.getBorderBrush(1u);
  require(bb_ptr != nullptr, "registerBorderTemplate must create BorderBrush");

  auto wb = std::make_unique<WallBrush>("Stone Wall", 200u, reg);
  wb->addWallItem(WallAlign::Horizontal, 200u, 10u);
  wb->addDoorItem(WallAlign::Horizontal,
                  DoorNode{.type = DoorType::Normal,
                           .alignment = WallAlign::Horizontal,
                           .items = {210u},
                           .isOpen = false,
                           .isLocked = false});
  wb->addDoorItem(WallAlign::Horizontal,
                  DoorNode{.type = DoorType::Normal,
                           .alignment = WallAlign::Horizontal,
                           .items = {211u},
                           .isOpen = true,
                           .isLocked = false});
  IBrush *wb_ptr = wb.get();
  reg.addBrush(std::move(wb));

  auto door_b =
      std::make_unique<DoorBrush>("Normal Door", 210u, DoorType::Normal, reg);
  IBrush *door_ptr = door_b.get();
  reg.addBrush(std::move(door_b));

  auto doodad = std::make_unique<DoodadBrush>("Trees", 300u, reg, true);
  DoodadAlternative alt;
  alt.addSingleItem({.itemId = 300u, .chance = 10u});
  doodad->addAlternative(std::move(alt));
  IBrush *doodad_ptr = doodad.get();
  reg.addBrush(std::move(doodad));

  auto cb = std::make_unique<CarpetBrush>("Red Carpet", 400u, reg);
  cb->addAlignedItem(EdgeType::Center, 400u, 10u);
  IBrush *cb_ptr = cb.get();
  reg.addBrush(std::move(cb));

  auto tb = std::make_unique<TableBrush>("Wood Table", 500u, reg);
  tb->addAlignedItem(TableAlign::Alone, 500u, 10u);
  IBrush *tb_ptr = tb.get();
  reg.addBrush(std::move(tb));

  IBrush *crb_ptr = reg.upsertCreatureBrush("Dragon", Outfit{}, false);
  require(crb_ptr != nullptr, "creature brush must register");

  auto spb = std::make_unique<SpawnBrush>();
  IBrush *spb_ptr = spb.get();
  reg.addBrush(std::move(spb));

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position pos{10, 10, 7};
  Tile *tile = map.getOrCreateTile(pos);

  auto g_item = std::make_unique<Item>(100u);
  g_item->setOwnerBrushId(reg.getBrushId(gb_ptr));
  tile->setGround(std::move(g_item));

  tile->addItemDirect(std::make_unique<Item>(110u));
  tile->addItemDirect(std::make_unique<Item>(200u));
  tile->addItemDirect(std::make_unique<Item>(210u));
  tile->addItemDirect(std::make_unique<Item>(300u));
  tile->addItemDirect(std::make_unique<Item>(400u));
  tile->addItemDirect(std::make_unique<Item>(500u));

  tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  tile->setSpawn(std::make_unique<Spawn>(pos, 3));

  // Ground + RAW
  const auto g_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getGround(), true, &reg, nullptr, /*include_raw=*/true);
  require(g_groups.size() == 2u && g_groups[0].mode == BrushPickMode::Raw &&
              g_groups[0].primary()->rawItemId == 100u &&
              g_groups[1].mode == BrushPickMode::Ground &&
              g_groups[1].primary()->brush == gb_ptr,
          "Ground item must resolve RAW + GroundBrush");

  // Border item resolves both Ground (via border) and Border brush
  const auto border_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getItem(0), false, &reg);
  require(border_groups.size() == 2u &&
              border_groups[0].mode == BrushPickMode::Ground &&
              border_groups[0].primary()->brush == gb_ptr &&
              border_groups[1].mode == BrushPickMode::Border &&
              border_groups[1].primary()->brush == bb_ptr,
          "Border item must resolve associated GroundBrush and BorderBrush");

  // Wall, Door, Doodad, Carpet, Table
  require(EntityBrushResolver::resolveItemBrushesForMode(
              *tile, *tile->getItem(1), false, BrushPickMode::Wall, &reg)
                  .primary()
                  ->brush == wb_ptr,
          "Wall item must resolve WallBrush");
  require(EntityBrushResolver::resolveItemBrushesForMode(
              *tile, *tile->getItem(2), false, BrushPickMode::Door, &reg)
                  .primary()
                  ->brush == door_ptr,
          "Door item must resolve DoorBrush");
  require(EntityBrushResolver::queryItemDoorOpenState(
              tile, *tile->getItem(2), &reg) == std::optional<bool>(false),
          "Closed door must report open=false");
  require(EntityBrushResolver::resolveItemBrushesForMode(
              *tile, *tile->getItem(3), false, BrushPickMode::Doodad, &reg)
                  .primary()
                  ->brush == doodad_ptr,
          "Doodad item must resolve DoodadBrush");
  require(EntityBrushResolver::resolveItemBrushesForMode(
              *tile, *tile->getItem(4), false, BrushPickMode::Carpet, &reg)
                  .primary()
                  ->brush == cb_ptr,
          "Carpet item must resolve CarpetBrush");
  require(EntityBrushResolver::resolveItemBrushesForMode(
              *tile, *tile->getItem(5), false, BrushPickMode::Table, &reg)
                  .primary()
                  ->brush == tb_ptr,
          "Table item must resolve TableBrush");

  // Tile-wide registry fallback + Creature & Spawn
  const auto cr_sel = EntityBrushResolver::resolveCreatureBrushSelection(
      *tile, *tile->getCreature(), &reg);
  require(cr_sel.has_value() && cr_sel->brush == crb_ptr,
          "Creature must resolve CreatureBrush");
  const auto sp_sel =
      EntityBrushResolver::resolveSpawnBrushSelection(*tile, &reg);
  require(sp_sel.has_value() && sp_sel->brush == spb_ptr,
          "Spawn must resolve SpawnBrush");
  require(EntityBrushResolver::resolveTileBrushesForMode(
              *tile, BrushPickMode::Creature, nullptr, &reg)
                  .primary()
                  ->brush == crb_ptr,
          "resolveTileBrushesForMode Creature fallback");
  require(EntityBrushResolver::resolveTileBrushesForMode(
              *tile, BrushPickMode::Spawn, nullptr, &reg)
                  .primary()
                  ->brush == spb_ptr,
          "resolveTileBrushesForMode Spawn fallback");
}

void testPerItemIsolationWithBrushController() {
  ClientDataService cd;
  std::vector<ItemType> items;
  auto addType = [&](uint16_t sid, const char *name, auto &&cfg) {
    ItemType t{};
    t.server_id = sid;
    t.client_id = sid;
    t.name = name;
    cfg(t);
    items.push_back(std::move(t));
  };
  addType(100, "grass", [](ItemType &t) { t.group = ItemGroup::Ground; });
  addType(1209, "wooden door",
          [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
  addType(1210, "open wooden door",
          [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
  addType(1387, "magic forcefield",
          [](ItemType &t) { t.item_type = ItemTypeEnum::Teleport; });
  addType(2376, "sword", [](ItemType &t) { t.flags = ItemFlag::Pickupable; });
  addType(5001, "red carpet", [](ItemType &) {});
  addType(5002, "oak table", [](ItemType &) {});
  cd.setItems(std::move(items));

  BrushRegistry reg;
  reg.setClientDataService(&cd);

  auto gb = std::make_unique<GroundBrush>("grass_ground", 100u, reg);
  gb->addGroundItem(100u, 10u);
  auto *gb_ptr = gb.get();
  reg.addBrush(std::move(gb));

  auto wb = std::make_unique<WallBrush>("stone_wall", 1209u, reg);
  wb->addDoorItem(WallAlign::Horizontal,
                  DoorNode{.type = DoorType::Normal,
                           .alignment = WallAlign::Horizontal,
                           .items = {1209u},
                           .isOpen = false,
                           .isLocked = false});
  wb->addDoorItem(WallAlign::Horizontal,
                  DoorNode{.type = DoorType::Normal,
                           .alignment = WallAlign::Horizontal,
                           .items = {1210u},
                           .isOpen = true,
                           .isLocked = false});
  auto *wb_ptr = wb.get();
  reg.addBrush(std::move(wb));

  auto db = std::make_unique<DoodadBrush>("sword_doodad", 2376u, reg, true);
  DoodadAlternative d_alt;
  d_alt.addSingleItem({.itemId = 2376u, .chance = 10u});
  db->addAlternative(std::move(d_alt));
  auto *db_ptr = db.get();
  reg.addBrush(std::move(db));

  auto cb = std::make_unique<CarpetBrush>("red_carpet_brush", 5001u, reg);
  cb->addAlignedItem(EdgeType::Center, 5001u, 10u);
  auto *cb_ptr = cb.get();
  reg.addBrush(std::move(cb));

  auto tb = std::make_unique<TableBrush>("oak_table_brush", 5002u, reg);
  tb->addAlignedItem(TableAlign::Alone, 5002u, 10u);
  auto *tb_ptr = tb.get();
  reg.addBrush(std::move(tb));

  IBrush *creature_brush =
      reg.upsertCreatureBrush("Dragon Lord", Outfit{}, false);
  require(creature_brush != nullptr, "creature brush registered");

  ChunkedMap map;
  map.createNew(64, 64, 1525);
  Domain::History::HistoryManager history;
  BrushController brush_ctrl;
  brush_ctrl.setBrushRegistry(&reg);
  brush_ctrl.initialize(&map, &history, &cd);

  auto makeItem = [&](uint16_t sid) {
    auto it = std::make_unique<Item>(sid);
    it->setType(cd.getItemTypeByServerId(sid));
    return it;
  };

  const Position pos{18, 19, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(makeItem(100));
  tile->addItem(makeItem(1209));
  tile->addItem(makeItem(2376));
  tile->addItem(makeItem(5001));
  tile->addItem(makeItem(5002));
  tile->addItem(makeItem(1387));
  tile->setCreature(std::make_unique<Creature>("Dragon Lord", 60, 2, false));
  tile->setSpawn(std::make_unique<Spawn>(pos, 3));

  const auto g_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getGround(), true, &reg, &brush_ctrl, false);
  require(g_groups.size() == 1u &&
              hasMode(g_groups, BrushPickMode::Ground, gb_ptr),
          "Ground row must resolve only GroundBrush");

  const auto door_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getItem(0), false, &reg, &brush_ctrl, false);
  require(hasMode(door_groups, BrushPickMode::Wall, wb_ptr) &&
              hasMode(door_groups, BrushPickMode::Door,
                      brush_ctrl.getNormalDoorBrush()) &&
              !hasMode(door_groups, BrushPickMode::Ground),
          "Door item row must resolve WallBrush + DoorBrush only");

  const auto doodad_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getItem(1), false, &reg, &brush_ctrl, false);
  require(doodad_groups.size() == 1u &&
              hasMode(doodad_groups, BrushPickMode::Doodad, db_ptr),
          "Doodad item row must resolve DoodadBrush only");

  const auto carpet_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getItem(2), false, &reg, &brush_ctrl, false);
  require(carpet_groups.size() == 1u &&
              hasMode(carpet_groups, BrushPickMode::Carpet, cb_ptr),
          "Carpet item row must resolve CarpetBrush only");

  const auto table_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getItem(3), false, &reg, &brush_ctrl, false);
  require(table_groups.size() == 1u &&
              hasMode(table_groups, BrushPickMode::Table, tb_ptr),
          "Table item row must resolve TableBrush only");

  const auto tp_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getItem(4), false, &reg, &brush_ctrl, false);
  require(tp_groups.empty(),
          "Plain teleport item row must have no non-RAW brush groups");

  const auto cr_sel = EntityBrushResolver::resolveCreatureBrushSelection(
      *tile, *tile->getCreature(), &reg, &brush_ctrl);
  require(cr_sel.has_value() && cr_sel->brush == creature_brush,
          "Creature row must resolve matching CreatureBrush");

  const auto sp_sel =
      EntityBrushResolver::resolveSpawnBrushSelection(*tile, &reg, &brush_ctrl);
  require(sp_sel.has_value() && sp_sel->brush == brush_ctrl.getSpawnBrush(),
          "Spawn row must resolve SpawnBrush");
}

} // namespace

TME_TEST_MAIN(EntityBrushResolverTests) {
  try {
    testRegistryOnlyBrushResolution();
    testPerItemIsolationWithBrushController();
    std::cout << "EntityBrushResolverTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "EntityBrushResolverTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
