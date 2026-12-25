#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Map/EntityPropertyService.h"
#include "Tests/EntityPropertyBrowseTileTests.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/Properties/CreaturePropertiesDialog.h"
#include "UI/Dialogs/Properties/ItemPropertiesDialog.h"
#include "UI/Dialogs/Properties/SpawnPropertiesDialog.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services::Map;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testEntityPropertyServiceCreatureAndAba() {
  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager history;

  const Position pos{3, 3, 7};
  auto *tile = map.getOrCreateTile(pos);
  tile->setCreature(std::make_unique<Creature>("Orc", 60, 2, false));
  const uint64_t orcId = tile->getCreature()->getInstanceId();
  require(orcId != 0u, "Tile::setCreature must stamp a non-zero instance_id");
  require(EntityPropertyService::isCreatureAlive(&map, pos, orcId),
          "isCreatureAlive must be true for live creature");

  // Self-assignment must preserve live EntityInstanceToken; distinct copy resets it.
  {
    Creature *liveCreature = tile->getCreature();
    const Creature &selfRef = *liveCreature;
    *liveCreature = selfRef;
    require(liveCreature->getInstanceId() == orcId &&
                EntityPropertyService::isCreatureAlive(&map, pos, orcId),
            "Creature self-assignment must preserve live instance_id");
    const Creature copied = *liveCreature;
    require(copied.getInstanceId() == 0u,
            "Creature copy construction must reset instance_id to 0");
  }

  const auto noOp = EntityPropertyService::applyCreatureProperties(
      map, &history, pos, orcId, {.spawn_time = 60, .direction = 2});
  require(!noOp.applied && !noOp.target_missing && !history.canUndo(),
          "No-op creature property apply must not mutate or push undo entry");

  const auto validEdit = EntityPropertyService::applyCreatureProperties(
      map, &history, pos, orcId, {.spawn_time = 120, .direction = 1});
  require(validEdit.applied && !validEdit.target_missing &&
              tile->getCreature()->spawn_time == 120 &&
              tile->getCreature()->direction == 1,
          "applyCreatureProperties must persist valid spawn_time and direction");
  require(!history.undo(&map, nullptr).empty() &&
              tile->getCreature()->spawn_time == 60 &&
              tile->getCreature()->direction == 2,
          "Undo applyCreatureProperties must restore original values");
  require(!history.redo(&map, nullptr).empty() &&
              tile->getCreature()->spawn_time == 120 &&
              tile->getCreature()->direction == 1,
          "Redo applyCreatureProperties must re-apply updated values");

  // Clamping out-of-range inputs still works cleanly.
  const uint64_t postRedoId = tile->getCreature()->getInstanceId();
  const auto clamped = EntityPropertyService::applyCreatureProperties(
      map, &history, pos, postRedoId, {.spawn_time = -10, .direction = 99});
  require(clamped.applied && !clamped.target_missing &&
              tile->getCreature()->spawn_time == Config::Spawn::MIN_SPAWN_TIME &&
              tile->getCreature()->direction == 3,
          "applyCreatureProperties must clamp invalid spawn_time and direction into [0, 3]");

  // ABA safety: deleting and immediately recreating a creature at the same
  // tile must mint a fresh instance_id and invalidate the stale handle.
  const uint64_t staleId = tile->getCreature()->getInstanceId();
  tile->removeCreature();
  tile->setCreature(std::make_unique<Creature>("Orc", 60, 2, false));
  const uint64_t freshId = tile->getCreature()->getInstanceId();
  require(freshId != 0u && freshId != staleId,
          "Recreated creature must receive a strictly distinct instance_id");
  require(!EntityPropertyService::isCreatureAlive(&map, pos, staleId),
          "isCreatureAlive must reject stale instance_id after ABA recreate");
  const auto abaResult = EntityPropertyService::applyCreatureProperties(
      map, &history, pos, staleId, {.spawn_time = 240, .direction = 0});
  require(!abaResult.applied && abaResult.target_missing &&
              tile->getCreature()->spawn_time == 60 &&
              tile->getCreature()->direction == 2,
          "applyCreatureProperties with stale instance_id must fail without mutating recreated creature");
}

