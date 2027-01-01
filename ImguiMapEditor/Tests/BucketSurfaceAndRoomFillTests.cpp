#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/ZoneSystemSetup.h"
#include "BucketFillTestHelpers.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include "Services/Map/GroundFloodFill.h"
#include "Services/Map/WallMaterialSwap.h"
#include "Services/Preview/PreviewService.h"
#include "Domain/Zones/ZoneToolRegistry.h"
#include "Tests/TestEntry.h"
#include <iostream>
#include <memory>

namespace {

using namespace BucketFillTestHelpers;
using namespace MapEditor;
using namespace MapEditor::Services;

void testRoomOverlayStrategies() {
  BrushRegistry reg;
  auto wallPtr = std::make_unique<WallBrush>("room_wall", 1000, reg);
  registerBasicWall(*wallPtr);
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));

  ChunkedMap map;
  map.createNew(20, 20, 1098);
  buildWalledRoom(map, reg, *wall, 400, 2, 2, 6, 6);
  map.getOrCreateTile({10, 4, 7})->emplaceGround(400, nullptr);

  HistoryManager hist;
  BrushSettingsService settings;
  Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);

  ::TestHarness::setTestBrush(ctrl, ctrl.getHouseBrush());
  ctrl.getHouseBrush()->setHouseId(0);
  check(mode.toggleBucketMode() && ctrl.isBucketMode(),
        "HouseBucket should enter Bucket mode");
  Map::Fill::BucketRegionResult hRes;
  check(!Map::Fill::BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = ctrl.getHouseBrush(),
             .cursor_pos = {4, 4, 7},
             .viewport_bounds = {0, 0, 19, 19}},
            hRes) &&
            hRes.badge_text.find("select a house") != std::string::npos,
        "HouseBucket with houseId==0 must refuse with helpful badge");

  auto h = std::make_unique<House>(42);
  h->name = "Test House";
  map.addHouse(std::move(h));
  ctrl.getHouseBrush()->setHouseId(42);
  check(Map::Fill::BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = ctrl.getHouseBrush(),
             .cursor_pos = {4, 4, 7},
             .viewport_bounds = {0, 0, 19, 19}},
            hRes) &&
            hRes.tiles.size() == 9,
        "HouseBucket must collect all 9 room tiles after houseId change");
  check(ctrl.confirmBucketAt({4, 4, 7}).applied,
        "HouseBucket confirm must succeed");
  check(map.getTile({4, 4, 7})->getHouseId() == 42 &&
            map.getTile({2, 2, 7})->getHouseId() == 0 &&
            map.getTile({10, 4, 7})->getHouseId() == 0 &&
            map.getHouse(42)->tiles.size() == 9,
        "HouseBucket must assign room only and update house tile index");

  check(ctrl.confirmBucketAt({4, 4, 7}, Modifiers::Ctrl) &&
            map.getTile({4, 4, 7})->getHouseId() == 0 &&
            map.getHouse(42)->tiles.empty(),
        "HouseBucket Ctrl-erase must clear house and index");
  check(!hist.undo(&map).empty() &&
            map.getTile({4, 4, 7})->getHouseId() == 42 &&
            map.getHouse(42)->tiles.size() == 9,
        "HouseBucket undo of Ctrl-erase must restore houseId and index");
  check(!hist.undo(&map).empty() && map.getTile({4, 4, 7})->getHouseId() == 0,
        "HouseBucket undo of fill must restore cleared state");
  mode.cancelBucketMode();

  ::TestHarness::setTestBrush(ctrl, ctrl.getPZBrush());
  check(mode.toggleBucketMode() && ctrl.confirmBucketAt({4, 4, 7}),
        "PZ Bucket fill must apply");
  check(map.getTile({3, 3, 7})->hasFlag(TileFlag::ProtectionZone) &&
            !map.getTile({2, 2, 7})->hasFlag(TileFlag::ProtectionZone) &&
            !map.getTile({10, 4, 7})->hasFlag(TileFlag::ProtectionZone),
        "PZ Bucket fill must stay bounded by room walls");
  check(ctrl.confirmBucketAt({4, 4, 7}, Modifiers::Ctrl) &&
            !map.getTile({3, 3, 7})->hasFlag(TileFlag::ProtectionZone),
        "PZ Bucket Ctrl-erase must remove PZ flag");
  check(!hist.undo(&map).empty() &&
            map.getTile({3, 3, 7})->hasFlag(TileFlag::ProtectionZone),
        "PZ Bucket undo must restore PZ flag");
  mode.cancelBucketMode();

  auto zoneSystems = AppLogic::createDefaultZoneSystems();
  ctrl.setZoneToolRegistry(zoneSystems.tools.get());
  ::TestHarness::setTestBrush(ctrl, ctrl.getZoneBrush());
  ctrl.getZoneBrush()->setZoneId(7, "Market");
  check(mode.toggleBucketMode(), "ZoneBucket enters mode");
  Map::Fill::BucketRegionResult zRes;
  check(!Map::Fill::BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = ctrl.getZoneBrush(),
             .cursor_pos = {4, 4, 7},
             .viewport_bounds = {0, 0, 19, 19}},
            zRes) &&
            zRes.badge_text.find("unsupported") != std::string::npos,
        "ZoneBucket must reject unsupported map formats cleanly");

  ChunkedMap zmap;
  zmap.createNew(20, 20, 1310);
  MapFormatProfile prof;
  prof.zone_system_id = "tfs";
  zmap.setFormatProfile(prof);
  zmap.setZoneStore(std::make_unique<TfsZoneStore>());
  buildWalledRoom(zmap, reg, *wall, 400, 2, 2, 6, 6);
  ctrl.initialize(&zmap, &hist, nullptr);
  ::TestHarness::setTestBrush(ctrl, ctrl.getZoneBrush());
  ctrl.getZoneBrush()->setZoneId(7, "Market");
  check(mode.toggleBucketMode() && ctrl.confirmBucketAt({4, 4, 7}),
        "TFS ZoneBucket fill must apply");
  auto *zstore = dynamic_cast<TfsZoneStore *>(zmap.getZoneStore());
  check(zstore != nullptr && zstore->hasZoneId({4, 4, 7}, 7) &&
            !zstore->hasZoneId({2, 2, 7}, 7),
        "ZoneBucket must fill room interior in ZoneStore");
  check(!hist.undo(&zmap).empty() && !zstore->hasZoneId({4, 4, 7}, 7),
        "ZoneBucket undo must roll back ZoneStore positions");
  mode.cancelBucketMode();
}

