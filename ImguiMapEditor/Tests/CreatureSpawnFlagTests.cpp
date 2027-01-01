#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Spawn.h"
#include "Domain/SpawnQueries.h"
#include "Domain/Tile.h"
#include "IO/CreatureXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/SpawnXmlReader.h"
#include "IO/SpawnXmlWriter.h"
#include "Presentation/Overlays/SpawnLabelOverlay.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Passes/SpawnTintPass.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapCleanupService.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/CreaturePreviewProvider.h"
#include "Services/Preview/PreviewInternalHelpers.h"
#include "Services/Preview/PreviewService.h"
#include "Services/ViewSettings.h"
#include "Services/Zones/TileFlagClusters.h"
#include "Services/Zones/TileFlagColors.h"
#include "Tests/TestTempDir.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Core/Typography.h"
#include "UI/Map/MapViewCamera.h"
#include "Tests/TestEntry.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::filesystem::path writeTempFile(const std::filesystem::path &dir,
                                    const std::string &name,
                                    const std::string &content) {
  const auto path = dir / name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << content;
  out.close();
  return path;
}

void putGround(Domain::ChunkedMap &map, const Domain::Position &pos,
               const Domain::ItemType *groundType) {
  Domain::Tile *tile = map.getOrCreateTile(pos);
  auto item = std::make_unique<Domain::Item>(groundType->server_id);
  item->setType(groundType);
  tile->setGround(std::move(item));
}

