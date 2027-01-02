#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Brushes/Types/TownTempleBrush.h"
#include "Brushes/Types/WaypointBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/HouseMetrics.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Domain/Zones/TileZoneStoreBase.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/WaypointXmlReader.h"
#include "IO/WaypointXmlWriter.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/IPreviewProvider.h"
#include "Domain/Zones/ZoneToolRegistry.h"
#include "Tests/TestEntry.h"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Brushes;
namespace fs = std::filesystem;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

struct ItemFixtures {
  ItemDefinitionStore store;
  const ItemType *groundType = nullptr;
  const ItemType *wallType = nullptr;

  ItemFixtures() {
    ItemType g;
    g.server_id = 100;
    g.client_id = 100;
    g.group = ItemGroup::Ground;

    ItemType w;
    w.server_id = 200;
    w.client_id = 200;
    w.flags = ItemFlag::Unpassable;

    store.setItems({g, w});
    groundType = store.getItemTypeByServerId(100);
    wallType = store.getItemTypeByServerId(200);
  }
};

void addGroundTile(ChunkedMap &map, const ItemFixtures &fx,
                   const Position &pos, bool blocking = false) {
  Tile *t = map.getOrCreateTile(pos);
  auto g = std::make_unique<Item>(100);
  g->setType(fx.groundType);
  t->setGround(std::move(g));
  if (blocking) {
    auto w = std::make_unique<Item>(200);
    w->setType(fx.wallType);
    t->addItem(std::move(w));
  }
}

void testHousesMetricsCrudBrushesAndUndo(const ItemFixtures &fx) {
  ChunkedMap map;
  map.createNew(64, 64, 1098, 2, 3, 57);
  HistoryManager hist;
  BrushRegistry reg;
  BrushController bc;
  bc.setBrushRegistry(&reg);
  bc.initialize(&map, &hist, nullptr);

  // allocateHouseId finds smallest gap.
  map.addHouse(std::make_unique<House>(1));
  map.addHouse(std::make_unique<House>(3));
  require(map.allocateHouseId() == 2, "allocateHouseId must return gap 2");

  // HouseBrush draw/undraw keeps house->tiles & PZ synced + undo/redo.
  const Position p1{10, 10, 7};
  const Position p2{11, 10, 7};
  const Position p3{12, 10, 7};
  const Position pExit1{13, 10, 7};
  const Position pExit2{14, 10, 7};
  addGroundTile(map, fx, p1, false);
  addGroundTile(map, fx, p2, false);
  addGroundTile(map, fx, p3, true); // blocking wall
  addGroundTile(map, fx, pExit1, false);
  addGroundTile(map, fx, pExit2, false);

  bc.getHouseBrush()->setHouseId(2); // lazy-create house #2
  ::TestHarness::setTestBrush(bc, bc.getHouseBrush());
  require(bc.applyBrush(p1), "HouseBrush draw p1 failed");
  require(bc.applyBrush(p2), "HouseBrush draw p2 failed");
  require(bc.applyBrush(p3), "HouseBrush draw p3 failed");

  const House *h2 = map.getHouse(2);
  require(h2 != nullptr, "Lazy-created house #2 missing");
  require(h2->tiles.size() == 3, "House #2 tile list must contain 3 tiles");
  require(computeHouseWalkableSize(map, *h2) == 2,
          "Walkable SQM must ignore blocking wall tile (expected 2)");
  require(map.getTile(p1)->hasFlag(TileFlag::ProtectionZone),
          "House tile must have PZ flag");

  // Undo lazy-create removes house #2 on last undo step.
  require(!hist.undo(&map, &fx.store).empty(), "Undo p3 failed");
  require(!hist.undo(&map, &fx.store).empty(), "Undo p2 failed");
  require(!hist.undo(&map, &fx.store).empty(), "Undo p1 failed");
  require(map.getHouse(2) == nullptr && map.getTile(p1)->getHouseId() == 0,
          "Undo of lazy house draw must remove house and clear tile");
  require(!hist.redo(&map, &fx.store).empty() &&
              !hist.redo(&map, &fx.store).empty() &&
              !hist.redo(&map, &fx.store).empty(),
          "Redo house draws failed");
  require(map.getHouse(2) && map.getHouse(2)->tiles.size() == 3,
          "Redo house draws did not restore tile list");

  // HouseExitBrush move + undo restores old exit tile & house->entry_position.
  bc.getHouseExitBrush()->setHouseId(2);
  ::TestHarness::setTestBrush(bc, bc.getHouseExitBrush());
  require(bc.applyBrush(pExit1), "Set exit pExit1 failed");
  require(bc.applyBrush(pExit2), "Move exit pExit2 failed");
  require(map.getHouse(2)->entry_position == pExit2, "Exit not moved to pExit2");
  require(map.getTile(pExit1)->getHouseExitHouseId() == 0,
          "Old exit tile not cleared on move");
  require(!hist.undo(&map, &fx.store).empty(), "Undo exit move failed");
  require(map.getHouse(2)->entry_position == pExit1 &&
              map.getTile(pExit1)->getHouseExitHouseId() == 2 &&
              map.getTile(pExit2)->getHouseExitHouseId() == 0,
          "Undo exit move must restore pExit1 exit state");

  // changeHouseId updates table, tiles, and exit tile + undo restores old ID.
  hist.beginOperation("Change house id", ActionType::Properties);
  hist.recordHouseBefore(&map, 2);
  hist.recordHouseBefore(&map, 10);
  for (const auto &pos : map.collectHouseTilePositions(2)) {
    hist.recordTileBefore(pos, map.getTile(pos));
  }
  require(map.changeHouseId(2, 10), "changeHouseId(2, 10) failed");
  hist.endOperation(&map);
  require(map.getHouse(2) == nullptr && map.getHouse(10) != nullptr,
          "House map table not updated by changeHouseId");
  require(map.getTile(p1)->getHouseId() == 10 &&
              map.getTile(pExit1)->getHouseExitHouseId() == 10,
          "House tiles/exit not updated by changeHouseId");
  require(!hist.undo(&map, &fx.store).empty(), "Undo changeHouseId failed");
  require(map.getHouse(2) != nullptr && map.getHouse(10) == nullptr &&
              map.getTile(p1)->getHouseId() == 2 &&
              map.getTile(pExit1)->getHouseExitHouseId() == 2,
          "Undo changeHouseId did not restore house #2 state");

  // cleanAndRemoveHouse clears tiles/exit + undo restores everything.
  hist.beginOperation("Delete house", ActionType::Delete);
  hist.recordHouseBefore(&map, 2);
  for (const auto &pos : map.collectHouseTilePositions(2)) {
    hist.recordTileBefore(pos, map.getTile(pos));
  }
  require(map.cleanAndRemoveHouse(2), "cleanAndRemoveHouse failed");
  hist.endOperation(&map);
  require(map.getHouse(2) == nullptr && map.getTile(p1)->getHouseId() == 0 &&
              map.getTile(pExit1)->getHouseExitHouseId() == 0,
          "cleanAndRemoveHouse must clear house, tiles, and exit");
  require(!hist.undo(&map, &fx.store).empty(), "Undo delete house failed");
  require(map.getHouse(2) != nullptr && map.getTile(p1)->getHouseId() == 2 &&
              map.getTile(pExit1)->getHouseExitHouseId() == 2,
          "Undo delete house did not restore house/tiles/exit");

  std::cout << "[PASS] Houses SQM, CRUD, brushes, and undo\n";
}

