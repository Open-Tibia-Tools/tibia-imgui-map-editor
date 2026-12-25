#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/Selection/BucketRegionPreview.h"
#include "BucketFillTestHelpers.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Services/Map/Fill/FillStrategyRegistry.h"
#include "Services/Map/GroundFloodFill.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include <algorithm>
#include <iostream>
#include <memory>

namespace {

using namespace BucketFillTestHelpers;
using namespace MapEditor;
using namespace MapEditor::Services;

void testUncapped80x80BaseWallAndStackedCarpet() {
  // 1. 80x80 ground fill is uncapped.
  {
    BrushRegistry reg;
    auto g1 = std::make_unique<GroundBrush>("g1", 100, reg);
    g1->addGroundItem(100, 10);
    auto g2 = std::make_unique<GroundBrush>("g2", 101, reg);
    g2->addGroundItem(101, 10);
    auto *g2p = g2.get();
    reg.addBrush(std::move(g1));
    reg.addBrush(std::move(g2));
    ChunkedMap map;
    map.createNew(80, 80, 1098);
    for (int32_t y = 0; y < 80; ++y) {
      for (int32_t x = 0; x < 80; ++x) {
        map.getOrCreateTile({x, y, 7})->emplaceGround(100, nullptr);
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
    ::TestHarness::setTestBrush(ctrl, g2p);
    check(mode.toggleBucketMode(), "Enter Bucket for 80x80 uncapped test");
    bool capped = true;
    std::string capWarning;
    check(ctrl.confirmBucketAt({40, 40, 7}, 0, &capped, {}, &capWarning) &&
              !capped && capWarning.empty() &&
              map.getTile({0, 0, 7})->getGround()->getServerId() == 101 &&
              map.getTile({79, 79, 7})->getGround()->getServerId() == 101,
          "80x80 ground fill must succeed completely uncapped");
  }

  // 2. FillRegionUtils::isBaseWallItem resolves base WallBrush behind shared deco ID.
  {
    BrushRegistry reg;
    auto wall = std::make_unique<WallBrush>("base_w", 1000, reg);
    wall->addWallItem(WallAlign::Pole, 1000, 10);
    auto deco = std::make_unique<WallDecorationBrush>("deco_w", 1000, reg);
    deco->addWallItem(WallAlign::Pole, 1000, 10);
    auto *decoP = deco.get();
    reg.addBrush(std::move(wall));
    reg.addBrush(std::move(deco));
    auto item = makeOwned(reg, *decoP, 1000);
    check(Services::Map::Fill::isBaseWallItem(*item, &reg),
          "isBaseWallItem must detect base WallBrush behind shared deco ownerBrushId");
  }

  // 3. Stacked Carpet non-reuse & rejected click preserves ignoreCtrlUntilReleased.
  {
    BrushRegistry reg;
    auto c1 = std::make_unique<CarpetBrush>("c1", 3100, reg);
    c1->addAlignedItem(EdgeType::Center, 3100, 10);
    auto c2 = std::make_unique<CarpetBrush>("c2", 3200, reg);
    c2->addAlignedItem(EdgeType::Center, 3200, 10);
    auto c3 = std::make_unique<CarpetBrush>("c3", 3300, reg);
    c3->addAlignedItem(EdgeType::Center, 3300, 10);
    auto *c1p = c1.get();
    auto *c2p = c2.get();
    auto *c3p = c3.get();
    reg.addBrush(std::move(c1));
    reg.addBrush(std::move(c2));
    reg.addBrush(std::move(c3));
    ChunkedMap map;
    map.createNew(8, 8, 1098);
    auto *tA = map.getOrCreateTile({2, 2, 7});
    tA->emplaceGround(400, nullptr);
    tA->addItemDirect(makeOwned(reg, *c1p, 3100));
    tA->addItemDirect(makeOwned(reg, *c2p, 3200));
    auto *tB = map.getOrCreateTile({3, 2, 7});
    tB->emplaceGround(400, nullptr);
    tB->addItemDirect(makeOwned(reg, *c2p, 3200));
    tB->addItemDirect(makeOwned(reg, *c1p, 3100));
    HistoryManager hist;
    BrushSettingsService settings;
    Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, c3p);
    check(mode.toggleBucketMode(true), "Enter Carpet Bucket with ignoreCtrl");
    AppLogic::BucketRegionPreviewCache cache;
    AppLogic::BucketPreviewRequest req;
    req.map = &map;
    req.registry = &reg;
    req.brush_settings = &settings;
    req.brush = c3p;
    req.cursor_pos = {2, 2, 7};
    req.viewport_bounds = {0, 0, 7, 7};
    AppLogic::BucketRegionPreview::update(req, cache);
    const uint64_t revA = cache.preview.revision;
    req.cursor_pos = {3, 2, 7};
    AppLogic::BucketRegionPreview::update(req, cache);
    check(cache.preview.revision > revA &&
              cache.region.source_surface_brush == c1p,
          "Stacked carpet hover move must rebuild for top brush on B");
    const Position outsideMask[1] = {{6, 6, 7}};
    check(!ctrl.confirmBucketAt({3, 2, 7}, Modifiers::Ctrl, nullptr, outsideMask),
          "Click outside explicit mask must fail");
    check(ctrl.isIgnoringBucketCtrlUntilReleased() &&
              (ctrl.resolveEffectiveBucketModifiers(Modifiers::Ctrl) &
               Modifiers::Ctrl) == 0,
          "Rejected click must preserve ignoreCtrlUntilReleased");
  }
}

void testRoomConstrainedGroundBucketAndShiftOverride() {
  BrushRegistry reg;
  auto woodPtr = std::make_unique<GroundBrush>("wood", 100, reg);
  woodPtr->addGroundItem(100, 10);
  reg.addBrush(std::move(woodPtr));

  auto grassPtr = std::make_unique<GroundBrush>("grass", 200, reg);
  grassPtr->addGroundItem(200, 10);
  reg.addBrush(std::move(grassPtr));

  auto stonePtr = std::make_unique<GroundBrush>("stone", 300, reg);
  stonePtr->addGroundItem(300, 10);
  auto *stone = stonePtr.get();
  reg.addBrush(std::move(stonePtr));

  auto wallPtr = std::make_unique<WallBrush>("brick_wall", 1000, reg);
  registerBasicWall(*wallPtr);
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));

