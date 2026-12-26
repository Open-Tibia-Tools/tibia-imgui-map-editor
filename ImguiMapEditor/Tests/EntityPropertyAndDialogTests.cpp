#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Map/EntityPropertyService.h"
#include "Tests/EntityPropertyBrowseTileTests.h"
#include "Tests/EntityPropertyDialogTests.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services::Map;

void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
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
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = 4, .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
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

  // Nullopt npc_radius preserves existing npc_radius on split-spawn maps.
  const uint64_t liveId = tile->getSpawn()->getInstanceId();
  const auto preserveNpc = EntityPropertyService::applySpawnProperties(
      map, &history, pos, liveId, {.radius = 5, .npc_radius = std::nullopt});
  require(preserveNpc.applied && !preserveNpc.target_missing &&
              tile->getSpawn()->radius == 5 &&
              tile->getSpawn()->npc_radius == 4,
          "applySpawnProperties with nullopt npc_radius must preserve npc_radius on split maps");

  // Unified map clears stale npc_radius regardless of edit.npc_radius so shrink takes effect.
  {
    ChunkedMap unifiedMap;
    unifiedMap.createNew(16, 16, 1098);
    History::HistoryManager unifiedHistory;
    const Position uPos{4, 4, 7};
    auto *uTile = unifiedMap.getOrCreateTile(uPos);
    uTile->setSpawn(std::make_unique<Spawn>(
        uPos, 5, SpawnKind::Monster | SpawnKind::Npc, 5));
    const uint64_t uId = uTile->getSpawn()->getInstanceId();
    const auto uNoOp = EntityPropertyService::applySpawnProperties(
        unifiedMap, &unifiedHistory, uPos, uId,
        {.radius = 5, .npc_radius = std::nullopt});
    require(!uNoOp.applied && !uNoOp.target_missing && !unifiedHistory.canUndo() &&
                uTile->getSpawn()->radius == 5 && uTile->getSpawn()->npc_radius == 5,
            "Unchanged unified spawn edit must be a no-op without pushing undo");
    const auto uNoOpStaleNpc = EntityPropertyService::applySpawnProperties(
        unifiedMap, &unifiedHistory, uPos, uId,
        {.radius = 5, .npc_radius = 5});
    require(!uNoOpStaleNpc.applied && !uNoOpStaleNpc.target_missing &&
                !unifiedHistory.canUndo() &&
                uTile->getSpawn()->radius == 5 && uTile->getSpawn()->npc_radius == 5,
            "Unchanged unified spawn edit with stale npc_radius must remain a no-op");
    const auto shrunk = EntityPropertyService::applySpawnProperties(
        unifiedMap, &unifiedHistory, uPos, uId,
        {.radius = 3, .npc_radius = 5});
    require(shrunk.applied && !shrunk.target_missing &&
                uTile->getSpawn()->radius == 3 &&
                uTile->getSpawn()->npc_radius == 0,
            "Unified map spawn shrink must normalize npc_radius to 0");
    require(!unifiedHistory.undo(&unifiedMap, nullptr).empty() &&
                uTile->getSpawn()->radius == 5 &&
                uTile->getSpawn()->npc_radius == 5,
            "Undo unified spawn shrink must restore prior radius and npc_radius");
    require(!unifiedHistory.redo(&unifiedMap, nullptr).empty() &&
                uTile->getSpawn()->radius == 3 &&
                uTile->getSpawn()->npc_radius == 0,
            "Redo unified spawn shrink must re-apply radius 3 and npc_radius 0");
  }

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

struct ItemPropertyFixture {
  ChunkedMap map;
  History::HistoryManager history;
  ItemDefinitionStore store;
  Position pos{5, 5, 7};
  Tile *tile = nullptr;

  ItemPropertyFixture() {
    map.createNew(16, 16, 1098);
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

    store.setItems({stackType, fluidType, depotType, bagType, doorType,
                    teleportType, bookType});
    tile = map.getOrCreateTile(pos);

    auto stackItem = std::make_unique<Item>(2160);
    stackItem->setType(store.getItemTypeByServerId(2160));
    stackItem->setCount(10);
    tile->addItemDirect(std::move(stackItem));

    auto fluidItem = std::make_unique<Item>(2006);
    fluidItem->setType(store.getItemTypeByServerId(2006));
    fluidItem->setSubtype(1);
    tile->addItemDirect(std::move(fluidItem));

    auto depotItem = std::make_unique<Item>(2589);
    depotItem->setType(store.getItemTypeByServerId(2589));
    depotItem->setDepotId(1);
    tile->addItemDirect(std::move(depotItem));

    auto bag = std::make_unique<Item>(1988);
    bag->setType(store.getItemTypeByServerId(1988));
    bag->addContainerItem(std::make_unique<Item>(2148));
    bag->addContainerItem(std::make_unique<Item>(2152));
    tile->addItemDirect(std::move(bag));

    auto doorItem = std::make_unique<Item>(1210);
    doorItem->setType(store.getItemTypeByServerId(1210));
    tile->addItemDirect(std::move(doorItem));

    auto teleportItem = std::make_unique<Item>(1387);
    teleportItem->setType(store.getItemTypeByServerId(1387));
    teleportItem->setTeleportDestination(Position{100, 200, 7});
    tile->addItemDirect(std::move(teleportItem));

    auto bookItem = std::make_unique<Item>(1950);
    bookItem->setType(store.getItemTypeByServerId(1950));
    tile->addItemDirect(std::move(bookItem));
  }
};