void testSurfaceStrategies() {
  BrushRegistry reg;
  auto wallPtr = std::make_unique<WallBrush>("surf_wall", 1000, reg);
  registerBasicWall(*wallPtr);
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));

  auto decoPtr = std::make_unique<WallDecorationBrush>("surf_deco", 2000, reg);
  decoPtr->addWallItem(WallAlign::Pole, 2000, 10);
  decoPtr->addWallItem(WallAlign::Horizontal, 2001, 10);
  decoPtr->addWallItem(WallAlign::Vertical, 2002, 10);
  decoPtr->addWallItem(WallAlign::NorthwestDiagonal, 2003, 10);
  decoPtr->addWallItem(WallAlign::NortheastDiagonal, 2004, 10);
  decoPtr->addWallItem(WallAlign::SouthwestDiagonal, 2005, 10);
  decoPtr->addWallItem(WallAlign::SoutheastDiagonal, 2006, 10);
  auto *deco = decoPtr.get();
  reg.addBrush(std::move(decoPtr));

  auto carpetAPtr = std::make_unique<CarpetBrush>("carpet_a", 3000, reg);
  carpetAPtr->addAlignedItem(EdgeType::Center, 3000, 10);
  auto *carpetA = carpetAPtr.get();
  reg.addBrush(std::move(carpetAPtr));

  auto carpetBPtr = std::make_unique<CarpetBrush>("carpet_b", 3100, reg);
  carpetBPtr->addAlignedItem(EdgeType::Center, 3100, 10);
  auto *carpetB = carpetBPtr.get();
  reg.addBrush(std::move(carpetBPtr));

  auto tableAPtr = std::make_unique<TableBrush>("table_a", 3200, reg);
  tableAPtr->addAlignedItem(TableAlign::Alone, 3200, 10);
  auto *tableA = tableAPtr.get();
  reg.addBrush(std::move(tableAPtr));

  ChunkedMap map;
  map.createNew(20, 20, 1098);
  buildWalledRoom(map, reg, *wall, 400, 2, 2, 6, 6);

  HistoryManager hist;
  BrushSettingsService settings;
  settings.setCarpetStackMode(false);
  Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);

  ::TestHarness::setTestBrush(ctrl, carpetA);
  check(mode.toggleBucketMode() && !ctrl.confirmBucketAt({4, 4, 7}) &&
            map.getTile({4, 4, 7})->getItemCount() == 0,
        "Unmasked Carpet Bucket on empty room floor must refuse");
  const Position carpetMask[9] = {
      {3, 3, 7}, {4, 3, 7}, {5, 3, 7}, {3, 4, 7}, {4, 4, 7},
      {5, 4, 7}, {3, 5, 7}, {4, 5, 7}, {5, 5, 7}};
  check(ctrl.confirmBucketAt({4, 4, 7}, 0, carpetMask).applied,
        "Selection-masked Carpet fill must succeed");
  check(carpetA->ownsItem(map.getTile({3, 3, 7})->getItem(0)),
        "Carpet A should fill masked interior");
  ::TestHarness::setTestBrush(ctrl, carpetB);
  check(ctrl.isBucketMode(),
        "Switching brush while in Bucket mode must stay in Bucket mode");
  check(ctrl.confirmBucketAt({4, 4, 7}).applied,
        "Carpet swap A -> B must succeed");
  check(carpetB->ownsItem(map.getTile({3, 3, 7})->getItem(0)) &&
            !carpetA->ownsItem(map.getTile({3, 3, 7})->getItem(0)),
        "Carpet B should replace Carpet A cleanly");
  check(!hist.undo(&map).empty() &&
            carpetA->ownsItem(map.getTile({3, 3, 7})->getItem(0)),
        "Carpet swap undo must restore Carpet A");

  ::TestHarness::setTestBrush(ctrl, tableA);
  const Position tableMask[2] = {{3, 4, 7}, {4, 4, 7}};
  check(ctrl.confirmBucketAt({3, 4, 7}, 0, tableMask).applied,
        "Table selection-masked fill must succeed");
  const auto *tTile = map.getTile({3, 4, 7});
  check(tableA->ownsItem(tTile->getItem(tTile->getItemCount() - 1)),
        "Table A should be placed inside selection mask");
  mode.cancelBucketMode();

  ::TestHarness::setTestBrush(ctrl, deco);
  check(mode.toggleBucketMode() && ctrl.confirmBucketAt({2, 2, 7}),
        "WallDecoration fill must succeed");
  check(map.getTile({2, 2, 7})->getItemCount() == 2 &&
            wall->ownsItem(map.getTile({2, 2, 7})->getItem(0)) &&
            deco->ownsItem(map.getTile({2, 2, 7})->getItem(1)),
        "WallDecoration fill must attach deco without removing base wall");
  check(ctrl.confirmBucketAt({2, 2, 7}, Modifiers::Ctrl) &&
            map.getTile({2, 2, 7})->getItemCount() == 1 &&
            wall->ownsItem(map.getTile({2, 2, 7})->getItem(0)),
        "WallDecoration Ctrl-erase must remove deco while keeping base wall");
  check(!hist.undo(&map).empty() && map.getTile({2, 2, 7})->getItemCount() == 2,
        "WallDecoration undo must restore deco");
}