  auto doorPtr = std::make_unique<DoorBrush>("normal_door", 1500,
                                             DoorType::Normal, reg);
  auto *door = doorPtr.get();
  reg.addBrush(std::move(doorPtr));

  auto decoPtr = std::make_unique<WallDecorationBrush>("banner", 1800, reg);
  decoPtr->addWallItem(WallAlign::Pole, 1800, 10);
  auto *deco = decoPtr.get();
  reg.addBrush(std::move(decoPtr));

  Domain::ItemType doorType;
  doorType.server_id = 1500;
  doorType.group = Domain::ItemGroup::Door;
  doorType.item_type = Domain::ItemTypeEnum::Door;

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  for (int32_t y = 0; y < 16; ++y) {
    for (int32_t x = 0; x < 16; ++x) {
      map.getOrCreateTile({x, y, 7})->emplaceGround(200, nullptr);
    }
  }
  for (int32_t y = 2; y <= 5; ++y) {
    for (int32_t x = 2; x <= 10; ++x) {
      map.getTile({x, y, 7})->emplaceGround(100, nullptr);
    }
  }
  for (int32_t x = 7; x <= 10; ++x) {
    map.getTile({x, 6, 7})->emplaceGround(100, nullptr);
  }
  for (int32_t x = 2; x <= 10; ++x) {
    map.getTile({x, 2, 7})->addItemDirect(makeOwned(reg, *wall, 1000));
    map.getTile({x, 6, 7})->addItemDirect(makeOwned(reg, *wall, 1000));
  }
  for (int32_t y = 3; y <= 5; ++y) {
    map.getTile({2, y, 7})->addItemDirect(makeOwned(reg, *wall, 1000));
    map.getTile({10, y, 7})->addItemDirect(makeOwned(reg, *wall, 1000));
    if (y == 4) {
      auto doorItem = std::make_unique<Item>(1500);
      doorItem->setOwnerBrushId(reg.getBrushId(door));
      doorItem->setType(&doorType);
      map.getTile({6, y, 7})->addItemDirect(std::move(doorItem));
    } else {
      map.getTile({6, y, 7})->addItemDirect(makeOwned(reg, *wall, 1000));
    }
  }
  map.getTile({4, 4, 7})->addItemDirect(makeOwned(reg, *deco, 1800));