void testWaypointsUnplacedRenameBrushAndUndo(const ItemFixtures &fx) {
  ChunkedMap map;
  map.createNew(64, 64, 1098, 2, 3, 57);
  HistoryManager hist;
  BrushRegistry reg;
  BrushController bc;
  bc.setBrushRegistry(&reg);
  bc.initialize(&map, &hist, nullptr);

  // Unplaced (0,0,0) allowed in memory, skipped when writing XML.
  require(map.upsertWaypoint("Camp", Position{0, 0, 0}),
          "Unplaced waypoint (0,0,0) must be allowed");
  require(map.upsertWaypoint("Depot", Position{20, 20, 7}),
          "Placed waypoint upsert failed");
  require(!map.upsertWaypoint("Bad", Position{0, 5, 7}),
          "Half-zero waypoint position must be rejected");

  const fs::path tmpXml =
      fs::temp_directory_path() / "tme_entity_wp_test.xml";
  std::string err;
  require(IO::WaypointXmlWriter::write(tmpXml, map, &err),
          "WaypointXmlWriter failed: " + err);
  ChunkedMap reloaded;
  reloaded.createNew(64, 64, 1098, 2, 3, 57);
  const auto readRes = IO::WaypointXmlReader::read(tmpXml, reloaded);
  fs::remove(tmpXml);
  require(readRes.success, "WaypointXmlReader failed: " + readRes.error);
  require(reloaded.getWaypointByName("Camp") == nullptr &&
              reloaded.getWaypointByName("Depot") != nullptr,
          "Unplaced waypoint must be skipped on XML write");

  // Case-sensitive rename + collision rejection + undo/redo exact casing (P1-16).
  require(!map.renameWaypoint("Camp", "Depot"),
          "Exact-case collision rename must fail");
  hist.beginOperation("Rename case", ActionType::Properties);
  hist.recordWaypointBefore(&map, "Camp");
  hist.recordWaypointBefore(&map, "camp");
  require(map.renameWaypoint("Camp", "camp"), "Case-only rename failed");
  hist.endOperation(&map);
  require(map.getWaypointByName("camp")->name == "camp",
          "Case-only rename did not update casing");
  require(!hist.undo(&map, &fx.store).empty() &&
              map.getWaypointByName("Camp")->name == "Camp",
          "Undo case-only rename failed");
  require(!hist.redo(&map, &fx.store).empty() &&
              map.getWaypointByName("camp")->name == "camp",
          "Redo case-only rename failed");

  // Case-sensitive WaypointBrush move clears old tile brush ID.
  const Position p1{20, 20, 7};
  const Position p2{25, 25, 7};
  addGroundTile(map, fx, p1);
  addGroundTile(map, fx, p2);
  bc.getWaypointBrush()->setWaypointName("Depot");
  ::TestHarness::setTestBrush(bc, bc.getWaypointBrush());
  require(bc.applyBrush(p2), "WaypointBrush move failed");
  require(map.getTile(p1)->getWaypointBrushId() == InvalidBrushId &&
              map.getTile(p2)->getWaypointBrushId() != InvalidBrushId,
          "WaypointBrush move must clear old tile brush ID");
  require(!hist.undo(&map, &fx.store).empty() &&
              map.getWaypointByName("Depot") != nullptr &&
              map.getWaypointByName("Depot")->position == p1,
          "Undo WaypointBrush move failed");

  std::cout << "[PASS] Waypoints unplaced, rename, brush, and undo\n";
}