void testEntityPropertyServiceSpawnAndAba() {
  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager history;

  const Position pos{7, 7, 7};
  auto *tile = map.getOrCreateTile(pos);
  tile->setSpawn(std::make_unique<Spawn>(
      pos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
  const uint64_t spawnId = tile->getSpawn()->getInstanceId();
  require(spawnId != 0u, "Tile::setSpawn must stamp a non-zero instance_id");
  require(EntityPropertyService::isSpawnAlive(&map, pos, spawnId),
          "isSpawnAlive must be true for live spawn");

  // Self-assignment must preserve live EntityInstanceToken; distinct copy resets it.
  {
    Spawn *liveSpawn = tile->getSpawn();
    const Spawn &selfRef = *liveSpawn;
    *liveSpawn = selfRef;
    require(liveSpawn->getInstanceId() == spawnId &&
                EntityPropertyService::isSpawnAlive(&map, pos, spawnId),
            "Spawn self-assignment must preserve live instance_id");
    const Spawn copied = *liveSpawn;
    require(copied.getInstanceId() == 0u,
            "Spawn copy construction must reset instance_id to 0");
  }

  const auto noOp = EntityPropertyService::applySpawnProperties(
      map, &history, pos, spawnId, {.radius = 3, .npc_radius = 2});
  require(!noOp.applied && !noOp.target_missing && !history.canUndo(),
          "Unchanged spawn properties must be a no-op");

  const auto bothEdit = EntityPropertyService::applySpawnProperties(
      map, &history, pos, spawnId, {.radius = 6, .npc_radius = 4});
  require(bothEdit.applied && !bothEdit.target_missing &&
              tile->getSpawn()->radius == 6 &&
              tile->getSpawn()->npc_radius == 4,
          "applySpawnProperties must persist radius and split npc_radius");
  require(!history.undo(&map, nullptr).empty() &&
              tile->getSpawn()->radius == 3 &&
              tile->getSpawn()->npc_radius == 2,
          "Undo applySpawnProperties must restore original radii");
  require(!history.redo(&map, nullptr).empty() &&
              tile->getSpawn()->radius == 6 &&
              tile->getSpawn()->npc_radius == 4,
          "Redo applySpawnProperties must re-apply updated radii");

  // Nullopt npc_radius preserves existing npc_radius.
  const uint64_t liveId = tile->getSpawn()->getInstanceId();
  const auto preserveNpc = EntityPropertyService::applySpawnProperties(
      map, &history, pos, liveId, {.radius = 5, .npc_radius = std::nullopt});
  require(preserveNpc.applied && !preserveNpc.target_missing &&
              tile->getSpawn()->radius == 5 &&
              tile->getSpawn()->npc_radius == 4,
          "applySpawnProperties with nullopt npc_radius must preserve npc_radius");

  // ABA safety: deleting and recreating a spawn invalidates stale instance_id.
  tile->removeSpawn();
  tile->setSpawn(std::make_unique<Spawn>(
      pos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
  const uint64_t freshId = tile->getSpawn()->getInstanceId();
  require(freshId != 0u && freshId != liveId,
          "Recreated spawn must receive a distinct instance_id");
  require(!EntityPropertyService::isSpawnAlive(&map, pos, liveId),
          "isSpawnAlive must reject stale instance_id after ABA recreate");
  const auto abaRes = EntityPropertyService::applySpawnProperties(
      map, &history, pos, liveId, {.radius = 9, .npc_radius = 8});
  require(!abaRes.applied && abaRes.target_missing &&
              tile->getSpawn()->radius == 3 &&
              tile->getSpawn()->npc_radius == 2,
          "applySpawnProperties with stale instance_id must not mutate recreated spawn");
}

void testEntityPropertyServiceItemTeleportContainerAndAba() {
  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager history;

  ItemType stackType{};
  stackType.server_id = 2160;
  stackType.flags = ItemFlag::Stackable;

  ItemType fluidType{};
  fluidType.server_id = 2006;
  fluidType.group = ItemGroup::Fluid;

  ItemType depotType{};
  depotType.server_id = 2589;
  depotType.item_type = ItemTypeEnum::Depot;

  ItemType bagType{};
  bagType.server_id = 1988;
  bagType.group = ItemGroup::Container;
  bagType.volume = 20;

  ItemType doorType{};
  doorType.server_id = 1210;
  doorType.item_type = ItemTypeEnum::Door;

  ItemType teleportType{};
  teleportType.server_id = 1387;
  teleportType.item_type = ItemTypeEnum::Teleport;

  ItemType bookType{};
  bookType.server_id = 1950;
  bookType.group = ItemGroup::Writeable;
  bookType.flags = ItemFlag::CanWriteText | ItemFlag::CanReadText;

  ItemDefinitionStore store;
  store.setItems(
      {stackType, fluidType, depotType, bagType, doorType, teleportType, bookType});

  const Position pos{5, 5, 7};
  auto *tile = map.getOrCreateTile(pos);

  auto stackItem = std::make_unique<Item>(2160);
  stackItem->setType(store.getItemTypeByServerId(2160));
  stackItem->setCount(10);
  tile->addItemDirect(std::move(stackItem));
  const uint64_t stackId = tile->getItem(0)->getInstanceId();

  auto fluidItem = std::make_unique<Item>(2006);
  fluidItem->setType(store.getItemTypeByServerId(2006));
  fluidItem->setSubtype(1);
  tile->addItemDirect(std::move(fluidItem));
  const uint64_t fluidId = tile->getItem(1)->getInstanceId();

  auto depotItem = std::make_unique<Item>(2589);
  depotItem->setType(store.getItemTypeByServerId(2589));
  depotItem->setDepotId(1);
  tile->addItemDirect(std::move(depotItem));
  const uint64_t depotId = tile->getItem(2)->getInstanceId();

  auto bag = std::make_unique<Item>(1988);
  bag->setType(store.getItemTypeByServerId(1988));
  bag->addContainerItem(std::make_unique<Item>(2148));
  bag->addContainerItem(std::make_unique<Item>(2152));
  tile->addItemDirect(std::move(bag));
  const uint64_t bagId = tile->getItem(3)->getInstanceId();
  const uint64_t childId =
      tile->getItem(3)->getContainerItems()[0]->getInstanceId();

  auto doorItem = std::make_unique<Item>(1210);
  doorItem->setType(store.getItemTypeByServerId(1210));
  tile->addItemDirect(std::move(doorItem));
  const uint64_t doorItemId = tile->getItem(4)->getInstanceId();

  auto teleportItem = std::make_unique<Item>(1387);
  teleportItem->setType(store.getItemTypeByServerId(1387));
  teleportItem->setTeleportDestination(Position{100, 200, 7});
  tile->addItemDirect(std::move(teleportItem));
  const uint64_t teleportId = tile->getItem(5)->getInstanceId();

  auto bookItem = std::make_unique<Item>(1950);
  bookItem->setType(store.getItemTypeByServerId(1950));
  tile->addItemDirect(std::move(bookItem));
  const uint64_t bookId = tile->getItem(6)->getInstanceId();

  require(stackId != 0u && fluidId != 0u && depotId != 0u && bagId != 0u &&
              childId != 0u && doorItemId != 0u && teleportId != 0u &&
              bookId != 0u,
          "All tile items and container children must have non-zero instance_ids");
  require(EntityPropertyService::isItemAlive(&map, pos, stackId) &&
              EntityPropertyService::findItem(&map, pos, childId) != nullptr,
          "findItem/isItemAlive must locate top-level and nested container items");

  // 1) No-op edit does not push undo history (ignored type-gated fields also no-op).
  ItemPropertyEdit noOpEdit{};
  noOpEdit.count = 10;
  noOpEdit.text = "Ignored on non-writable";
  noOpEdit.teleport_dest = Position{100, 200, 7};
  const auto noOpRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, stackId, noOpEdit);
  require(!noOpRes.applied && !noOpRes.target_missing && !history.canUndo(),
          "Unchanged stackable item properties (with ignored non-applicable fields) must be a no-op");

  // 2) Real valid edits on stackable item ignore non-applicable fields
  // (charges on non-chargeable, tier on non-V4, door_id/text/teleport_dest) + undo/redo.
  ItemPropertyEdit edit{};
  edit.action_id = 4200;
  edit.unique_id = 1234;
  edit.count = 37;
  edit.charges = 5;
  edit.tier = 3;
  edit.text = "Ignored on coin";
  edit.teleport_dest = Position{320, 410, 8};
  edit.door_id = 12;
  const auto editRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, stackId, edit);
  const Item *edited = EntityPropertyService::findItem(&map, pos, stackId);
  require(editRes.applied && !editRes.target_missing && edited != nullptr &&
              edited->getActionId() == 4200 && edited->getUniqueId() == 1234 &&
              edited->getCount() == 37 && edited->getCharges() == 0 &&
              edited->getTier() == 0 && edited->getText().empty() &&
              edited->getTeleportDestination() == nullptr &&
              edited->getDoorId() == 0,
          "applyItemProperties must persist valid fields and ignore non-applicable charges/tier/door_id/text/teleport_dest");

  require(!history.undo(&map, &store).empty(),
          "Undo applyItemProperties failed");
  const Item *undone = tile->getItem(0);
  require(undone->getActionId() == 0 && undone->getCount() == 10,
          "Undo must restore previous stackable item properties");
  require(!history.redo(&map, &store).empty() &&
              tile->getItem(0)->getActionId() == 4200 &&
              tile->getItem(0)->getCount() == 37,
          "Redo must re-apply stackable item properties");

  // 3) Teleport item: valid edit, negative coord clamping, Z clamping, std::nullopt clear + undo/redo.
  const uint64_t liveTpId = tile->getItem(5)->getInstanceId();
  ItemPropertyEdit tpEdit{};
  tpEdit.teleport_dest = Position{320, 410, 8};
  const auto tpEditRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, liveTpId, tpEdit);
  require(tpEditRes.applied && tile->getItem(5)->getTeleportDestination() != nullptr &&
              *tile->getItem(5)->getTeleportDestination() == Position{320, 410, 8},
          "applyItemProperties must update teleport_dest on teleport items");

  tpEdit.teleport_dest = Position{-5, -10, -2};
  const auto clampTpRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, liveTpId, tpEdit);
  require(clampTpRes.applied &&
              tile->getItem(5)->getTeleportDestination() != nullptr &&
              *tile->getItem(5)->getTeleportDestination() ==
                  Position{0, 0, Config::Map::MIN_FLOOR},
          "Negative teleport coords must clamp to (0, 0, MIN_FLOOR) instead of clearing");

  tpEdit.teleport_dest = Position{12, 34, 99};
  const auto clampZRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, liveTpId, tpEdit);
  require(clampZRes.applied &&
              tile->getItem(5)->getTeleportDestination() != nullptr &&
              *tile->getItem(5)->getTeleportDestination() ==
                  Position{12, 34, Config::Map::MAX_FLOOR},
          "Out-of-range teleport Z must clamp to MAX_FLOOR");

  tpEdit.teleport_dest = std::nullopt;
  const auto clearTpRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, liveTpId, tpEdit);
  require(clearTpRes.applied && !clearTpRes.target_missing &&
              tile->getItem(5)->getTeleportDestination() == nullptr,
          "applyItemProperties with teleport_dest == std::nullopt must clear teleport destination");
  require(!history.undo(&map, &store).empty() &&
              tile->getItem(5)->getTeleportDestination() != nullptr &&
              *tile->getItem(5)->getTeleportDestination() ==
                  Position{12, 34, Config::Map::MAX_FLOOR},
          "Undo clearing teleport destination must restore previous destination");
  require(!history.redo(&map, &store).empty() &&
              tile->getItem(5)->getTeleportDestination() == nullptr,
          "Redo clearing teleport destination must remove destination again");

  // 4) Writable book item text mutation + undo/redo.
  const uint64_t liveBookId = tile->getItem(6)->getInstanceId();
  const auto bookRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, liveBookId, {.text = "Hello Tibia"});
  require(bookRes.applied && tile->getItem(6)->getText() == "Hello Tibia",
          "applyItemProperties must persist text on writable items");
  require(!history.undo(&map, &store).empty() &&
              tile->getItem(6)->getText().empty(),
          "Undo writable item text edit failed");
  require(!history.redo(&map, &store).empty() &&
              tile->getItem(6)->getText() == "Hello Tibia",
          "Redo writable item text edit failed");

  // 5) Fluid, depot, and door_id (door-only + clamp 0..255) mutations.
  const uint64_t liveFluidId = tile->getItem(1)->getInstanceId();
  const auto fluidRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, liveFluidId, {.fluid_type = 5});
  require(fluidRes.applied && tile->getItem(1)->getSubtype() == 5,
          "applyItemProperties must update fluid_type on fluid items");

  const uint64_t liveDepotId = tile->getItem(2)->getInstanceId();
  const auto depotRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, liveDepotId, {.depot_id = 4});
  require(depotRes.applied && tile->getItem(2)->getDepotId() == 4,
          "applyItemProperties must update depot_id on depot items");

  const uint64_t liveDoorId = tile->getItem(4)->getInstanceId();
  const auto doorRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, liveDoorId, {.door_id = 300});
  require(doorRes.applied && tile->getItem(4)->getDoorId() == 255,
          "applyItemProperties must apply and clamp door_id on door items");
  require(!history.undo(&map, &store).empty() &&
              tile->getItem(4)->getDoorId() == 0,
          "Undo door_id edit failed");
  require(!history.redo(&map, &store).empty() &&
              tile->getItem(4)->getDoorId() == 255,
          "Redo door_id edit failed");
}