  HistoryManager hist;
  BrushSettingsService settings;
  settings.setAutoBorder(false);
  Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);
  ::TestHarness::setTestBrush(ctrl, stone);
  check(mode.toggleBucketMode(), "Enter Ground Bucket in Room A");
  auto collectAt = [&](const Position &p, bool ignoreWalls = false) {
    Services::Map::Fill::BucketRegionResult r;
    (void)Services::Map::Fill::BucketRegionCollector::collect(
        {.map = &map,
         .registry = &reg,
         .brush_settings = &settings,
         .brush = stone,
         .cursor_pos = p,
         .viewport_bounds = {0, 0, 15, 15},
         .ignore_room_walls = ignoreWalls},
        r);
    return r;
  };

  auto rWall = collectAt({6, 3, 7});
  check(!rWall.valid &&
            rWall.badge_text.find("Shift: Ignore walls") != std::string::npos,
        "Hovering wall without Shift must be invalid with Shift hint");
  auto rDoor = collectAt({6, 4, 7});
  check(!rDoor.valid &&
            rDoor.badge_text.find("Shift: Ignore walls") != std::string::npos,
        "Hovering door without Shift must be invalid with Shift hint");

  AppLogic::BucketRegionPreviewCache rCache;
  AppLogic::BucketPreviewRequest rReq;
  rReq.map = &map;
  rReq.registry = &reg;
  rReq.brush_settings = &settings;
  rReq.brush = stone;
  rReq.cursor_pos = {4, 4, 7};
  rReq.viewport_bounds = {0, 0, 15, 15};
  AppLogic::BucketRegionPreview::update(rReq, rCache);
  check(rCache.preview.valid &&
            rCache.preview.badge_text.find("Shift: Ignore walls") !=
                std::string::npos,
        "Room A Ground fill preview must be valid with Shift hint");

  rReq.cursor_pos = {6, 3, 7};
  AppLogic::BucketRegionPreview::update(rReq, rCache);
  check(!rCache.preview.valid &&
            rCache.preview.badge_text.find("Shift: Ignore walls") !=
                std::string::npos &&
            !ctrl.confirmBucketAt({6, 3, 7}) &&
            map.getTile({4, 4, 7})->getGround()->getServerId() == 100,
        "Moving from Room A floor onto wall must replan, block, and no-op");
  rReq.cursor_pos = {4, 4, 7};
  AppLogic::BucketRegionPreview::update(rReq, rCache);
  check(rCache.preview.valid, "Return to Room A floor valid");
  rReq.cursor_pos = {6, 4, 7};
  AppLogic::BucketRegionPreview::update(rReq, rCache);
  check(!rCache.preview.valid &&
            rCache.preview.badge_text.find("Shift: Ignore walls") !=
                std::string::npos &&
            !ctrl.confirmBucketAt({6, 4, 7}) &&
            map.getTile({4, 4, 7})->getGround()->getServerId() == 100,
        "Moving from Room A floor onto door must replan, block, and no-op");

  check(ctrl.confirmBucketAt({4, 4, 7}), "Apply room-constrained Room A fill");
  for (int32_t y = 3; y <= 5; ++y) {
    for (int32_t x = 3; x <= 5; ++x) {
      check(map.getTile({x, y, 7})->getGround()->getServerId() == 300,
            "Room A interior (including standalone deco tile) must become stone");
    }
  }
  check(map.getTile({2, 2, 7})->getGround()->getServerId() == 300 &&
            map.getTile({6, 2, 7})->getGround()->getServerId() == 300 &&
            map.getTile({6, 4, 7})->getGround()->getServerId() == 300 &&
            map.getTile({2, 4, 7})->getGround()->getServerId() == 300,
        "Matching wood under enclosing wall/door/corner must be filled");
  check(map.getTile({4, 6, 7})->getGround()->getServerId() == 200,
        "Non-matching grass under south wall must remain untouched");
  check(map.getTile({8, 4, 7})->getGround()->getServerId() == 100 &&
            map.getTile({7, 3, 7})->getGround()->getServerId() == 100,
        "Room B wood must NOT be leaked into across wall/door");

  check(!hist.undo(&map).empty() &&
            map.getTile({4, 4, 7})->getGround()->getServerId() == 100 &&
            map.getTile({6, 4, 7})->getGround()->getServerId() == 100,
        "Undo must restore Room A interior and wall boundary");
  check(!hist.redo(&map).empty() &&
            map.getTile({4, 4, 7})->getGround()->getServerId() == 300,
        "Redo must reapply Room A fill");
  check(!hist.undo(&map).empty(), "Undo back to initial wood");

  Domain::ItemType rawWallType;
  rawWallType.server_id = 1999;
  rawWallType.flags =
      Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles;
  rawWallType.always_on_top_order = 2;
  for (int32_t y = 3; y <= 5; ++y) {
    auto rw = std::make_unique<Item>(1999);
    rw->setType(&rawWallType);
    map.getTile({4, y, 7})->addItemDirect(std::move(rw));
  }
  check(ctrl.confirmBucketAt({3, 4, 7}), "Apply fill left of raw wall");
  check(map.getTile({3, 4, 7})->getGround()->getServerId() == 300 &&
            map.getTile({4, 4, 7})->getGround()->getServerId() == 300 &&
            map.getTile({5, 4, 7})->getGround()->getServerId() == 100,
        "Raw ItemType::isWall() must block expansion into east side");
  check(!hist.undo(&map).empty(), "Undo raw wall fill");

  for (int32_t y = 3; y <= 5; ++y) {
    map.getTile({4, y, 7})->removeItemsIf(
        [](const Item *it) { return it && it->getServerId() == 1999; });
  }
  auto rShift = collectAt({4, 4, 7}, true);
  check(rShift.valid &&
            rShift.badge_text.find("Fill (All)") != std::string::npos,
        "Shift modifier must switch badge to Fill (All)");
  check(ctrl.confirmBucketAt({4, 4, 7}, Modifiers::Shift),
        "Shift-confirm must fill across Room A and Room B");
  check(map.getTile({4, 4, 7})->getGround()->getServerId() == 300 &&
            map.getTile({8, 4, 7})->getGround()->getServerId() == 300 &&
            map.getTile({4, 6, 7})->getGround()->getServerId() == 200,
        "Shift fill must cross walls/doors while respecting ground type");
}