void testCreatureBrushRulesAndSplitSpawns(const Domain::ItemType *groundType,
                                          const Domain::ItemType *blockingType) {
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;
  Services::BrushSettingsService settings;
  Brushes::BrushRegistry registry;
  Brushes::BrushController controller;
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);
  controller.setBrushSettingsService(&settings);

  Domain::Outfit monsterOutfit{};
  monsterOutfit.lookType = 21;
  auto monsterPtr =
      std::make_unique<Brushes::CreatureBrush>("Rat", monsterOutfit, false);
  auto *monster = monsterPtr.get();
  registry.addBrush(std::move(monsterPtr));

  Domain::Outfit npcOutfit{};
  npcOutfit.lookType = 128;
  auto npcPtr =
      std::make_unique<Brushes::CreatureBrush>("Tom", npcOutfit, true);
  auto *npc = npcPtr.get();
  registry.addBrush(std::move(npcPtr));

  // Direction variation wraps mod 4
  monster->setVariation(3);
  require(monster->getVariation() == 3, "creature direction set failed");
  ::TestHarness::setTestBrush(controller, monster);
  controller.cycleBrushVariation(1);
  require(monster->getVariation() == 0, "creature direction wrap failed");

  const Domain::Position voidPos{10, 10, 7};
  const Domain::Position blockedPos{11, 10, 7};
  const Domain::Position pzPos{12, 10, 7};
  const Domain::Position openPos{13, 10, 7};
  const Domain::Position farPos{33, 10, 7}; // distance 20 from openPos

  putGround(map, blockedPos, groundType);
  auto wallItem = std::make_unique<Domain::Item>(blockingType->server_id);
  wallItem->setType(blockingType);
  map.getTile(blockedPos)->addItem(std::move(wallItem));

  putGround(map, pzPos, groundType);
  map.getTile(pzPos)->addFlag(Domain::TileFlag::ProtectionZone);
  putGround(map, openPos, groundType);
  putGround(map, farPos, groundType);

  settings.setAutoCreateSpawn(false);
  require(!monster->canDraw(map, voidPos), "monster allowed on void");
  require(!monster->canDraw(map, blockedPos), "monster allowed on blocking");
  require(!monster->canDraw(map, openPos),
          "monster allowed without covering spawn");

  // Place spawn at openPos with radius 20 -> covers farPos (dist 20)
  map.getTile(openPos)->setSpawn(
      std::make_unique<Domain::Spawn>(openPos, 20));
  require(monster->canDraw(map, farPos),
          "monster rejected inside radius-20 spawn");
  require(!monster->canDraw(map, pzPos), "monster allowed on PZ tile");

  ::TestHarness::setTestBrush(controller, npc);
  require(npc->canDraw(map, pzPos), "NPC blocked on PZ tile");

  // Auto-spawn sets InvalidBrushId on spawn_brush_id
  const Domain::Position autoPos{80, 80, 7};
  putGround(map, autoPos, groundType);
  settings.setAutoCreateSpawn(true);
  settings.setDefaultSpawnRadius(4);
  settings.setDefaultSpawnTime(45);
  settings.setDefaultCreatureWeight(250);
  Domain::MapFormatProfile splitProfile;
  splitProfile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
  map.setFormatProfile(splitProfile);

  ::TestHarness::setTestBrush(controller, monster);
  require(controller.applyBrush(autoPos), "auto-spawn monster apply failed");
  const auto *autoTile = map.getTile(autoPos);
  require(autoTile && autoTile->hasCreature() && autoTile->hasSpawn(),
          "auto-spawn did not create creature and spawn");
  require(autoTile->getSpawnBrushId() == Brushes::InvalidBrushId,
          "auto-created spawn stole creature ownerBrushId");
  require(autoTile->getCreature()->weight == 250u,
          "split-spawn monster did not receive default weight");
  require(autoTile->getCreature()->spawn_time == 45,
          "monster did not receive default spawn time");
  require(autoTile->getSpawn()->kinds == Domain::SpawnKind::Monster,
          "split-spawn auto-spawn should have Monster kind only");

  // P0-07 + NpcSpawnBrush: NPC near Monster-only spawn creates independent NPC spawn
  const Domain::Position npcNearPos{83, 80, 7}, npcEdgePos{84, 80, 7};
  putGround(map, npcNearPos, groundType);
  putGround(map, npcEdgePos, groundType);
  ::TestHarness::setTestBrush(controller, npc);
  require(controller.applyBrush(npcNearPos) && autoTile->getSpawn()->isMonsterOnly() &&
              autoTile->getSpawn()->npc_radius == 0,
          "P0-07: Monster-only spawn must NOT be hijacked by nearby NPC placement");
  const auto *npcSpawnTile = map.getTile(npcNearPos);
  require(npcSpawnTile && npcSpawnTile->hasSpawn() && npcSpawnTile->getSpawn()->isNpcOnly() &&
              npcSpawnTile->getSpawn()->radius == 0 && npcSpawnTile->getSpawn()->npc_radius == 4 &&
              npcSpawnTile->getSpawn()->effectiveRadius(true, true) == 4 &&
              npcSpawnTile->getSpawn()->effectiveRadius(false, true) == 0,
          "NPC auto-spawn must create independent NPC-only spawn with npc_radius==4");
  require(npc->canDraw(map, npcEdgePos) && controller.applyBrush(npcEdgePos) &&
              !map.getTile(npcEdgePos)->hasSpawn(),
          "2nd NPC inside NPC-only spawn must succeed without creating duplicate spawn");

  require(!history.undo(&map, nullptr).empty() && !map.getTile(npcEdgePos)->hasCreature() &&
              !history.undo(&map, nullptr).empty() && !map.getTile(npcNearPos)->hasCreature() &&
              !map.getTile(npcNearPos)->hasSpawn() && autoTile->getSpawn()->isMonsterOnly(),
          "Undo must remove NPCs + auto-created NPC spawn while leaving Monster spawn untouched");
  require(!history.redo(&map, nullptr).empty() && map.getTile(npcNearPos)->hasNpc() &&
              map.getTile(npcNearPos)->hasSpawn() && map.getTile(npcNearPos)->getSpawn()->isNpcOnly() &&
              !history.redo(&map, nullptr).empty() && map.getTile(npcEdgePos)->hasNpc(),
          "Redo must restore NPCs and independent NPC-only spawn");

  // undraw on tile without creature is a safe no-op
  const Domain::Position emptyPos{90, 90, 7};
  putGround(map, emptyPos, groundType);
  const uint32_t revBefore = map.getRevision();
  npc->undraw(map, map.getTile(emptyPos));
  require(map.getRevision() == revBefore,
          "CreatureBrush::undraw mutated map on creature-less tile");
}

void testCreatureXmlAndNameCollision() {
  const std::string monstersXml = R"(<?xml version="1.0"?>
<monsters>
  <monster name="Armenius">
    <look type="151" head="10" body="20" legs="30" feet="40" addons="3"
          mount="50" mounthead="1" mountbody="2" mountlegs="3" mountfeet="4"/>
  </monster>
  <monster name="ItemMimic">
    <look typeex="2160"/>
  </monster>
</monsters>
)";
  const std::string npcsXml = R"(<?xml version="1.0"?>
<npcs>
  <npc name="Armenius" looktype="128" lookhead="5" lookbody="6" looklegs="7" lookfeet="8"/>