void testEntityPropertyServiceItemLookupAndStackable() {
  ItemPropertyFixture fx;
  const uint64_t stackId = fx.tile->getItem(0)->getInstanceId();
  const uint64_t fluidId = fx.tile->getItem(1)->getInstanceId();
  const uint64_t depotId = fx.tile->getItem(2)->getInstanceId();
  const uint64_t bagId = fx.tile->getItem(3)->getInstanceId();
  const uint64_t childId =
      fx.tile->getItem(3)->getContainerItems()[0]->getInstanceId();
  const uint64_t doorItemId = fx.tile->getItem(4)->getInstanceId();
  const uint64_t teleportId = fx.tile->getItem(5)->getInstanceId();
  const uint64_t bookId = fx.tile->getItem(6)->getInstanceId();

  require(stackId != 0u && fluidId != 0u && depotId != 0u && bagId != 0u &&
              childId != 0u && doorItemId != 0u && teleportId != 0u &&
              bookId != 0u,
          "All tile items and container children must have non-zero instance_ids");
  require(EntityPropertyService::isItemAlive(&fx.map, fx.pos, stackId) &&
              EntityPropertyService::findItem(&fx.map, fx.pos, childId) != nullptr,
          "findItem/isItemAlive must locate top-level and nested container items");

  // 1) No-op edit does not push undo history (ignored type-gated fields also no-op).
  ItemPropertyEdit noOpEdit{};
  noOpEdit.count = 10;
  noOpEdit.text = "Ignored on non-writable";
  noOpEdit.teleport_dest = Position{100, 200, 7};
  const auto noOpRes = EntityPropertyService::applyItemProperties(
      fx.map, &fx.history, fx.pos, stackId, noOpEdit);
  require(!noOpRes.applied && !noOpRes.target_missing && !fx.history.canUndo(),
          "Unchanged stackable item properties (with ignored non-applicable fields) must be a no-op");

  // 2) Real valid edits on stackable item ignore non-applicable fields + undo/redo.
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
      fx.map, &fx.history, fx.pos, stackId, edit);
  const Item *edited = EntityPropertyService::findItem(&fx.map, fx.pos, stackId);
  require(editRes.applied && !editRes.target_missing && edited != nullptr &&
              edited->getActionId() == 4200 && edited->getUniqueId() == 1234 &&
              edited->getCount() == 37 && edited->getCharges() == 0 &&
              edited->getTier() == 0 && edited->getText().empty() &&
              edited->getTeleportDestination() == nullptr &&
              edited->getDoorId() == 0,
          "applyItemProperties must persist valid fields and ignore non-applicable charges/tier/door_id/text/teleport_dest");

  require(!fx.history.undo(&fx.map, &fx.store).empty(),
          "Undo applyItemProperties failed");
  const Item *undone = fx.tile->getItem(0);
  require(undone->getActionId() == 0 && undone->getCount() == 10,
          "Undo must restore previous stackable item properties");
  require(!fx.history.redo(&fx.map, &fx.store).empty() &&
              fx.tile->getItem(0)->getActionId() == 4200 &&
              fx.tile->getItem(0)->getCount() == 37,
          "Redo must re-apply stackable item properties");
}

