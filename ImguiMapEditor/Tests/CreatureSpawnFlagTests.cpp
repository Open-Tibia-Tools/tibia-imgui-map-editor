#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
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
#include "Domain/Tile.h"
#include "IO/CreatureXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/SpawnXmlReader.h"
#include "IO/SpawnXmlWriter.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Passes/SpawnTintPass.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapCleanupService.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/PreviewService.h"
#include "Services/ViewSettings.h"
#include "Utils/TileFlagClusters.h"
#include "Utils/TileFlagColors.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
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

std::filesystem::path writeTempFile(const std::string &name,
                                    const std::string &content) {
  const auto path = std::filesystem::temp_directory_path() / name;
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
  controller.setBrush(monster);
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

  controller.setBrush(npc);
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

  controller.setBrush(monster);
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

  // S5: Placing NPC inside existing monster spawn adds Npc kind while keeping
  // npc_radius == 0 so effectiveRadius(true) inherits radius (4), allowing a
  // second NPC at distance 4 inside the same spawn box.
  const Domain::Position npcNearPos{83, 80, 7};
  const Domain::Position npcEdgePos{84, 80, 7};
  putGround(map, npcNearPos, groundType);
  putGround(map, npcEdgePos, groundType);
  controller.setBrush(npc);
  require(controller.applyBrush(npcNearPos), "NPC inside monster spawn failed");
  require(autoTile->getSpawn()->hasMonsters() && autoTile->getSpawn()->hasNpcs(),
          "covering spawn did not accumulate Npc kind");
  require(autoTile->getSpawn()->npc_radius == 0 &&
              autoTile->getSpawn()->effectiveRadius(true) == 4,
          "S5: covering spawn must keep npc_radius==0 and inherit radius==4");
  require(npc->canDraw(map, npcEdgePos) && controller.applyBrush(npcEdgePos),
          "S5: 2nd NPC at distance 4 inside radius-4 spawn was rejected");

  // Undo reverts both placed NPCs and restores covering spawn kinds/npc_radius
  history.undo(&map, nullptr);
  require(!map.getTile(npcEdgePos)->hasCreature(),
          "undo did not remove 2nd placed NPC");
  history.undo(&map, nullptr);
  require(!map.getTile(npcNearPos)->hasCreature(),
          "undo did not remove placed NPC");
  require(autoTile->getSpawn()->kinds == Domain::SpawnKind::Monster &&
              autoTile->getSpawn()->npc_radius == 0,
          "undo did not restore covering spawn kinds and npc_radius");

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
  const auto mPath = writeTempFile("tme_csf_monsters.xml", monstersXml);
  const auto nPath = writeTempFile("tme_csf_npcs.xml", npcsXml);

  Services::ClientDataService clientData;
  require(clientData.loadCreatureData(mPath), "failed loading monsters xml");
  require(clientData.loadCreatureData(nPath), "failed loading npcs xml");
  std::filesystem::remove(mPath);
  std::filesystem::remove(nPath);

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
  reg1.addBrush(std::make_unique<Brushes::CreatureBrush>("Armenius", m->outfit, false));
  reg1.registerCreatureBinding("Armenius", reg1.getBrush("Armenius"), false);
  auto npcBrush1 = std::make_unique<Brushes::CreatureBrush>("Armenius", n->outfit, true);
  auto *npcPtr1 = npcBrush1.get();
  reg1.addBrush(std::move(npcBrush1));
  reg1.registerCreatureBinding("Armenius", npcPtr1, true);
  require(reg1.getBrushForCreature("Armenius", false) !=
              reg1.getBrushForCreature("Armenius", true),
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

  controller.activateSpawnBrush();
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

  // Large Shift+drag rect clamps radius to MAX_RADIUS (30)
  const Domain::Position clampStart{300, 300, 7};
  const Domain::Position clampEnd{400, 400, 7};
  const Domain::Position clampCenter{350, 350, 7};
  controller.beginStroke(Brushes::Modifiers::Shift, false);
  controller.continueStroke(clampStart);
  controller.continueStroke(clampEnd);
  controller.endStroke();
  const auto *clampTile = map.getTile(clampCenter);
  require(clampTile && clampTile->hasSpawn() &&
              clampTile->getSpawn()->radius == Config::Spawn::MAX_RADIUS,
          "spawn drag-rect did not clamp radius to MAX_RADIUS");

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

  // SpawnXmlReader: clamp radius > 30, spawntime 0 -> 60, auto-expand radius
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
  const auto spPath = writeTempFile("tme_csf_spawns.xml", spawnXml);
  const auto readRes = IO::SpawnXmlReader::read(spPath, xmlMap);
  std::filesystem::remove(spPath);
  require(readRes.success, "SpawnXmlReader failed");
  require(xmlMap.getTile({100, 100, 7})->getSpawn()->radius == 5,
          "SpawnXmlReader did not auto-expand radius for offset 5");
  require(xmlMap.getTile({105, 100, 7})->getCreature() &&
              xmlMap.getTile({105, 100, 7})->getCreature()->spawn_time == 60,
          "SpawnXmlReader did not fall back spawntime=0 to 60");
  require(xmlMap.getTile({110, 100, 7})->getSpawn()->radius == 30,
          "SpawnXmlReader did not clamp radius=99 to 30");

  // SpawnXmlWriter uses tile->getPosition() even if spawn->position is stale
  Domain::ChunkedMap writeMap;
  const Domain::Position truePos{120, 120, 7};
  auto *wt = writeMap.getOrCreateTile(truePos);
  wt->setSpawn(std::make_unique<Domain::Spawn>(
      Domain::Position{1, 1, 7}, 3,
      Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, 7));
  wt->setCreature(std::make_unique<Domain::Creature>("Rat", 60, 2, false));
  const auto outMonPath = writeTempFile("tme_csf_out_mon.xml", "");
  const auto outNpcPath = writeTempFile("tme_csf_out_npc.xml", "");
  require(IO::SpawnXmlWriter::write(outMonPath, writeMap,
                                    IO::SpawnKindFilter::MonstersOnly),
          "SpawnXmlWriter monsters failed");
  require(IO::SpawnXmlWriter::write(outNpcPath, writeMap,
                                    IO::SpawnKindFilter::NpcsOnly),
          "SpawnXmlWriter npcs failed");
  Domain::ChunkedMap roundTrip;
  roundTrip.getOrCreateTile(truePos);
  require(IO::SpawnXmlReader::read(outMonPath, roundTrip,
                                   IO::SpawnKindFilter::MonstersOnly).success,
          "roundtrip monsters failed");
  std::filesystem::remove(outMonPath);
  std::filesystem::remove(outNpcPath);
  require(roundTrip.getTile(truePos)->hasSpawn() &&
              roundTrip.getTile(truePos)->getSpawn()->radius == 3,
          "SpawnXmlWriter did not key spawn by tile->getPosition()");
}

} // namespace

#include "CreatureSpawnFlagTestsExtra.h"

int main() {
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
    CreatureSpawnFlagTestParts::testSpawnTintNpcRadiusAndAllFlags(&groundType);
    CreatureSpawnFlagTestParts::testFlagBrushClustersAndCleanup(&groundType);
    CreatureSpawnFlagTestParts::testHouseExitParity(&groundType, &blockingType);

    std::cout << "CreatureSpawnFlagTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CreatureSpawnFlagTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