</npcs>
)";
  TestHarness::ScopedTempDir tmp("tme_csf_creatures");
  const auto mPath = writeTempFile(tmp.path, "monsters.xml", monstersXml);
  const auto nPath = writeTempFile(tmp.path, "npcs.xml", npcsXml);

  Services::ClientDataService clientData;
  require(clientData.loadCreatureData(mPath), "failed loading monsters xml");
  require(clientData.loadCreatureData(nPath), "failed loading npcs xml");

  const auto *m = clientData.getCreatureType("Armenius", false);
  const auto *n = clientData.getCreatureType("Armenius", true);
  require(m && !m->is_npc && m->outfit.lookType == 151 &&
              m->outfit.lookHead == 10 && m->outfit.lookBody == 20 &&
              m->outfit.lookLegs == 30 && m->outfit.lookFeet == 40 &&
              m->outfit.lookAddons == 3 && m->outfit.lookMount == 50 &&
              m->outfit.lookMountHead == 1 && m->outfit.lookMountBody == 2 &&
              m->outfit.lookMountLegs == 3 && m->outfit.lookMountFeet == 4,
          "child <look> attributes were not parsed");
  require(n && n->is_npc && n->outfit.lookType == 128,
          "NPC Armenius collided with monster Armenius in ClientDataService");
  const auto *mimic = clientData.getCreatureType("ItemMimic", false);
  require(mimic && mimic->outfit.lookItem == 2160,
          "child <look typeex=...> not parsed");

  // Collision safety in BrushRegistry regardless of insertion order
  Brushes::BrushRegistry reg1;
  auto monBrush1 = std::make_unique<Brushes::CreatureBrush>("Armenius", m->outfit, false);
  auto *monPtr1 = monBrush1.get();
  reg1.addBrush(std::move(monBrush1));
  reg1.registerCreatureBinding("Armenius", monPtr1, false);
  auto npcBrush1 = std::make_unique<Brushes::CreatureBrush>("Armenius", n->outfit, true);
  auto *npcPtr1 = npcBrush1.get();
  reg1.addBrush(std::move(npcBrush1));
  reg1.registerCreatureBinding("Armenius", npcPtr1, true);
  require(reg1.getBrushForCreature("Armenius", false) == monPtr1 &&
              reg1.getBrushForCreature("Armenius", true) == npcPtr1 &&
              reg1.getBrush("Armenius") == nullptr,
          "monster->npc registration collided in BrushRegistry");

  Brushes::BrushRegistry reg2;
  auto npcBrush2 = std::make_unique<Brushes::CreatureBrush>("Armenius", n->outfit, true);
  auto *npcPtr2 = npcBrush2.get();
  reg2.addBrush(std::move(npcBrush2));
  reg2.registerCreatureBinding("Armenius", npcPtr2, true);
  auto monBrush2 = std::make_unique<Brushes::CreatureBrush>("Armenius", m->outfit, false);
  auto *monPtr2 = monBrush2.get();
  reg2.addBrush(std::move(monBrush2));
  reg2.registerCreatureBinding("Armenius", monPtr2, false);
  require(reg2.getBrushForCreature("Armenius", false) == monPtr2 &&
              reg2.getBrushForCreature("Armenius", true) == npcPtr2,
          "npc->monster registration collided in BrushRegistry");
}