void testLargeGroundFillAndEmptyCap() {
  BrushRegistry reg;
  auto srcPtr = std::make_unique<GroundBrush>("big_src", 100, reg);
  srcPtr->addGroundItem(100, 10);
  auto dstPtr = std::make_unique<GroundBrush>("big_dst", 200, reg);
  dstPtr->addGroundItem(200, 10);
  auto *dst = dstPtr.get();
  reg.addBrush(std::move(srcPtr));
  reg.addBrush(std::move(dstPtr));

  ChunkedMap map;
  map.createNew(128, 128, 1098);
  for (int32_t y = 0; y < 128; ++y) {
    for (int32_t x = 0; x < 128; ++x) {
      map.getOrCreateTile({x, y, 7})->emplaceGround(100, nullptr);
    }
  }
  HistoryManager hist;
  BrushSettingsService settings;
  settings.setAutoBorder(true);
  Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);
  ::TestHarness::setTestBrush(ctrl, dst);
  check(mode.toggleBucketMode(), "Enter Bucket on 128x128 map");
  Services::Map::Fill::BucketRegionResult bigRes;
  check(Services::Map::Fill::BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = dst,
             .cursor_pos = {64, 64, 7},
             .viewport_bounds = {0, 0, 127, 127}},
            bigRes) &&
            bigRes.valid && !bigRes.viewport_clipped &&
            bigRes.tiles.size() == 16384 && bigRes.is_ground_like,
        "128x128 Ground Bucket preview must be uncapped (16,384 tiles)");

  bool capped = true;
  std::string capWarning;
  check(ctrl.confirmBucketAt({64, 64, 7}, 0, &capped, {}, &capWarning) &&
            !capped && capWarning.empty(),
        "128x128 confirmBucketAt must succeed uncapped");
  check(map.getTile({0, 0, 7})->getGround()->getServerId() == 200 &&
            map.getTile({127, 127, 7})->getGround()->getServerId() == 200,
        "128x128 fill must reach all corners");
  check(!hist.undo(&map).empty() &&
            map.getTile({0, 0, 7})->getGround()->getServerId() == 100 &&
            map.getTile({127, 127, 7})->getGround()->getServerId() == 100,
        "128x128 undo must restore all corners");
  check(!hist.redo(&map).empty() &&
            map.getTile({64, 64, 7})->getGround()->getServerId() == 200,
        "128x128 redo must restore filled ground");

  ChunkedMap emptyMap;
  emptyMap.createNew(140, 140, 1098);
  HistoryManager emptyHist;
  ctrl.initialize(&emptyMap, &emptyHist, nullptr);
  ::TestHarness::setTestBrush(ctrl, dst);
  check(mode.toggleBucketMode(), "Enter Bucket on empty 140x140 map");
  bool emptyCapped = false;
  std::string emptyWarning;
  check(ctrl.confirmBucketAt({70, 70, 7}, 0, &emptyCapped, {}, &emptyWarning) &&
            emptyCapped && emptyWarning.find("16,384-tile") != std::string::npos,
        "Empty-void fill on 140x140 map must cap at 16,384 tiles with warning");

  ChunkedMap stripMap;
  stripMap.createNew(530, 5, 1098);
  for (int32_t x = 1; x <= 515; ++x) {
    stripMap.getOrCreateTile({x, 2, 7})->emplaceGround(100, nullptr);
  }
  HistoryManager stripHist;
  ctrl.initialize(&stripMap, &stripHist, nullptr);
  ::TestHarness::setTestBrush(ctrl, dst);
  check(mode.toggleBucketMode(), "Enter Bucket on 512-radius strip");
  bool radiusCapped = false;
  std::string radiusWarning;
  check(ctrl.confirmBucketAt({1, 2, 7}, 0, &radiusCapped, {}, &radiusWarning) &&
            radiusCapped &&
            radiusWarning.find("65,536 tiles / 512-tile radius") !=
                std::string::npos,
        "512-tile radius cap must report both tile and radius limits");
}