void testCreatureAndSpawnPropertiesDialogs() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager history;

  // 1) CreaturePropertiesDialog: real valid-value edit, cancel, no-op, undo/redo, ABA close.
  const Position cPos{4, 4, 7};
  auto *cTile = map.getOrCreateTile(cPos);
  cTile->setCreature(std::make_unique<Creature>("Rat", 60, 2, false));

  UI::CreaturePropertiesDialog cDlg;
  int cSavedCount = 0;
  auto openCreatureDlg = [&](uint64_t id) {
    const Creature *c = cTile->getCreature();
    cDlg.open(UI::CreaturePropertiesDialog::OpenArgs{
        .creature_name = c->name,
        .position = cPos,
        .initial_spawn_time = c->spawn_time,
        .initial_direction = c->direction,
        .on_apply =
            [&map, &history, cPos, id](const CreaturePropertyEdit &edit) {
              return EntityPropertyService::applyCreatureProperties(
                  map, &history, cPos, id, edit);
            },
        .is_target_alive =
            [&map, cPos, id]() {
              return EntityPropertyService::isCreatureAlive(&map, cPos, id);
            },
        .on_saved = [&]() { ++cSavedCount; },
    });
  };

  openCreatureDlg(cTile->getCreature()->getInstanceId());
  require(cDlg.isOpen(), "CreaturePropertiesDialog must be open");
  TestHarness::runImGuiFrame([&] { cDlg.render(); });
  require(cDlg.isOpen(), "Live CreaturePropertiesDialog must remain open");

  // Cancel discards edits without mutating target.
  cDlg.setEditValues({.spawn_time = 180, .direction = 0});
  cDlg.close();
  require(!cDlg.isOpen() && cSavedCount == 0 &&
              cTile->getCreature()->spawn_time == 60 &&
              cTile->getCreature()->direction == 2,
          "close() must discard edits without mutating creature");

  // Real valid-value edit via setEditValues() -> onSave().
  openCreatureDlg(cTile->getCreature()->getInstanceId());
  cDlg.setEditValues({.spawn_time = 90, .direction = 3});
  const auto cVals = cDlg.getEditValues();
  require(cVals.spawn_time == 90 && cVals.direction == 3,
          "getEditValues must reflect setEditValues on CreaturePropertiesDialog");
  require(cDlg.onSave(), "Valid-value onSave() must return true");
  require(cTile->getCreature()->spawn_time == 90 &&
              cTile->getCreature()->direction == 3,
          "onSave() must persist edited spawn_time and direction");
  require(!cDlg.onSave(), "Unchanged second onSave() must return false");

  require(!history.undo(&map, nullptr).empty() &&
              cTile->getCreature()->spawn_time == 60 &&
              cTile->getCreature()->direction == 2,
          "Undo creature dialog save failed");
  require(!history.redo(&map, nullptr).empty() &&
              cTile->getCreature()->spawn_time == 90 &&
              cTile->getCreature()->direction == 3,
          "Redo creature dialog save failed");

  // ABA replace while open -> onSave fails and closes, render auto-closes.
  openCreatureDlg(cTile->getCreature()->getInstanceId());
  cDlg.setEditValues({.spawn_time = 200, .direction = 1});
  cTile->removeCreature();
  cTile->setCreature(std::make_unique<Creature>("Rat", 60, 2, false));
  require(!cDlg.onSave() && !cDlg.isOpen() &&
              cTile->getCreature()->spawn_time == 60,
          "onSave() after ABA creature replacement must fail and close cleanly");

  openCreatureDlg(cTile->getCreature()->getInstanceId());
  cTile->removeCreature();
  cTile->setCreature(std::make_unique<Creature>("Rat", 60, 2, false));
  TestHarness::runImGuiFrame([&] { cDlg.render(); });
  require(!cDlg.isOpen(),
          "render() after ABA creature replacement must auto-close");

  // 2) SpawnPropertiesDialog: real valid-value edit + split npc_radius + ABA close.
  const Position sPos{8, 8, 7};
  auto *sTile = map.getOrCreateTile(sPos);
  sTile->setSpawn(std::make_unique<Spawn>(
      sPos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));

  UI::SpawnPropertiesDialog sDlg;
  auto openSpawnDlg = [&](uint64_t id) {
    const Spawn *s = sTile->getSpawn();
    sDlg.open(UI::SpawnPropertiesDialog::OpenArgs{
        .position = sPos,
        .initial_radius = s->radius,
        .initial_npc_radius = s->npc_radius,
        .show_npc_radius = true,
        .on_apply =
            [&map, &history, sPos, id](const SpawnPropertyEdit &edit) {
              return EntityPropertyService::applySpawnProperties(
                  map, &history, sPos, id, edit);
            },
        .is_target_alive =
            [&map, sPos, id]() {
              return EntityPropertyService::isSpawnAlive(&map, sPos, id);
            },
    });
  };

  openSpawnDlg(sTile->getSpawn()->getInstanceId());
  sDlg.setEditValues({.radius = 7, .npc_radius = 5});
  const auto sVals = sDlg.getEditValues();
  require(sVals.radius == 7 && sVals.npc_radius == std::optional<int32_t>(5),
          "getEditValues must reflect setEditValues on SpawnPropertiesDialog");
  require(sDlg.onSave() && sTile->getSpawn()->radius == 7 &&
              sTile->getSpawn()->npc_radius == 5,
          "SpawnPropertiesDialog valid-value onSave() must persist radii");
  require(!sDlg.onSave(), "Unchanged SpawnPropertiesDialog onSave() must be no-op");
  require(!history.undo(&map, nullptr).empty() &&
              sTile->getSpawn()->radius == 3 &&
              sTile->getSpawn()->npc_radius == 2,
          "Undo spawn dialog save failed");
  require(!history.redo(&map, nullptr).empty() &&
              sTile->getSpawn()->radius == 7 &&
              sTile->getSpawn()->npc_radius == 5,
          "Redo spawn dialog save failed");

  openSpawnDlg(sTile->getSpawn()->getInstanceId());
  sTile->removeSpawn();
  sTile->setSpawn(std::make_unique<Spawn>(
      sPos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
  TestHarness::runImGuiFrame([&] { sDlg.render(); });
  require(!sDlg.isOpen(),
          "SpawnPropertiesDialog::render() must auto-close after ABA spawn replacement");
}

UI::ItemPropertiesDialog::OpenArgs
makeBagDialogOpenArgs(ChunkedMap &map, History::HistoryManager &history,
                      const Position &pos, uint64_t id, int &savedCount) {
  const Item *it = EntityPropertyService::findItem(&map, pos, id);
  require(it != nullptr, "Expected live item when opening ItemPropertiesDialog");
  ItemPropertyEdit init{};
  init.action_id = it->getActionId();
  init.unique_id = it->getUniqueId();
  init.count = it->getCount();
  init.charges = it->getCharges();
  init.tier = it->getTier();
  init.depot_id = it->getDepotId();
  init.fluid_type = it->getSubtype();
  init.text = it->getText();
  if (const auto *tp = it->getTeleportDestination()) {
    init.teleport_dest = *tp;
  }
  init.door_id = it->getDoorId();

  const ItemType *type = it->getType();
  const auto caps = EntityPropertyService::resolveItemCapabilities(
      *it, map.getVersion().otbm_version);
  return UI::ItemPropertiesDialog::OpenArgs{
      .server_id = static_cast<uint16_t>(it->getServerId()),
      .container_volume = type ? type->volume : uint16_t{0},
      .is_stackable = caps.is_stackable,
      .is_fluid = caps.is_fluid,
      .is_depot = caps.is_depot,
      .is_door = caps.is_door,
      .is_teleport = caps.is_teleport,
      .is_writable = caps.is_writable,
      .has_charges = caps.has_charges,
      .supports_tier = caps.supports_tier,
      .initial_values = std::move(init),
      .on_apply =
          [&map, &history, pos, id](const ItemPropertyEdit &edit) {
            return EntityPropertyService::applyItemProperties(
                map, &history, pos, id, edit);
          },
      .on_remove_container_item =
          [&map, &history, pos, id](size_t idx) {
            return EntityPropertyService::removeContainerItem(
                map, &history, pos, id, idx);
          },
      .read_container_slots =
          [&map, pos,
           id](std::vector<UI::ItemPropertiesDialog::ContainerSlotView> &out) {
            const Item *cur = EntityPropertyService::findItem(&map, pos, id);
            if (!cur) {
              return;
            }
            for (const auto &child : cur->getContainerItems()) {
              if (child) {
                out.push_back({static_cast<uint16_t>(child->getServerId()),
                               child->getType(), child->getSubtype()});
              }
            }
          },
      .is_target_alive =
          [&map, pos, id]() {
            return EntityPropertyService::isItemAlive(&map, pos, id);
          },
      .on_saved = [&savedCount]() { ++savedCount; },
  };
}

void testItemPropertiesDialogLifecycleAndContainerRemoval() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager history;

  ItemType bagType{};
  bagType.server_id = 1988;
  bagType.group = ItemGroup::Container;
  bagType.volume = 20;

  ItemDefinitionStore store;
  store.setItems({bagType});

  const Position pos{9, 9, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto bag = std::make_unique<Item>(1988);
  bag->setType(store.getItemTypeByServerId(1988));
  bag->setActionId(100);
  bag->addContainerItem(std::make_unique<Item>(2148));
  bag->addContainerItem(std::make_unique<Item>(2160));
  tile->addItemDirect(std::move(bag));

  UI::ItemPropertiesDialog dlg;
  int savedCount = 0;
  auto openItemDlg = [&](uint64_t id) {
    dlg.open(makeBagDialogOpenArgs(map, history, pos, id, savedCount));
  };

  // Live render and cancel path.
  openItemDlg(tile->getItem(0)->getInstanceId());
  require(dlg.isOpen(), "ItemPropertiesDialog must be open");
  TestHarness::runImGuiFrame([&] { dlg.render(); });
  require(dlg.isOpen(), "Live ItemPropertiesDialog must remain open");
  auto draft = dlg.getEditValues();
  draft.action_id = 7777;
  dlg.setEditValues(draft);
  dlg.close();
  require(!dlg.isOpen() && savedCount == 0 && tile->getItem(0)->getActionId() == 100,
          "Closing ItemPropertiesDialog must discard edits");

  // Bag action_id edit + undo/redo.
  openItemDlg(tile->getItem(0)->getInstanceId());
  auto validBag = dlg.getEditValues();
  validBag.action_id = 5500;
  dlg.setEditValues(validBag);
  require(dlg.onSave() && tile->getItem(0)->getActionId() == 5500,
          "ItemPropertiesDialog onSave() must persist bag action_id");
  require(!dlg.onSave(), "Unchanged ItemPropertiesDialog onSave() must be no-op");
  require(!history.undo(&map, &store).empty() &&
              tile->getItem(0)->getActionId() == 100,
          "Undo ItemPropertiesDialog bag edit failed");
  require(!history.redo(&map, &store).empty() &&
              tile->getItem(0)->getActionId() == 5500,
          "Redo ItemPropertiesDialog bag edit failed");

  // Container item removal through dialog + undo/redo.
  openItemDlg(tile->getItem(0)->getInstanceId());
  require(dlg.removeContainerItemAt(0) &&
              tile->getItem(0)->getContainerItems().size() == 1 &&
              tile->getItem(0)->getContainerItems()[0]->getServerId() == 2160,
          "ItemPropertiesDialog::removeContainerItemAt(0) must remove first child");
  require(!history.undo(&map, &store).empty() &&
              tile->getItem(0)->getContainerItems().size() == 2,
          "Undo container removal through dialog failed");
  require(!history.redo(&map, &store).empty() &&
              tile->getItem(0)->getContainerItems().size() == 1,
          "Redo container removal through dialog failed");

  // ABA staleness: delete + recreate container with identical server ID.
  openItemDlg(tile->getItem(0)->getInstanceId());
  tile->clearItems();
  auto replacement = std::make_unique<Item>(1988);
  replacement->setType(store.getItemTypeByServerId(1988));
  replacement->addContainerItem(std::make_unique<Item>(2148));
  tile->addItemDirect(std::move(replacement));

  auto staleEdit = dlg.getEditValues();
  staleEdit.action_id = 8888;
  dlg.setEditValues(staleEdit);
  require(!dlg.onSave() && !dlg.isOpen() && tile->getItem(0)->getActionId() == 0,
          "ItemPropertiesDialog onSave() must fail and close after ABA item replacement");

  openItemDlg(tile->getItem(0)->getInstanceId());
  tile->clearItems();
  auto replacement2 = std::make_unique<Item>(1988);
  replacement2->setType(store.getItemTypeByServerId(1988));
  replacement2->addContainerItem(std::make_unique<Item>(2148));
  tile->addItemDirect(std::move(replacement2));
  require(!dlg.removeContainerItemAt(0) && !dlg.isOpen() &&
              tile->getItem(0)->getContainerItems().size() == 1,
          "ItemPropertiesDialog removeContainerItemAt() must fail and close after ABA replacement");

  openItemDlg(tile->getItem(0)->getInstanceId());
  tile->clearItems();
  TestHarness::runImGuiFrame([&] { dlg.render(); });
  require(!dlg.isOpen(),
          "ItemPropertiesDialog::render() must auto-close when target item is removed");
}

} // namespace

int main() {
  try {
    testEntityPropertyServiceCreatureAndAba();
    testEntityPropertyServiceSpawnAndAba();
    testEntityPropertyServiceItemTeleportContainerAndAba();
    EntityPropertyBrowseTileTests::testEntityPropertyServiceContainerAndItemAba();
    EntityPropertyBrowseTileTests::testZeroAllocTraversalAndContainerChildStamping();
    EntityPropertyBrowseTileTests::testBrowseTileEntityPropertyServiceOps();
    testCreatureAndSpawnPropertiesDialogs();
    testItemPropertiesDialogLifecycleAndContainerRemoval();
    EntityPropertyBrowseTileTests::testItemPropertiesDialogTeleportAndLongText();
    std::cout << "EntityPropertyAndDialogTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "EntityPropertyAndDialogTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