void testSpawnBrushDragCountAndXml() {
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;
  Services::BrushSettingsService settings;
  Brushes::BrushRegistry registry;
  Services::Preview::PreviewService previewService;
  Services::Preview::BrushPreviewFactory previewFactory;
  Brushes::BrushController controller;
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);
  controller.setBrushSettingsService(&settings);
  controller.setPreviewFactory(&previewFactory);
  controller.setPreviewService(&previewService);

  settings.setStandardSize(1);
  settings.setDefaultSpawnRadius(6);

  ::TestHarness::setTestBrush(controller, controller.getSpawnBrush());
  const Domain::Position clickPos{100, 100, 7};
  require(controller.applyBrush(clickPos), "spawn click failed");
  auto *clickTile = map.getTile(clickPos);
  require(clickTile && clickTile->hasSpawn() &&
              clickTile->getSpawn()->radius == 6,
          "SpawnBrush::draw did not use defaultSpawnRadius");
  require(!controller.getSpawnBrush()->canDraw(map, clickPos),
          "SpawnBrush::canDraw allowed overwriting existing spawn");

  // Corner-to-corner Shift+drag rect creates 1 spawn centered between start and end
  const Domain::Position dragStart{200, 200, 7};
  const Domain::Position dragEnd{210, 210, 7};
  const Domain::Position dragCenter{205, 205, 7};
  controller.beginStroke(Brushes::Modifiers::Shift, false);
  controller.continueStroke(dragStart);
  controller.continueStroke(dragEnd);
  controller.endStroke();

  const auto *dragTile = map.getTile(dragCenter);
  require(dragTile && dragTile->hasSpawn() && dragTile->getSpawn()->radius == 5,
          "spawn drag-rect did not center at (205,205) with radius 5");
  require((!map.getTile(dragStart) || !map.getTile(dragStart)->hasSpawn()) &&
              (!map.getTile(dragEnd) || !map.getTile(dragEnd)->hasSpawn()),
          "spawn drag-rect created extra spawn at corners");

  // P0-10: 100x100 Shift+drag preserves radius 50; oversized drag clamps to MAX_RADIUS (256)
  const Domain::Position largeStart{300, 300, 7}, largeEnd{400, 400, 7};
  controller.beginStroke(Brushes::Modifiers::Shift, false);
  controller.continueStroke(largeStart);
  controller.continueStroke(largeEnd);
  controller.endStroke();
  const auto *largeTile = map.getTile({350, 350, 7});
  require(largeTile && largeTile->hasSpawn() && largeTile->getSpawn()->radius == 50,
          "P0-10: 100x100 spawn drag-rect must preserve radius 50 (no artificial 30 cap)");

  const Domain::Position clampStart{500, 500, 7}, clampEnd{1100, 1100, 7};
  controller.beginStroke(Brushes::Modifiers::Shift, false);
  controller.continueStroke(clampStart);
  controller.continueStroke(clampEnd);
  controller.endStroke();
  const auto *clampTile = map.getTile({800, 800, 7});
  require(clampTile && clampTile->hasSpawn() &&
              clampTile->getSpawn()->radius == Config::Spawn::MAX_RADIUS,
          "oversized spawn drag-rect did not clamp radius to MAX_RADIUS");

  // Exact tile-bounded creature count & off-viewport radius 25
  Domain::ChunkedMap countMap;
  const Domain::Position sPos{16, 16, 7}; // chunk (0,0)
  auto *sTile = countMap.getOrCreateTile(sPos);
  sTile->setSpawn(std::make_unique<Domain::Spawn>(sPos, 2));
  auto *insideTile = countMap.getOrCreateTile({18, 16, 7});
  insideTile->setCreature(std::make_unique<Domain::Creature>("Rat", 60, 2, false));
  auto *outsideSameChunk = countMap.getOrCreateTile({30, 30, 7});
  outsideSameChunk->setCreature(std::make_unique<Domain::Creature>("Orc", 60, 2, false));

  const Domain::Position farSpawnPos{5, 16, 7}; // radius 25 reaches x=30
  auto *farTile = countMap.getOrCreateTile(farSpawnPos);
  farTile->setSpawn(std::make_unique<Domain::Spawn>(farSpawnPos, 25));

  Rendering::OverlayCollector collector;
  Services::ViewSettings view;
  view.show_spawns = true;
  std::vector<Domain::Chunk *> chunkBuf;
  Rendering::VisibleBounds bounds{25, 10, 35, 20};
  Rendering::SpawnTintPass::collectVisibleSpawns(countMap, 7, bounds, collector,
                                                 view, chunkBuf);
  bool foundFar = false;
  for (const auto &entry : collector.spawn_radii) {
    if (entry.center_x == farSpawnPos.x && entry.center_y == farSpawnPos.y) {
      foundFar = true;
    }
  }
  require(foundFar, "off-viewport spawn with radius 25 was not collected");

  collector.clear();
  Rendering::VisibleBounds smallBounds{15, 15, 17, 17};
  Rendering::SpawnTintPass::collectVisibleSpawns(countMap, 7, smallBounds,
                                                 collector, view, chunkBuf);
  bool verifiedCount = false;
  for (const auto &entry : collector.spawn_radii) {
    if (entry.center_x == sPos.x && entry.center_y == sPos.y) {
      require(entry.creature_count == 1,
              "SpawnTintPass counted creatures outside spawn radius in same chunk");
      verifiedCount = true;
    }
  }
  require(verifiedCount, "local spawn missing from collector");

  // SpawnXmlReader: preserve radius > 30 (P1-14), spawntime 0 -> 60, auto-expand radius
  Domain::ChunkedMap xmlMap;
  for (int x = 100; x <= 110; ++x) {
    xmlMap.getOrCreateTile({x, 100, 7});
  }
  const std::string spawnXml = R"(<?xml version="1.0"?>
<spawns>
  <spawn centerx="100" centery="100" centerz="7" radius="1">
    <monster name="Cyclops" x="5" y="0" spawntime="0"/>
  </spawn>
  <spawn centerx="110" centery="100" centerz="7" radius="99"/>