void testSpringLoadedBucketHold() {
  BrushRegistry reg;
  auto g1Ptr = std::make_unique<GroundBrush>("bh_g1", 100, reg);
  g1Ptr->addGroundItem(100, 10);
  auto *g1 = g1Ptr.get();
  reg.addBrush(std::move(g1Ptr));

  auto g2Ptr = std::make_unique<GroundBrush>("bh_g2", 200, reg);
  g2Ptr->addGroundItem(200, 10);
  auto *g2 = g2Ptr.get();
  reg.addBrush(std::move(g2Ptr));

  auto wallPtr = std::make_unique<WallBrush>("bh_wall", 1000, reg);
  registerBasicWall(*wallPtr);
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));

  auto c1Ptr = std::make_unique<CarpetBrush>("bh_c1", 3100, reg);
  c1Ptr->addAlignedItem(EdgeType::Center, 3100, 10);
  auto *c1 = c1Ptr.get();
  reg.addBrush(std::move(c1Ptr));

  auto c2Ptr = std::make_unique<CarpetBrush>("bh_c2", 3200, reg);
  c2Ptr->addAlignedItem(EdgeType::Center, 3200, 10);
  auto *c2 = c2Ptr.get();
  reg.addBrush(std::move(c2Ptr));

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  for (int32_t y = 1; y <= 6; ++y) {
    for (int32_t x = 1; x <= 9; ++x) {
      map.getOrCreateTile({x, y, 7})->emplaceGround(100, nullptr);
    }
    map.getTile({5, y, 7})->addItemDirect(makeOwned(reg, *wall, 1000));
  }
  map.getTile({2, 2, 7})->addItemDirect(makeOwned(reg, *c1, 3100));

  HistoryManager hist;
  BrushSettingsService settings;
  settings.setAutoBorder(false);
  settings.setCarpetStackMode(false);
  Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);

  ::TestHarness::setTestBrush(ctrl, g2);
  check(mode.beginBucketHold() && ctrl.isBucketMode() &&
            ctrl.isBucketHoldActive(),
        "beginBucketHold from Paint must enter hold Bucket mode");
  check(ctrl.confirmBucketAt({2, 3, 7}, Modifiers::Ctrl | Modifiers::Shift) &&
            map.getTile({2, 3, 7})->getGround()->getServerId() == 200 &&
            map.getTile({8, 3, 7})->getGround()->getServerId() == 200,
        "Ctrl+Shift+D hold must honor Shift (Fill All) across wall");
  mode.endBucketHold();
  check(!ctrl.isBucketHoldActive() && !ctrl.isBucketMode() &&
            ctrl.getActiveTool() == Core::CanvasBaseTool::Paint,
        "endBucketHold must restore Paint mode");
  check(mode.toggleSelectionTool() &&
            ctrl.getActiveTool() == Core::CanvasBaseTool::Select &&
            mode.toggleSelectionTool() &&
            ctrl.getActiveTool() == Core::CanvasBaseTool::Paint,
        "Space after hold must resume Paint, not temporary Bucket");

  check(!hist.undo(&map).empty(), "Undo ground fill");
  ::TestHarness::setTestBrush(ctrl, c2);
  check(mode.beginBucketHold(), "Enter Carpet hold");
  check(ctrl.confirmBucketAt({2, 2, 7}, Modifiers::Ctrl) &&
            c2->ownsItem(map.getTile({2, 2, 7})->getItem(0)),
        "Hold Bucket must strip Ctrl and swap Carpet instead of erasing");
  mode.endBucketHold();
  check(mode.toggleBucketMode() &&
            ctrl.confirmBucketAt({2, 2, 7}, Modifiers::Ctrl) &&
            map.getTile({2, 2, 7})->getItemCount() == 0,
        "Persistent Ribbon Bucket must still honor Ctrl erase");
  mode.cancelBucketMode();

  ::TestHarness::setTestBrush(ctrl, g2);
  mode.setBaseTool(Core::CanvasBaseTool::Select);
  check(ctrl.getActiveTool() == Core::CanvasBaseTool::Select &&
            ctrl.getSelectedBrush() == g2,
        "Precondition: Select mode with remembered GroundBrush");
  check(mode.beginBucketHold() && ctrl.isBucketHoldActive() &&
            ctrl.isBucketMode() &&
            ctrl.confirmBucketAt({2, 3, 7}, Modifiers::Ctrl) &&
            map.getTile({2, 3, 7})->getGround()->getServerId() == 200,
        "Hold from Select must temporarily use remembered brush");
  mode.endBucketHold();
  check(!ctrl.isBucketHoldActive() && !ctrl.hasBrush() &&
            ctrl.getActiveTool() == Core::CanvasBaseTool::Select &&
            ctrl.getSelectedBrush() == g2,
        "endBucketHold from Select must restore Select and keep last brush");

  check(mode.setBaseTool(Core::CanvasBaseTool::Bucket) &&
            !ctrl.isBucketHoldActive() && ctrl.isBucketMode(),
        "Enter persistent Ribbon Bucket");
  check(mode.beginBucketHold() && !ctrl.isBucketHoldActive(),
        "beginBucketHold must not hijack persistent Bucket");
  mode.endBucketHold();
  check(ctrl.isBucketMode() && !ctrl.isBucketHoldActive(),
        "endBucketHold must leave persistent Ribbon Bucket active");

  check(mode.setBaseTool(Core::CanvasBaseTool::Paint) &&
            mode.beginBucketHold() && ctrl.isBucketHoldActive(),
        "Enter hold from Paint for cancel check");
  mode.cancelBucketMode();
  check(!ctrl.isBucketHoldActive() && !ctrl.isBucketMode() &&
            ctrl.getActiveTool() == Core::CanvasBaseTool::Paint,
        "cancelBucketMode during hold must exit back to Paint");

  check(mode.setBaseTool(Core::CanvasBaseTool::Bucket) &&
            mode.toggleSelectionTool() &&
            ctrl.getActiveTool() == Core::CanvasBaseTool::Select &&
            mode.beginBucketHold() && ctrl.isBucketHoldActive(),
        "Hold from Select entered from persistent Bucket");
  mode.endBucketHold();
  check(ctrl.getActiveTool() == Core::CanvasBaseTool::Select &&
            mode.toggleSelectionTool() &&
            ctrl.getActiveTool() == Core::CanvasBaseTool::Bucket,
        "Hold from Select must preserve Space resuming persistent Bucket");

  check(mode.setBaseTool(Core::CanvasBaseTool::Paint) &&
            mode.toggleSelectionTool() && mode.beginBucketHold() &&
            !mode.toggleBucketMode() &&
            ctrl.getActiveTool() == Core::CanvasBaseTool::Select &&
            mode.toggleSelectionTool() &&
            ctrl.getActiveTool() == Core::CanvasBaseTool::Paint,
        "toggleBucketMode during hold from Select must exit to Select");

  check(mode.setBaseTool(Core::CanvasBaseTool::Bucket) &&
            mode.toggleSelectionTool() && mode.beginBucketHold(),
        "Hold from Select (entered from Bucket) before switching brush");
  ::TestHarness::setTestBrush(ctrl, g1);
  mode.endBucketHold();
  check(ctrl.getActiveTool() == Core::CanvasBaseTool::Paint &&
            ctrl.getCurrentBrush() == g1 && mode.toggleSelectionTool() &&
            mode.toggleSelectionTool() &&
            ctrl.getActiveTool() == Core::CanvasBaseTool::Paint,
        "Picking a brush during hold from Select keeps it and resumes Paint");

  mode.setBaseTool(Core::CanvasBaseTool::Select);
  reg.clear();
  check(!mode.beginBucketHold() && !ctrl.isBucketHoldActive() &&
            !ctrl.hasBrush(),
        "beginBucketHold must reject stale brush after BrushRegistry::clear()");
}

} // namespace

int main() {
  try {
    testUncapped80x80BaseWallAndStackedCarpet();
    testRoomConstrainedGroundBucketAndShiftOverride();
    testLargeGroundFillAndEmptyCap();
    testSpringLoadedBucketHold();
    std::cout << "BucketGroundFillTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "BucketGroundFillTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