void testEntityPropertyServiceSpecializedItemFields() {
  ItemPropertyFixture fx;

  // 3) Teleport item: valid edit, negative coord clamping, Z clamping, std::nullopt clear + undo/redo.
  const uint64_t liveTpId = fx.tile->getItem(5)->getInstanceId();
  ItemPropertyEdit tpEdit{};
  tpEdit.teleport_dest = Position{320, 410, 8};
  const auto tpEditRes = EntityPropertyService::applyItemProperties(
      fx.map, &fx.history, fx.pos, liveTpId, tpEdit);
  require(tpEditRes.applied &&
              fx.tile->getItem(5)->getTeleportDestination() != nullptr &&
              *fx.tile->getItem(5)->getTeleportDestination() ==
                  Position{320, 410, 8},
          "applyItemProperties must update teleport_dest on teleport items");

  tpEdit.teleport_dest = Position{-5, -10, -2};
  const auto clampTpRes = EntityPropertyService::applyItemProperties(
      fx.map, &fx.history, fx.pos, liveTpId, tpEdit);
  require(clampTpRes.applied &&
              fx.tile->getItem(5)->getTeleportDestination() != nullptr &&
              *fx.tile->getItem(5)->getTeleportDestination() ==
                  Position{0, 0, Config::Map::MIN_FLOOR},
          "Negative teleport coords must clamp to (0, 0, MIN_FLOOR) instead of clearing");

  tpEdit.teleport_dest = Position{12, 34, 99};
  const auto clampZRes = EntityPropertyService::applyItemProperties(
      fx.map, &fx.history, fx.pos, liveTpId, tpEdit);
  require(clampZRes.applied &&
              fx.tile->getItem(5)->getTeleportDestination() != nullptr &&
              *fx.tile->getItem(5)->getTeleportDestination() ==
                  Position{12, 34, Config::Map::MAX_FLOOR},
          "Out-of-range teleport Z must clamp to MAX_FLOOR");

  tpEdit.teleport_dest = std::nullopt;
  const auto clearTpRes = EntityPropertyService::applyItemProperties(
      fx.map, &fx.history, fx.pos, liveTpId, tpEdit);
  require(clearTpRes.applied && !clearTpRes.target_missing &&
              fx.tile->getItem(5)->getTeleportDestination() == nullptr,
          "applyItemProperties with teleport_dest == std::nullopt must clear teleport destination");
  require(!fx.history.undo(&fx.map, &fx.store).empty() &&
              fx.tile->getItem(5)->getTeleportDestination() != nullptr &&
              *fx.tile->getItem(5)->getTeleportDestination() ==
                  Position{12, 34, Config::Map::MAX_FLOOR},
          "Undo clearing teleport destination must restore previous destination");
  require(!fx.history.redo(&fx.map, &fx.store).empty() &&
              fx.tile->getItem(5)->getTeleportDestination() == nullptr,
          "Redo clearing teleport destination must remove destination again");

  // 4) Writable book item text mutation + undo/redo.
  const uint64_t liveBookId = fx.tile->getItem(6)->getInstanceId();
  const auto bookRes = EntityPropertyService::applyItemProperties(
      fx.map, &fx.history, fx.pos, liveBookId, {.text = "Hello Tibia"});
  require(bookRes.applied && fx.tile->getItem(6)->getText() == "Hello Tibia",
          "applyItemProperties must persist text on writable items");
  require(!fx.history.undo(&fx.map, &fx.store).empty() &&
              fx.tile->getItem(6)->getText().empty(),
          "Undo writable item text edit failed");
  require(!fx.history.redo(&fx.map, &fx.store).empty() &&
              fx.tile->getItem(6)->getText() == "Hello Tibia",
          "Redo writable item text edit failed");

  // 5) Fluid, depot, and door_id (door-only + clamp 0..255) mutations.
  const uint64_t liveFluidId = fx.tile->getItem(1)->getInstanceId();
  const auto fluidRes = EntityPropertyService::applyItemProperties(
      fx.map, &fx.history, fx.pos, liveFluidId, {.fluid_type = 5});
  require(fluidRes.applied && fx.tile->getItem(1)->getSubtype() == 5,
          "applyItemProperties must update fluid_type on fluid items");

  const uint64_t liveDepotId = fx.tile->getItem(2)->getInstanceId();
  const auto depotRes = EntityPropertyService::applyItemProperties(
      fx.map, &fx.history, fx.pos, liveDepotId, {.depot_id = 4});
  require(depotRes.applied && fx.tile->getItem(2)->getDepotId() == 4,
          "applyItemProperties must update depot_id on depot items");

  const uint64_t liveDoorId = fx.tile->getItem(4)->getInstanceId();
  const auto doorRes = EntityPropertyService::applyItemProperties(
      fx.map, &fx.history, fx.pos, liveDoorId, {.door_id = 300});
  require(doorRes.applied && fx.tile->getItem(4)->getDoorId() == 255,
          "applyItemProperties must apply and clamp door_id on door items");
  require(!fx.history.undo(&fx.map, &fx.store).empty() &&
              fx.tile->getItem(4)->getDoorId() == 0,
          "Undo door_id edit failed");
  require(!fx.history.redo(&fx.map, &fx.store).empty() &&
              fx.tile->getItem(4)->getDoorId() == 255,
          "Redo door_id edit failed");
}

} // namespace

int main() {
  try {
    testEntityPropertyServiceCreatureAndAba();
    testEntityPropertyServiceSpawnAndAba();
    testEntityPropertyServiceItemLookupAndStackable();
    testEntityPropertyServiceSpecializedItemFields();
    EntityPropertyBrowseTileTests::testEntityPropertyServiceContainerAndItemAba();
    EntityPropertyBrowseTileTests::testZeroAllocTraversalAndContainerChildStamping();
    EntityPropertyBrowseTileTests::testBrowseTileEntityPropertyServiceOps();
    EntityPropertyDialogTests::runAll();
    EntityPropertyBrowseTileTests::testItemPropertiesDialogTeleportAndLongText();
    std::cout << "EntityPropertyAndDialogTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "EntityPropertyAndDialogTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