</spawns>
)";
  TestHarness::ScopedTempDir tmp("tme_csf_spawns");
  const auto spPath = writeTempFile(tmp.path, "spawns.xml", spawnXml);
  const auto readRes = IO::SpawnXmlReader::read(spPath, xmlMap);
  require(readRes.success, "SpawnXmlReader failed");
  require(xmlMap.getTile({100, 100, 7})->getSpawn()->radius == 5,
          "SpawnXmlReader did not auto-expand radius for offset 5");
  require(xmlMap.getTile({105, 100, 7})->getCreature() &&
              xmlMap.getTile({105, 100, 7})->getCreature()->spawn_time == 60,
          "SpawnXmlReader did not fall back spawntime=0 to 60");
  require(xmlMap.getTile({110, 100, 7})->getSpawn()->radius == 99,
          "SpawnXmlReader must preserve radius=99 without clamping to 30 (P1-14)");

  // SpawnXmlWriter uses tile->getPosition() even if spawn->position is stale
  Domain::ChunkedMap writeMap;
  const Domain::Position truePos{120, 120, 7};
  auto *wt = writeMap.getOrCreateTile(truePos);
  wt->setSpawn(std::make_unique<Domain::Spawn>(
      Domain::Position{1, 1, 7}, 3,
      Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, 7));
  wt->setCreature(std::make_unique<Domain::Creature>("Rat", 60, 2, false));
  const auto outMonPath = writeTempFile(tmp.path, "out_mon.xml", "");
  const auto outNpcPath = writeTempFile(tmp.path, "out_npc.xml", "");
  require(IO::SpawnXmlWriter::write(
              outMonPath, writeMap,
              IO::SpawnWriteOptions{.filter = IO::SpawnKindFilter::MonstersOnly}).success,
          "SpawnXmlWriter monsters failed");
  require(IO::SpawnXmlWriter::write(
              outNpcPath, writeMap,
              IO::SpawnWriteOptions{.filter = IO::SpawnKindFilter::NpcsOnly}).success,
          "SpawnXmlWriter npcs failed");
  Domain::ChunkedMap roundTrip;
  roundTrip.getOrCreateTile(truePos);
  require(IO::SpawnXmlReader::read(outMonPath, roundTrip,
                                   IO::SpawnKindFilter::MonstersOnly).success,
          "roundtrip monsters failed");
  require(roundTrip.getTile(truePos)->hasSpawn() &&
              roundTrip.getTile(truePos)->getSpawn()->radius == 3,
          "SpawnXmlWriter did not key spawn by tile->getPosition()");
}

