#pragma once

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Map/EntityPropertyService.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Widgets/Properties/PropertyPanelRenderer.h"
#include <memory>
#include <stdexcept>
#include <string>

namespace PropertyPanelRendererEdgeCases {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services::Map;
using namespace MapEditor::UI::Properties;

inline void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline void testPodiumPropertyRouting() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V5), 3, 60);
  History::HistoryManager history;

  ItemType podiumType{};
  podiumType.server_id = 35973;
  podiumType.item_type = ItemTypeEnum::Podium;

  ItemDefinitionStore store;
  store.setItems({podiumType});

  const Position pos{8, 8, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto podium = std::make_unique<Item>(35973);
  podium->setType(store.getItemTypeByServerId(35973));
  tile->addItemDirect(std::move(podium));

  PropertyPanelRenderer panel;

  // Editing only action_id does not materialize podium_* attrs;
  // editing podium clamps values and supports full undo/redo (also renders on V5).
  panel.setContext({.item = tile->getItem(0),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Podium,
          "Podium item must select PanelType::Podium");
  TestHarness::runImGuiFrame([&] { panel.render(); });

  auto aidOnly = panel.getItemEditValues();
  require(!aidOnly.podium.has_value(),
          "Unedited fresh podium DTO must keep podium == std::nullopt");
  aidOnly.action_id = 3001;
  panel.setItemEditValues(aidOnly);
  require(panel.applyPendingChanges() &&
              tile->getItem(0)->getActionId() == 3001 &&
              !tile->getItem(0)->hasPodiumOutfit(),
          "Editing podium action_id alone must not allocate podium_* generic attrs");

  auto podEdit = panel.getItemEditValues();
  podEdit.podium = PodiumPropertyEdit{
      .direction = 99,
      .show_outfit = true,
      .show_mount = false,
      .show_platform = true,
      .look_type = 128,
      .look_head = 500,
      .look_body = -5,
      .look_legs = 77,
      .look_feet = 12,
      .look_addon = 9,
      .look_mount = 368,
      .mount_head = 200,
  };
  panel.setItemEditValues(podEdit);
  require(panel.applyPendingChanges() && tile->getItem(0)->hasPodiumOutfit(),
          "Podium edit must persist via EntityPropertyService");
  const auto persistedPod =
      EntityPropertyService::readPodiumProperties(*tile->getItem(0));
  require(persistedPod.direction == 3 && persistedPod.look_type == 128 &&
              persistedPod.look_head == 132 && persistedPod.look_body == 0 &&
              persistedPod.look_addon == 3 && persistedPod.mount_head == 132 &&
              !persistedPod.show_mount && persistedPod.show_outfit &&
              persistedPod.show_platform,
          "Podium edit must clamp direction/colors/addon via EntityPropertyService");
  require(!panel.applyPendingChanges(),
          "Unchanged podium re-apply must be a no-op");
  require(!history.undo(&map, &store).empty() &&
              !map.getTile(pos)->getItem(0)->hasPodiumOutfit(),
          "Undo podium edit must restore pre-outfit state");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getItem(0)->hasPodiumOutfit(),
          "Redo podium edit must restore podium outfit");
}