void testScatterAndEraserStrategies() {
  BrushRegistry reg;
  auto wallPtr = std::make_unique<WallBrush>("sc_wall", 1000, reg);
  registerBasicWall(*wallPtr);
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));

  auto doodadPtr = std::make_unique<DoodadBrush>("flowers", 4000, reg, true);
  doodadPtr->setThickness(0.6f);
  DoodadAlternative alt;
  alt.addSingleItem(SingleItem{.itemId = 4000, .chance = 10});
  alt.addSingleItem(SingleItem{.itemId = 4001, .chance = 10});
  doodadPtr->addAlternative(std::move(alt));
  auto *doodad = doodadPtr.get();
  reg.addBrush(std::move(doodadPtr));

  ChunkedMap map;
  map.createNew(20, 20, 1098);
  buildWalledRoom(map, reg, *wall, 400, 2, 2, 8, 8);

  HistoryManager hist;
  BrushSettingsService settings;
  Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);

  ::TestHarness::setTestBrush(ctrl, doodad);
  check(mode.toggleBucketMode(), "Doodad Bucket enters mode");
  Map::Fill::BucketRegionResult dRes;
  check(Map::Fill::BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = doodad,
             .cursor_pos = {5, 5, 7},
             .viewport_bounds = {0, 0, 19, 19}},
            dRes) &&
            dRes.valid && dRes.tiles.size() == 25,
        "Doodad Bucket preview must collect all 25 room floor tiles");
  check(ctrl.confirmBucketAt({5, 5, 7}).applied,
        "Doodad scatter apply must succeed");
  size_t placed = 0;
  for (const auto &p : dRes.tiles) {
    if (doodad->tileHasOwnItem(map.getTile(p))) {
      ++placed;
    }
  }
  check(placed > 0, "Doodad scatter commit must place items inside room");
  check(!hist.undo(&map).empty(), "Doodad scatter undo must succeed");
  mode.cancelBucketMode();

  for (int32_t x = 3; x <= 5; ++x) {
    map.getTile({x, 4, 7})->addItemDirect(std::make_unique<Item>(5555));
  }
  ::TestHarness::setTestBrush(ctrl, ctrl.getEraserBrush());
  check(mode.toggleBucketMode() && ctrl.confirmBucketAt({4, 4, 7}),
        "Eraser connected fill must remove matching items");
  check(map.getTile({3, 4, 7})->getItemCount() == 0 &&
            map.getTile({4, 4, 7})->getItemCount() == 0 &&
            map.getTile({5, 4, 7})->getItemCount() == 0 &&
            map.getTile({4, 4, 7})->hasGround(),
        "Eraser fill must clear items while keeping ground");
  check(ctrl.confirmBucketAt({4, 4, 7}, Modifiers::Ctrl) &&
            !map.getTile({4, 4, 7})->hasGround(),
        "Eraser Ctrl super-erase must remove connected ground");
  check(!hist.undo(&map).empty() && map.getTile({4, 4, 7})->hasGround(),
        "Eraser super-erase undo must restore ground");
  mode.cancelBucketMode();
}