void testWave4CreatureSpawnRegressions(const Domain::ItemType *groundType) {
  // 1) Multi-spawn chunk spawn_count_ invariant (remove 1 of 2 spawns keeps chunk indexed).
  {
    Domain::ChunkedMap map;
    map.createNew(64, 64, 1098);
    const Domain::Position p1{10, 10, 7};
    const Domain::Position p2{12, 10, 7};
    auto *t1 = map.getOrCreateTile(p1);
    auto *t2 = map.getOrCreateTile(p2);
    t1->emplaceGround(100, groundType);
    t2->emplaceGround(100, groundType);
    t1->setSpawn(std::make_unique<Domain::Spawn>(p1, 2));
    t2->setSpawn(std::make_unique<Domain::Spawn>(p2, 2));

    auto *chunk = map.getChunk(p1.x >> 5, p1.y >> 5, p1.z);
    require(chunk && chunk->getSpawnTiles().size() == 2,
            "Chunk with 2 spawns must report 2 spawn tiles");
    t1->removeSpawn();
    require(chunk->getSpawnTiles().size() == 1,
            "Removing 1 of 2 spawns in chunk must leave 1 spawn tile");
    int visited = 0;
    Domain::forEachCoveringSpawn(
        map, p2, 3, false, [&](const Domain::Tile *st, const Domain::Spawn *) {
          if (st && st->getPosition() == p2) {
            ++visited;
          }
        });
    require(visited == 1,
            "Remaining spawn in chunk must stay indexed after removing sibling spawn");
    t2->removeSpawn();
    require(chunk->getSpawnTiles().empty(),
            "Removing last spawn in chunk must drop spawn count to 0");

    // Tile::setSpawn(nullptr) must clear spawn and keep chunk spawn index consistent,
    // and calling setSpawn(nullptr) on a spawn-free tile must be a safe no-op.
    t1->setSpawn(std::make_unique<Domain::Spawn>(p1, 2));
    require(t1->hasSpawn() && chunk->getSpawnTiles().size() == 1,
            "Re-adding spawn before setSpawn(nullptr) failed");
    t1->setSpawn(nullptr);
    require(!t1->hasSpawn() && chunk->getSpawnTiles().empty(),
            "Tile::setSpawn(nullptr) must remove spawn and decrement chunk spawn count");
    t1->setSpawn(nullptr);
    require(!t1->hasSpawn() && chunk->getSpawnTiles().empty(),
            "Tile::setSpawn(nullptr) on spawn-free tile must remain a safe no-op");
  }

  // 2) BrushRegistry brush<->creature & monster<->NPC collision + Smart pick + canRotateItemAt.
  {
    Brushes::BrushRegistry reg;
    auto bonesDoodad = std::make_unique<Brushes::DoodadBrush>("Bones", 500, reg, false);
    auto *doodadPtr = bonesDoodad.get();
    reg.addBrush(std::move(bonesDoodad));

    auto bonesMon = std::make_unique<Brushes::CreatureBrush>("Bones", Domain::Outfit{}, false);
    auto *bonesMonPtr = bonesMon.get();
    reg.addBrush(std::move(bonesMon));
    reg.registerCreatureBinding("Bones", bonesMonPtr, false);

    require(reg.getBrush("Bones") == doodadPtr,
            "BrushRegistry::getBrush('Bones') must return DoodadBrush, not colliding CreatureBrush");
    require(reg.getBrushForCreature("Bones", false) == bonesMonPtr,
            "BrushRegistry::getBrushForCreature('Bones', false) must return monster CreatureBrush");

    auto armMon = std::make_unique<Brushes::CreatureBrush>("Armenius", Domain::Outfit{}, false);
    auto *armMonPtr = armMon.get();
    reg.addBrush(std::move(armMon));
    reg.registerCreatureBinding("Armenius", armMonPtr, false);
    auto armNpc = std::make_unique<Brushes::CreatureBrush>("Armenius", Domain::Outfit{}, true);
    auto *armNpcPtr = armNpc.get();
    reg.addBrush(std::move(armNpc));
    reg.registerCreatureBinding("Armenius", armNpcPtr, true);

    Domain::ChunkedMap map;
    map.createNew(32, 32, 1098);
    Domain::History::HistoryManager history;
    Brushes::BrushController ctrl;
    ctrl.initialize(&map, &history, nullptr);
    ctrl.setBrushRegistry(&reg);

    const Domain::Position pos{8, 8, 7};
    auto *tile = map.getOrCreateTile(pos);
    tile->emplaceGround(100, groundType);
    tile->setCreature(std::make_unique<Domain::Creature>("Armenius", 60, 2, true));

    const auto picked = ctrl.resolveBrushFromTile(*tile, Brushes::BrushPickMode::Smart);
    require(picked.has_value() && picked->brush == armNpcPtr,
            "Smart pick on colliding NPC 'Armenius' must select NPC CreatureBrush");
    require(ctrl.canRotateItemAt(pos),
            "canRotateItemAt must return true on tile containing a creature");

    // 2b) rotateCreatureAt & rotateItemAt on mixed tiles (chair + creature, plain + creature)
    //     with full undo/redo verification.
    {
      Services::ClientDataService rotCd;
      Domain::ItemDefinition chairA;
      chairA.server_id = 1650;
      chairA.client_id = 1650;
      chairA.flags = Domain::ItemFlag::Rotatable;
      chairA.rotateTo = 1651;
      Domain::ItemDefinition chairB;
      chairB.server_id = 1651;
      chairB.client_id = 1651;
      chairB.flags = Domain::ItemFlag::Rotatable;
      chairB.rotateTo = 1650;
      Domain::ItemDefinition rock;
      rock.server_id = 1700;
      rock.client_id = 1700;
      rotCd.getMutableItemDefinitionStore().setItems({chairA, chairB, rock});
      ctrl.initialize(&map, &history, &rotCd);

      auto chairItem = std::make_unique<Domain::Item>(1650);
      chairItem->setType(rotCd.getItemTypeByServerId(1650));
      tile->addItemDirect(std::move(chairItem));
      require(tile->getCreature()->direction == 2, "Precondition: creature faces South (2)");
      require(ctrl.rotateCreatureAt(pos), "rotateCreatureAt must succeed on mixed tile");
      require(tile->getCreature()->direction == 3 &&
                  tile->getItem(0)->getServerId() == 1650,
              "rotateCreatureAt must rotate creature without rotating stacked chair");
      require(!history.undo(&map, nullptr).empty() &&
                  tile->getCreature()->direction == 2,
              "undo rotateCreatureAt failed");
      require(!history.redo(&map, nullptr).empty() &&
                  tile->getCreature()->direction == 3,
              "redo rotateCreatureAt failed");

      // rotateItemAt(pos) on mixed tile with rotatable item rotates item only.
      require(ctrl.rotateItemAt(pos), "rotateItemAt must succeed on mixed tile with rotatable chair");
      require(tile->getItem(0)->getServerId() == 1651 &&
                  tile->getCreature()->direction == 3,
              "rotateItemAt on mixed tile must rotate chair without rotating creature");
      require(!history.undo(&map, nullptr).empty() &&
                  tile->getItem(0)->getServerId() == 1650 &&
                  tile->getCreature()->direction == 3,
              "undo rotateItemAt on mixed tile failed");
      require(!history.redo(&map, nullptr).empty() &&
                  tile->getItem(0)->getServerId() == 1651 &&
                  tile->getCreature()->direction == 3,
              "redo rotateItemAt on mixed tile failed");

      // rotateItemAt(pos) on mixed tile with ONLY non-rotatable item falls through to creature.
      tile->removeItem(0);
      auto rockItem = std::make_unique<Domain::Item>(1700);
      rockItem->setType(rotCd.getItemTypeByServerId(1700));
      tile->addItemDirect(std::move(rockItem));
      require(ctrl.rotateItemAt(pos),
              "rotateItemAt on non-rotatable item + creature tile must rotate creature");
      require(tile->getItem(0)->getServerId() == 1700 &&
                  tile->getCreature()->direction == 0,
              "rotateItemAt fallback must advance creature direction (3->0) leaving rock intact");
      require(!history.undo(&map, nullptr).empty() &&
                  tile->getCreature()->direction == 3,
              "undo rotateItemAt creature fallback failed");
      require(!history.redo(&map, nullptr).empty() &&
                  tile->getCreature()->direction == 0,
              "redo rotateItemAt creature fallback failed");

      tile->removeItem(0);
      ctrl.initialize(&map, &history, nullptr);
    }

    // 3) CreaturePreviewProvider Ctrl-erase preview + map/settings revision invalidation.
    Services::BrushSettingsService settings;
    settings.setAutoCreateSpawn(false);
    Services::Preview::CreaturePreviewProvider preview(
        "Armenius", &settings, 2, armNpcPtr, &map);
    preview.updateCursorPosition(pos);
    preview.prepare();
    const auto &normalTiles = preview.getTiles();
    require(normalTiles.size() == 1 && !normalTiles[0].is_erase_preview &&
                normalTiles[0].is_invalid,
            "CreaturePreviewProvider must mark tile without spawn invalid when auto_create_spawn=false");

    settings.setAutoCreateSpawn(true);
    preview.prepare();
    const auto &afterSettingsTiles = preview.getTiles();
    require(afterSettingsTiles.size() == 1 && !afterSettingsTiles[0].is_invalid,
            "CreaturePreviewProvider must invalidate on BrushSettingsService revision change");

    preview.updateModifiers(Brushes::Modifiers::Ctrl);
    preview.prepare();
    const auto &eraseTiles = preview.getTiles();
    require(eraseTiles.size() == 1 && !eraseTiles[0].is_erase_preview &&
                eraseTiles[0].is_invalid &&
                eraseTiles[0].zone_color ==
                    Services::Preview::kCtrlEraseFootprintColor &&
                eraseTiles[0].creature_name == "Armenius" &&
                eraseTiles[0].creature_is_npc &&
                eraseTiles[0].creature_direction ==
                    static_cast<uint8_t>(tile->getCreature()->direction),
            "CreaturePreviewProvider Ctrl-erase over creature tile must highlight doomed creature without opaque erase mask");

    tile->removeCreature();
    map.markChanged();
    preview.prepare();
    const auto &eraseEmptyTiles = preview.getTiles();
    require(eraseEmptyTiles.size() == 1 &&
                !eraseEmptyTiles[0].is_erase_preview &&
                !eraseEmptyTiles[0].is_invalid &&
                !eraseEmptyTiles[0].creature_name.has_value() &&
                eraseEmptyTiles[0].zone_color ==
                    Services::Preview::kCtrlEraseFootprintColor,
            "CreaturePreviewProvider Ctrl-erase over empty tile must clear doomed creature and keep non-masking footprint");
  }
}