void testTownsCrudTownTempleBrushAndUndo(const ItemFixtures &fx) {
  ChunkedMap map;
  map.createNew(64, 64, 1098, 2, 3, 57);
  HistoryManager hist;
  BrushRegistry reg;
  BrushController bc;
  bc.setBrushRegistry(&reg);
  bc.initialize(&map, &hist, nullptr);

  map.addTown(1, "Thais", Position{10, 10, 7});
  auto h1 = std::make_unique<House>(1);
  h1->town_id = 1;
  map.addHouse(std::move(h1));

  // changeTownId with update_houses = true
  hist.beginOperation("Change town id", ActionType::Properties);
  hist.recordTownBefore(&map, 1);
  hist.recordTownBefore(&map, 5);
  hist.recordHouseBefore(&map, 1);
  require(map.changeTownId(1, 5, true), "changeTownId(1, 5, true) failed");
  hist.endOperation(&map);
  require(map.getTown(5) != nullptr && map.getHouse(1)->town_id == 5,
          "changeTownId with update_houses failed");
  require(!hist.undo(&map, &fx.store).empty() &&
              map.getTown(1) != nullptr && map.getHouse(1)->town_id == 1,
          "Undo changeTownId failed");

  // Detach houses + delete town + undo restores both
  hist.beginOperation("Delete town", ActionType::Delete);
  hist.recordTownBefore(&map, 1);
  hist.recordHouseBefore(&map, 1);
  map.detachHousesFromTown(1);
  map.removeTown(1);
  hist.endOperation(&map);
  require(map.getTown(1) == nullptr && map.getHouse(1)->town_id == 0,
          "Delete town must detach houses to town 0");
  require(!hist.undo(&map, &fx.store).empty() &&
              map.getTown(1) != nullptr && map.getHouse(1)->town_id == 1,
          "Undo delete town failed");

  // TownTempleBrush direct set + undo + pick callback mode
  const Position pGround{30, 30, 7};
  const Position pVoid{31, 31, 7};
  addGroundTile(map, fx, pGround);
  bc.getHouseBrush()->setHouseId(1);
  ::TestHarness::setTestBrush(bc, bc.getHouseBrush()); // previous brush to restore

  bc.getTownTempleBrush()->setTownId(1, "Thais");
  ::TestHarness::setTestBrush(bc, bc.getTownTempleBrush());
  require(!bc.applyBrush(pVoid), "TownTempleBrush must reject void tile");
  require(bc.applyBrush(pGround), "TownTempleBrush direct set failed");
  require(map.getTown(1)->temple_position == pGround,
          "TownTempleBrush did not update temple position");
  require(bc.isCurrentBrush(bc.getHouseBrush()),
          "TownTempleBrush direct set must restore previous brush");
  require(!hist.undo(&map, &fx.store).empty() &&
              map.getTown(1)->temple_position == Position{10, 10, 7},
          "Undo TownTempleBrush direct set failed");

  // Pick mode does NOT mutate map & cancel callback fires when cleared.
  Position picked{};
  bool cancelled = false;
  bc.getTownTempleBrush()->beginPickMode(
      [&](const Position &p) { picked = p; },
      [&]() { cancelled = true; });
  ::TestHarness::setTestBrush(bc, bc.getTownTempleBrush());
  require(bc.applyBrush(pGround), "TownTempleBrush pick click failed");
  require(picked == pGround && !cancelled &&
              map.getTown(1)->temple_position == Position{10, 10, 7},
          "Pick mode must invoke callback without mutating town");

  bc.getTownTempleBrush()->beginPickMode(
      [&](const Position &p) { picked = p; },
      [&]() { cancelled = true; });
  ::TestHarness::setTestBrush(bc, bc.getTownTempleBrush());
  AppLogic::CanvasModeCoordinator mode(bc);
  mode.setBaseTool(Core::CanvasBaseTool::Select);
  require(cancelled, "Switching to select tool in pick mode must fire cancel callback");

  std::cout << "[PASS] Towns CRUD, TownTempleBrush, and undo\n";
}