inline void testTeleportDepotAndDoorRouting() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V5), 3, 60);
  map.addTown(1, "Thais", Position{10, 10, 7});
  History::HistoryManager history;

  ItemType teleportType{};
  teleportType.server_id = 1387;
  teleportType.item_type = ItemTypeEnum::Teleport;

  ItemType depotType{};
  depotType.server_id = 2589;
  depotType.item_type = ItemTypeEnum::Depot;

  ItemType doorType{};
  doorType.server_id = 1210;
  doorType.item_type = ItemTypeEnum::Door;

  ItemDefinitionStore store;
  store.setItems({teleportType, depotType, doorType});

  const Position pos{8, 8, 7};
  auto *tile = map.getOrCreateTile(pos);

  auto tp = std::make_unique<Item>(1387);
  tp->setType(store.getItemTypeByServerId(1387));
  tile->addItemDirect(std::move(tp));

  auto depot = std::make_unique<Item>(2589);
  depot->setType(store.getItemTypeByServerId(2589));
  tile->addItemDirect(std::move(depot));

  auto door = std::make_unique<Item>(1210);
  door->setType(store.getItemTypeByServerId(1210));
  tile->addItemDirect(std::move(door));

  PropertyPanelRenderer panel;

  // 1) Teleport: editing action_id on unset teleport does not create (0,0,0).
  panel.setContext({.item = tile->getItem(0),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Teleport,
          "Teleport item must select PanelType::Teleport");
  auto tpAid = panel.getItemEditValues();
  tpAid.action_id = 4001;
  panel.setItemEditValues(tpAid);
  require(panel.applyPendingChanges() &&
              tile->getItem(0)->getActionId() == 4001 &&
              tile->getItem(0)->getTeleportDestination() == nullptr,
          "Editing teleport action_id must not create a bogus (0,0,0) destination");
  auto tpDest = panel.getItemEditValues();
  tpDest.teleport_dest = Position{120, 240, 8};
  panel.setItemEditValues(tpDest);
  require(panel.applyPendingChanges() &&
              tile->getItem(0)->getTeleportDestination() != nullptr &&
              *tile->getItem(0)->getTeleportDestination() ==
                  Position{120, 240, 8},
          "Setting teleport destination via PropertyPanelRenderer failed");

  // 2) Depot with initial depot_id == 0 selects PanelType::Depot + edits.
  panel.setContext({.item = map.getTile(pos)->getItem(1),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Depot,
          "Fresh depot item with depot_id==0 must select PanelType::Depot");
  TestHarness::runImGuiFrame([&] { panel.render(); });
  auto depotEdit = panel.getItemEditValues();
  depotEdit.depot_id = 1;
  panel.setItemEditValues(depotEdit);
  require(panel.applyPendingChanges() &&
              map.getTile(pos)->getItem(1)->getDepotId() == 1,
          "Depot edit via PropertyPanelRenderer failed");

  // 3) Door clamps door_id to 255.
  panel.setContext({.item = map.getTile(pos)->getItem(2),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Door,
          "Door item must select PanelType::Door");
  auto doorEdit = panel.getItemEditValues();
  doorEdit.door_id = 999;
  panel.setItemEditValues(doorEdit);
  require(panel.applyPendingChanges() &&
              map.getTile(pos)->getItem(2)->getDoorId() == 255,
          "Door edit must clamp door_id to 255");
}

inline void testSpawnCreatureAbaAndExternalSync() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V5), 3, 60);
  History::HistoryManager history;

  ItemType doorType{};
  doorType.server_id = 1210;
  doorType.item_type = ItemTypeEnum::Door;

  ItemDefinitionStore store;
  store.setItems({doorType});

  const Position pos{9, 9, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto door = std::make_unique<Item>(1210);
  door->setType(store.getItemTypeByServerId(1210));
  door->setDoorId(12);
  tile->addItemDirect(std::move(door));

  tile->setSpawn(std::make_unique<Spawn>(
      pos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
  tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));

  PropertyPanelRenderer panel;

  // 1) Spawn + split npc_radius clamping + undo/redo.
  panel.setContext({.spawn = tile->getSpawn(),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Spawn &&
              panel.showsNpcRadius(),
          "Split-spawn context must select PanelType::Spawn and show NPC Radius");
  panel.setSpawnEditValues({.radius = 999, .npc_radius = 5});
  TestHarness::runImGuiFrame([&] { panel.render(); });
  require(panel.consumeApplied() &&
              map.getTile(pos)->getSpawn()->radius == Config::Spawn::MAX_RADIUS &&
              map.getTile(pos)->getSpawn()->npc_radius == 5,
          "Spawn edit must clamp radius and persist split npc_radius");
  require(!history.undo(&map, &store).empty() &&
              map.getTile(pos)->getSpawn()->radius == 3 &&
              map.getTile(pos)->getSpawn()->npc_radius == 2,
          "Undo spawn edit via PropertyPanelRenderer failed");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getSpawn()->radius == Config::Spawn::MAX_RADIUS &&
              map.getTile(pos)->getSpawn()->npc_radius == 5,
          "Redo spawn edit via PropertyPanelRenderer failed");

  // 2) Creature clamping + undo/redo + ABA protection.
  panel.setContext({.creature = map.getTile(pos)->getCreature(),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Creature,
          "Creature context must select PanelType::Creature");
  panel.setCreatureEditValues({.spawn_time = -5, .direction = 42});
  TestHarness::runImGuiFrame([&] { panel.render(); });
  require(panel.consumeApplied() &&
              map.getTile(pos)->getCreature()->spawn_time ==
                  Config::Spawn::MIN_SPAWN_TIME &&
              map.getTile(pos)->getCreature()->direction == 3,
          "Creature edit must clamp spawn_time and direction via EntityPropertyService");
  require(!history.undo(&map, &store).empty() &&
              map.getTile(pos)->getCreature()->spawn_time == 60 &&
              map.getTile(pos)->getCreature()->direction == 2,
          "Undo creature edit via PropertyPanelRenderer failed");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getCreature()->spawn_time ==
                  Config::Spawn::MIN_SPAWN_TIME &&
              map.getTile(pos)->getCreature()->direction == 3,
          "Redo creature edit via PropertyPanelRenderer failed");

  // Refresh context on live creature, then replace creature (ABA) before applying.
  panel.setContext({.creature = map.getTile(pos)->getCreature(),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  map.getTile(pos)->removeCreature();
  map.getTile(pos)->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  panel.setCreatureEditValues({.spawn_time = 240, .direction = 0});
  require(!panel.applyPendingChanges() &&
              panel.getCurrentPanelType() == PanelType::None &&
              map.getTile(pos)->getCreature()->spawn_time == 60,
          "ABA creature replacement must fail safely without mutating new creature");

  // 3) External map revision change refreshes panel values automatically.
  const Item *doorLive = map.getTile(pos)->getItem(0);
  panel.setContext(
      {.item = doorLive, .tile_pos = pos, .map = &map, .history = &history});
  require(panel.getItemEditValues().door_id == 12,
          "Initial door_id in panel must match live item");
  const auto extRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, doorLive->getInstanceId(), {.door_id = 42});
  require(extRes.applied, "External EntityPropertyService edit must succeed");
  panel.setContext(
      {.item = doorLive, .tile_pos = pos, .map = &map, .history = &history});
  require(panel.getItemEditValues().door_id == 42,
          "PropertyPanelRenderer must reload edit state after external map change");
}

inline void testDualSpawnAndCreatureContextTargetsCreature() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V5), 3, 60);
  History::HistoryManager history;

  ItemType plainType{};
  plainType.server_id = 2148;
  ItemDefinitionStore store;
  store.setItems({plainType});

  const Position pos{11, 11, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto item = std::make_unique<Item>(2148);
  item->setType(store.getItemTypeByServerId(2148));
  item->setActionId(101);
  tile->addItemDirect(std::move(item));
  tile->setSpawn(std::make_unique<Spawn>(pos, 5, SpawnKind::Monster, 0));
  tile->setCreature(std::make_unique<Creature>("Orc", 90, 1, false));

  PropertyPanelRenderer panel;

  // Dual context (spawn != nullptr && creature != nullptr && item == nullptr):
  // active target priority must consistently select Creature across panel type,
  // loaded values, rendering, and applyPendingChanges() without mutating Spawn.
  panel.setContext({.item = nullptr,
                    .spawn = tile->getSpawn(),
                    .creature = tile->getCreature(),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Creature,
          "Dual spawn+creature context must select PanelType::Creature");
  const auto loadedCreature = panel.getCreatureEditValues();
  require(loadedCreature.spawn_time == 90 && loadedCreature.direction == 1,
          "Dual spawn+creature context must load creature values");
  require(panel.getSpawnEditValues().radius == Config::Spawn::MIN_RADIUS,
          "Dual spawn+creature context must not load spawn radius");

  panel.setCreatureEditValues({.spawn_time = 180, .direction = 3});
  TestHarness::runImGuiFrame([&] { panel.render(); });
  require(panel.consumeApplied(),
          "Dual spawn+creature context must apply creature edit cleanly");
  require(map.getTile(pos)->getCreature()->spawn_time == 180 &&
              map.getTile(pos)->getCreature()->direction == 3,
          "Dual spawn+creature context must mutate Creature properties");
  require(map.getTile(pos)->getSpawn()->radius == 5,
          "Dual spawn+creature context must NOT mutate Spawn radius");

  require(!history.undo(&map, &store).empty() &&
              map.getTile(pos)->getCreature()->spawn_time == 90 &&
              map.getTile(pos)->getCreature()->direction == 1 &&
              map.getTile(pos)->getSpawn()->radius == 5,
          "Undo dual spawn+creature creature edit failed");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getCreature()->spawn_time == 180 &&
              map.getTile(pos)->getCreature()->direction == 3 &&
              map.getTile(pos)->getSpawn()->radius == 5,
          "Redo dual spawn+creature creature edit failed");

  // All three non-null: item > creature > spawn priority holds end-to-end.
  panel.setContext({.item = map.getTile(pos)->getItem(0),
                    .spawn = map.getTile(pos)->getSpawn(),
                    .creature = map.getTile(pos)->getCreature(),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::NormalItem &&
              panel.getItemEditValues().action_id == 101,
          "Item+spawn+creature context must prioritize Item");
  auto itemEdit = panel.getItemEditValues();
  itemEdit.action_id = 202;
  panel.setItemEditValues(itemEdit);
  require(panel.applyPendingChanges() &&
              map.getTile(pos)->getItem(0)->getActionId() == 202 &&
              map.getTile(pos)->getCreature()->spawn_time == 180 &&
              map.getTile(pos)->getSpawn()->radius == 5,
          "Item+spawn+creature edit must mutate only Item");
}

} // namespace PropertyPanelRendererEdgeCases