void testSpawnLabelOverlayFloorFiltering() {
  Domain::ChunkedMap map;
  const Domain::Position f15Pos{100, 100, 15};
  auto *f15Tile = map.getOrCreateTile(f15Pos);
  f15Tile->setSpawn(std::make_unique<Domain::Spawn>(f15Pos, 1));
  f15Tile->setCreature(
      std::make_unique<Domain::Creature>("Prezil", 60, 2, false));

  Rendering::OverlayCollector collector;
  Services::ViewSettings view;
  view.show_spawns = true;
  view.show_spawn_radius = true;
  std::vector<Domain::Chunk *> chunkBuf;
  Rendering::SpawnTintPass::collectVisibleSpawns(
      map, 15, Rendering::VisibleBounds{95, 95, 105, 105}, collector, view,
      chunkBuf);
  Rendering::SpawnTintPass::collectVisibleSpawns(
      map, 14, Rendering::VisibleBounds{95, 95, 105, 105}, collector, view,
      chunkBuf);
  require(collector.spawn_radii.size() == 1 &&
              collector.spawn_radii[0].floor == 15 &&
              collector.spawn_radii[0].creature_count == 1,
          "Only Floor 15 spawn should be collected with creature_count == 1");

  struct ImGuiGuard {
    UI::ImGuiContextData ctx_data{};
    ImGuiContext *ctx = nullptr;
    ImGuiGuard() : ctx(ImGui::CreateContext()) { (void)UI::attachImGuiContextData(&ctx_data); }
    ~ImGuiGuard() { if (ctx) { ImGui::EndFrame(); (void)UI::detachImGuiContextData(&ctx_data); ImGui::DestroyContext(ctx); } }
  } guard;
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = ImVec2(256.0f, 256.0f);
  io.DeltaTime = 1.0f / 60.0f;
  io.FontDefault = io.Fonts->AddFontDefault();
  unsigned char *pixels = nullptr;
  int w = 0, h = 0;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
  UI::Typography::setBaseSize(15.0f);
  ImGui::NewFrame();

  Rendering::SpawnLabelOverlay overlay;
  UI::MapViewCamera cam;
  cam.setCameraPosition(100.5f, 100.5f);
  cam.setViewport(glm::vec2(0.0f, 0.0f), glm::vec2(256.0f, 256.0f));
  cam.setZoom(1.0f);
  ImDrawList dl(ImGui::GetDrawListSharedData());
  auto renderFloor = [&](int floor) {
    cam.setCurrentFloor(floor);
    dl._ResetForNewFrame();
    dl.PushTexture(io.Fonts->TexRef);
    dl.PushClipRectFullScreen();
    overlay.renderFromCollector(&dl, cam, &collector, view, true);
  };

  // Viewing Floor 14: Floor 15 spawn border and count badge MUST NOT render.
  renderFloor(14);
  const int f14Verts = dl.VtxBuffer.Size;

  // Viewing Floor 15: Floor 15 spawn border and count badge '1' MUST render.
  renderFloor(15);
  bool hasBorder = false;
  bool hasCountText = false;
  for (int i = 0; i < dl.VtxBuffer.Size; ++i) {
    hasBorder |= (dl.VtxBuffer[i].col == Config::Colors::SPAWN_RADIUS_BORDER);
    hasCountText |= (dl.VtxBuffer[i].col == Config::Colors::SPAWN_BADGE_TEXT);
  }

  require(f14Verts == 0,
          "SpawnLabelOverlay must emit 0 vertices on Floor 14 for Floor 15 spawn");
  require(hasBorder && hasCountText,
          "SpawnLabelOverlay must render magenta border and count badge on Floor 15");
}

} // namespace