void testZonesHsvClustersZoneBrushAndOverlays(const ItemFixtures &fx) {
  // Golden-Ratio HSV distinct colors, neutral gray for 0.
  const auto c0 = TileZoneStoreBase::colorForId(0);
  require(c0.r == 140 && c0.g == 140 && c0.b == 140,
          "Zone 0 color must be neutral gray");
  const auto c1 = TileZoneStoreBase::colorForId(1);
  const auto c37 = TileZoneStoreBase::colorForId(37);
  require(c1.r != c37.r || c1.g != c37.g || c1.b != c37.b,
          "Golden-ratio HSV must NOT cycle at 36 like old pastel ramp");

  // Cached 8-connected clusters across floors & islands sorted (z,y,x).
  auto tools = Domain::ZoneToolRegistry::createDefault();
  ChunkedMap map;
  map.createNew(64, 64, 1525, 5, 0, 0);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = OtbmVersion::V5,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .zone_system_id = "canary"});
  map.setZoneStore(std::make_unique<CanaryZoneStore>());
  map.addZone(1, "Boss");
  map.addZone(2, "Outer");
  HistoryManager hist;
  BrushRegistry reg;
  BrushController bc;
  bc.setBrushRegistry(&reg);
  bc.setZoneToolRegistry(&tools);
  bc.initialize(&map, &hist, nullptr);

  const Position a1{5, 5, 7}, a2{6, 6, 7}; // diagonal = same 8-connected cluster
  const Position b1{20, 20, 7};
  const Position f6{10, 10, 6};
  for (const auto &p : {a1, a2, b1, f6}) addGroundTile(map, fx, p);

  bc.getZoneBrush()->setZoneId(1, "Boss");
  ::TestHarness::setTestBrush(bc, bc.getZoneBrush());
  require(bc.applyBrush(a1) && bc.applyBrush(a2) && bc.applyBrush(b1) &&
              bc.applyBrush(f6),
          "ZoneBrush Canary draw failed");

  auto *cz = map.getCanaryZoneStore();
  const auto &clusters = cz->getClustersForZone(1);
  require(clusters.size() == 3, "Expected 3 cached clusters across floors 6 & 7");
  require(clusters[0].anchor.z == 6 && clusters[1].anchor.y < clusters[2].anchor.y,
          "Cached clusters must be sorted deterministically by (z,y,x)");
  require(clusters[1].tile_count == 2,
          "Diagonal tiles must merge into 1 8-connected cluster");

  // Overlapping zone emits has_secondary + is_active + border_mask.
  bc.getZoneBrush()->setZoneId(2, "Outer");
  require(bc.applyBrush(a1), "ZoneBrush overlap draw failed");
  std::vector<ZoneOverlayPrimitive> prims;
  cz->collectOverlayPrimitivesForActiveZone(0, 0, 30, 30, 7, 2, prims);
  bool foundSplit = false;
  for (const auto &pr : prims) {
    if (const auto *cell = std::get_if<TileCellOverlayPrimitive>(&pr)) {
      if (cell->pos == a1 && cell->is_active && cell->has_secondary &&
          cell->border_mask == 15u) {
        foundSplit = true;
      }
    }
  }
  require(foundSplit,
          "Overlay must mark active zone, 50/50 secondary split, and outer borders");

  // Undo overlap & draw via HistoryManager.
  require(!hist.undo(&map, &fx.store).empty() && !cz->hasZoneId(a1, 2),
          "Undo ZoneBrush Canary overlap failed");

  // TFS ZoneBrush + zoneId=0 clear + undo.
  ChunkedMap tfsMap;
  tfsMap.createNew(64, 64, 1098, 2, 3, 57);
  tfsMap.setFormatProfile(MapFormatProfile{
      .otbm_version = OtbmVersion::V3,
      .spawn_mode = SpawnStorageMode::Unified,
      .zone_system_id = "tfs"});
  tfsMap.setZoneStore(std::make_unique<TfsZoneStore>());
  addGroundTile(tfsMap, fx, a1);
  HistoryManager tfsHist;
  bc.initialize(&tfsMap, &tfsHist, nullptr);
  bc.getZoneBrush()->setZoneId(4, "Zone 4");
  ::TestHarness::setTestBrush(bc, bc.getZoneBrush());
  require(bc.applyBrush(a1) && tfsMap.getTfsZoneStore()->hasZoneId(a1, 4),
          "ZoneBrush TFS draw failed");
  bc.getZoneBrush()->setZoneId(0, "Clear Zones");
  require(bc.applyBrush(a1) && !tfsMap.getTfsZoneStore()->hasDataAt(a1),
          "ZoneBrush TFS zoneId=0 must clear tile");
  require(!tfsHist.undo(&tfsMap, &fx.store).empty() &&
              tfsMap.getTfsZoneStore()->hasZoneId(a1, 4),
          "Undo ZoneBrush TFS clear failed");

  std::cout << "[PASS] Zones HSV, cached clusters, ZoneBrush, and overlays\n";
}