void testMixedEraserDoodadCarpetCanaryAndWallSwap() {
  // 1. EraserFillStrategy mixed stacks + target switch on B.
  {
    BrushRegistry reg;
    ChunkedMap map;
    map.createNew(10, 10, 1098);
    auto *a = map.getOrCreateTile({2, 2, 7});
    a->emplaceGround(400, nullptr);
    a->addItemDirect(std::make_unique<Item>(5555));
    a->addItemDirect(std::make_unique<Item>(6666));
    auto *b = map.getOrCreateTile({3, 2, 7});
    b->emplaceGround(400, nullptr);
    b->addItemDirect(std::make_unique<Item>(6666));
    b->addItemDirect(std::make_unique<Item>(5555));

    HistoryManager hist;
    BrushSettingsService settings;
    Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, ctrl.getEraserBrush());
    check(mode.toggleBucketMode(), "Enter Eraser Bucket");
    Map::Fill::BucketRegionResult rA, rB;
    check(Map::Fill::BucketRegionCollector::collect(
              {.map = &map,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = ctrl.getCurrentBrush(),
               .cursor_pos = {2, 2, 7},
               .viewport_bounds = {0, 0, 9, 9}},
              rA) &&
              rA.badge_text.find("Super-Erase") == std::string::npos,
          "Normal eraser bucket must not claim Super-Erase");
    check(Map::Fill::BucketRegionCollector::collect(
              {.map = &map,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = ctrl.getCurrentBrush(),
               .cursor_pos = {3, 2, 7},
               .viewport_bounds = {0, 0, 9, 9}},
              rB) &&
              rB.valid && rB.erase_mode && !rB.super_erase &&
              rB.total_matched_count == 2 && rB.source_match_item_id == 5555,
          "Eraser preview on B must switch target to top sword 5555");
    check(ctrl.confirmBucketAt({2, 2, 7}).applied, "Confirm Eraser at A");
    check(a->getItemCount() == 1 && a->getItem(0)->getServerId() == 5555 &&
              b->getItemCount() == 1 && b->getItem(0)->getServerId() == 5555,
          "Non-masked Eraser fill must erase only matched 6666 item");
  }

  // 2. Doodad Ctrl-erase ignores thickness < 1; explicit 0% skips fill.
  {
    BrushRegistry reg;
    auto dp = std::make_unique<DoodadBrush>("tuft", 4100, reg, true);
    dp->setThickness(0.5f);
    DoodadAlternative alt;
    alt.addSingleItem(SingleItem{.itemId = 4100, .chance = 10});
    dp->addAlternative(std::move(alt));
    auto *d = dp.get();
    reg.addBrush(std::move(dp));

    ChunkedMap map;
    map.createNew(12, 12, 1098);
    for (int32_t y = 2; y <= 6; ++y) {
      for (int32_t x = 2; x <= 6; ++x) {
        auto *t = map.getOrCreateTile({x, y, 7});
        t->emplaceGround(400, nullptr);
        t->addItemDirect(makeOwned(reg, *d, 4100));
      }
    }
    HistoryManager hist;
    BrushSettingsService settings;
    Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, d);
    check(mode.toggleBucketMode(), "Enter Doodad Bucket");
    check(ctrl.confirmBucketAt({4, 4, 7}, Modifiers::Ctrl).applied,
          "Doodad Ctrl-erase must succeed");
    for (int32_t y = 2; y <= 6; ++y) {
      for (int32_t x = 2; x <= 6; ++x) {
        check(!d->tileHasOwnItem(map.getTile({x, y, 7})),
              "Doodad Ctrl-erase must ignore thickness filter and clear all");
      }
    }
    settings.setUseCustomThickness(true);
    settings.setCustomThicknessMod(0.0f);
    Map::Fill::BucketRegionResult dRes;
    check(!Map::Fill::BucketRegionCollector::collect(
              {.map = &map,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = d,
               .cursor_pos = {4, 4, 7},
               .viewport_bounds = {0, 0, 11, 11}},
              dRes),
          "Explicit 0% doodad thickness must produce empty scatter preview");
  }

  // 3. Carpet Ctrl-erase on B while holding A leaves A untouched.
  {
    BrushRegistry reg;
    auto ca = std::make_unique<CarpetBrush>("ca", 3300, reg);
    ca->addAlignedItem(EdgeType::Center, 3300, 10);
    auto *caP = ca.get();
    reg.addBrush(std::move(ca));
    auto cb = std::make_unique<CarpetBrush>("cb", 3400, reg);
    cb->addAlignedItem(EdgeType::Center, 3400, 10);
    auto *cbP = cb.get();
    reg.addBrush(std::move(cb));

    ChunkedMap map;
    map.createNew(10, 10, 1098);
    auto *t = map.getOrCreateTile({3, 3, 7});
    t->emplaceGround(400, nullptr);
    t->addItemDirect(makeOwned(reg, *caP, 3300));
    t->addItemDirect(makeOwned(reg, *cbP, 3400));

    HistoryManager hist;
    BrushSettingsService settings;
    Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, caP);
    check(mode.toggleBucketMode() &&
              ctrl.confirmBucketAt({3, 3, 7}, Modifiers::Ctrl),
          "Carpet Ctrl-erase on B while holding A");
    check(caP->ownsItem(map.getTile({3, 3, 7})->getItem(0)) &&
              map.getTile({3, 3, 7})->getItemCount() == 1,
          "Carpet Ctrl-erase must erase only matched source brush B");
  }

  // 4. Canary zoneId == 0 Ctrl-erase works and already-zoned room is a no-op.
  {
    BrushRegistry reg;
    auto zoneSystems = AppLogic::createDefaultZoneSystems();
    ChunkedMap map;
    map.createNew(10, 10, 1400);
    MapFormatProfile prof;
    prof.zone_system_id = "canary";
    map.setFormatProfile(prof);
    auto store = std::make_unique<CanaryZoneStore>();
    store->addZone(5, "Arena");
    store->addZoneId({3, 3, 7}, 5);
    map.setZoneStore(std::move(store));
    map.getOrCreateTile({3, 3, 7})->emplaceGround(400, nullptr);

    HistoryManager hist;
    BrushSettingsService settings;
    Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setZoneToolRegistry(zoneSystems.tools.get());
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, ctrl.getZoneBrush());
    ctrl.getZoneBrush()->setZoneId(5, "Arena");
    check(mode.toggleBucketMode(), "Enter Canary Zone Bucket");
    Map::Fill::BucketRegionResult zRes;
    check(!Map::Fill::BucketRegionCollector::collect(
              {.map = &map,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = ctrl.getZoneBrush(),
               .cursor_pos = {3, 3, 7},
               .viewport_bounds = {0, 0, 9, 9}},
              zRes),
          "Zone fill on already-zoned room must be a no-op");
    const uint32_t revBeforeClear = map.getRevision();
    ctrl.getZoneBrush()->setZoneId(0, "Clear");
    check(Map::Fill::BucketRegionCollector::collect(
              {.map = &map,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = ctrl.getZoneBrush(),
               .cursor_pos = {3, 3, 7},
               .viewport_bounds = {0, 0, 9, 9}},
              zRes) &&
              ctrl.confirmBucketAt({3, 3, 7}, Modifiers::Ctrl),
          "Canary zoneId==0 Ctrl-erase must succeed");
    check(!map.getZoneStore()->hasDataAt({3, 3, 7}) &&
              map.getRevision() > revBeforeClear,
          "Canary zone data must be cleared and map revision bumped");
  }

  // 5. WallMaterialSwap resolves base WallBrush when WallDecoration shares ID.
  {
    BrushRegistry reg;
    auto src = std::make_unique<WallBrush>("w_src", 1000, reg);
    src->addWallItem(WallAlign::Pole, 1000, 10);
    auto deco = std::make_unique<WallDecorationBrush>("w_deco", 1000, reg);
    deco->addWallItem(WallAlign::Pole, 1000, 10);
    auto dst = std::make_unique<WallBrush>("w_dst", 2000, reg);
    dst->addWallItem(WallAlign::Pole, 2000, 10);
    auto *decoP = deco.get();
    auto *dstP = dst.get();
    reg.addBrush(std::move(src));
    reg.addBrush(std::move(deco));
    reg.addBrush(std::move(dst));
    ChunkedMap map;
    map.createNew(8, 8, 1098);
    map.getOrCreateTile({2, 2, 7})->addItemDirect(makeOwned(reg, *decoP, 1000));
    const auto plan = Map::planWallMaterialSwap(map, reg, {2, 2, 7}, *dstP, 1u,
                                                false, 64);
    check(plan.valid && plan.swappedWalls == 1,
          "WallMaterialSwap must resolve base WallBrush behind shared deco ID");
  }
}

} // namespace

TME_TEST_MAIN(BucketSurfaceAndRoomFillTests) {
  try {
    testRoomOverlayStrategies();
    testSurfaceStrategies();
    testScatterAndEraserStrategies();
    testMixedEraserDoodadCarpetCanaryAndWallSwap();
    std::cout << "BucketSurfaceAndRoomFillTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "BucketSurfaceAndRoomFillTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