#include "CreatureSpawnFlagTestsExtra.h"

TME_TEST_MAIN(CreatureSpawnFlagTests) {
  try {
    using namespace MapEditor;
    Domain::ItemType groundType{};
    groundType.server_id = 100;
    groundType.group = Domain::ItemGroup::Ground;
    groundType.flags = Domain::ItemFlag::None;

    Domain::ItemType blockingType{};
    blockingType.server_id = 200;
    blockingType.flags = Domain::ItemFlag::Unpassable;

    testCreatureBrushRulesAndSplitSpawns(&groundType, &blockingType);
    testCreatureXmlAndNameCollision();
    testSpawnBrushDragCountAndXml();
    testWave4CreatureSpawnRegressions(&groundType);
    CreatureSpawnFlagTestParts::testSpawnTintNpcRadiusAndAllFlags(&groundType);
    CreatureSpawnFlagTestParts::testFlagBrushClustersAndCleanup(&groundType);
    CreatureSpawnFlagTestParts::testHouseExitParity(&groundType, &blockingType);
    CreatureSpawnFlagTestParts::testCreaturePreviewParityAndOcclusion(
        &groundType);
    testSpawnLabelOverlayFloorFiltering();

    std::cout << "CreatureSpawnFlagTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CreatureSpawnFlagTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