void testBrushIndicatorPreviews() {
  using TI = Core::TileIndicatorType;
  Services::BrushSettingsService settings;
  Services::Preview::BrushPreviewFactory factory;
  auto pack = [](TI t) -> uint32_t {
    const auto v = Core::getTileIndicatorVisual(t);
    return (0x80u << 24) | (uint32_t(v.r) << 16) | (uint32_t(v.g) << 8) | v.b;
  };
  auto checkSingle = [&](const Brushes::IBrush &b, TI expected) {
    auto p = factory.createProvider(&b, &settings, nullptr, nullptr, nullptr);
    require(p != nullptr && p->isActive(), "Preview provider missing");
    const auto &tiles = p->getTiles();
    require(tiles.size() == 1 && tiles[0].zone_color == 0 &&
                tiles[0].indicator_type == expected,
            "Expected single-tile indicator preview for " + b.getName());
  };
  Brushes::WaypointBrush wpBrush;
  Brushes::HouseExitBrush exitBrush;
  Brushes::TownTempleBrush townBrush;
  checkSingle(wpBrush, TI::Waypoint);
  checkSingle(exitBrush, TI::HouseEntry);
  checkSingle(townBrush, TI::TownTemple);

  auto checkColor = [&](const Brushes::IBrush &b, uint32_t expected) {
    auto p = factory.createProvider(&b, &settings, nullptr, nullptr, nullptr);
    require(p != nullptr && !p->getTiles().empty() &&
                p->getTiles()[0].zone_color == expected,
            "Unexpected preview color for " + b.getName());
  };
  Brushes::FlagBrush pz(TileFlag::ProtectionZone, "PZ");
  Brushes::FlagBrush nopvp(TileFlag::NoPvp, "NoPvP");
  Brushes::FlagBrush nolog(TileFlag::NoLogout, "NoLogout");
  Brushes::FlagBrush pvp(TileFlag::PvpZone, "PvP");
  checkColor(pz, pack(TI::ZonePZ));
  checkColor(nopvp, pack(TI::ZoneNoPvP));
  checkColor(nolog, pack(TI::ZoneNoLogout));
  checkColor(pvp, pack(TI::ZonePvP));
  Brushes::HouseBrush houseBrush;
  checkColor(houseBrush, 0x8059BF0Du);
  std::cout << "[PASS] Brush indicator and zone preview colors\n";
}

} // namespace

TME_TEST_MAIN(EntityPalettesAndBrushesTests) {
  try {
    ItemFixtures fx;
    testHousesMetricsCrudBrushesAndUndo(fx);
    testWaypointsUnplacedRenameBrushAndUndo(fx);
    testTownsCrudTownTempleBrushAndUndo(fx);
    testZonesHsvClustersZoneBrushAndOverlays(fx);
    testBrushIndicatorPreviews();
    std::cout << "EntityPalettesAndBrushesTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "EntityPalettesAndBrushesTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
