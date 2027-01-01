#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/WallPushPull.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/WallPushPullPreviewProvider.h"
#include "Tests/TestBrushModeHelper.h"
#include "Tests/WallPushPullCornerCases.h"
#include "Tests/WallUxTestHelpers.h"
#include "Tests/TestEntry.h"
#include <cstdint>
#include <iostream>
#include <memory>

namespace {

using namespace WallUxTests;

struct WallPushPullFixture {
  BrushRegistry reg;
  WallBrush *wb = nullptr;
  WallDecorationBrush *deco = nullptr;
  ItemType hangableType;
  ItemType groundType;
  ItemType wallBottomType;

  WallPushPullFixture() {
    auto wbPtr = makeFullWall("pp_wall", 3000, reg);
    wbPtr->addWallItem(WallAlign::Horizontal, 3099, 0);
    auto decoPtr = std::make_unique<WallDecorationBrush>("pp_deco", 3500, reg);
    decoPtr->addWallItem(WallAlign::Horizontal, 3506, 10);
    wb = wbPtr.get();
    deco = decoPtr.get();
    reg.addBrush(std::move(wbPtr));
    reg.addBrush(std::move(decoPtr));
    hangableType.flags = ItemFlag::IsHangable;
    groundType.group = ItemGroup::Ground;
    wallBottomType.flags = ItemFlag::AlwaysOnBottom;
    wallBottomType.always_on_top_order = 1;
  }
};

// 1) Alt+Click without drag preserves door toggle and chance=0 variant cycle.
void testAltClickDoorAndVariantCycle() {
  WallPushPullFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  HistoryManager hist;
  Services::BrushSettingsService settings;
  Services::Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&fx.reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  ::TestHarness::setTestBrush(ctrl, fx.wb);

  const Position pDoor{10, 10, 7};
  const Position pVar{12, 10, 7};
  map.getOrCreateTile(pDoor)->addItemDirect(makeOwned(fx.reg, *fx.wb, 3050));
  map.getOrCreateTile(pVar)->addItemDirect(makeOwned(fx.reg, *fx.wb, 3006));
  ctrl.beginStroke(Modifiers::Alt, false);
  ctrl.continueStroke(pDoor);
  require(ctrl.endStroke(false) && hasId(map.getTile(pDoor), 3051),
          "Alt+Click without drag must toggle door 3050->3051");
  ctrl.beginStroke(Modifiers::Alt, false);
  ctrl.continueStroke(pVar);
  require(ctrl.endStroke(false) && hasId(map.getTile(pVar), 3099),
          "Alt+Click without drag must cycle chance=0 variant");
}

// 2) Rubber-band bay (Size=1) on 9-tile room wall + invert notch + preset 3w bay.
void testRubberBandBayAndInvertNotch() {
  WallPushPullFixture fx;
  ChunkedMap map;
  map.createNew(40, 40, 1098);
  buildRoom(map, fx.reg, *fx.wb, 10, 10, 18, 14);
  auto *doorTile = map.getTile({14, 10, 7});
  doorTile->clearItems();
  auto door = makeOwned(fx.reg, *fx.wb, 3050);
  door->setDoorId(1);
  door->setActionId(501);
  door->setUniqueId(601);
  doorTile->addItemDirect(std::move(door));
  doorTile->addItemDirect(makeOwned(fx.reg, *fx.deco, 3506));
  auto torch = std::make_unique<Item>(777);
  torch->setType(&fx.hangableType);
  doorTile->addItemDirect(std::move(torch));
  doorTile->emplaceGround(100, &fx.groundType);
  doorTile->addItemDirect(std::make_unique<Item>(999));

  HistoryManager hist;
  Services::BrushSettingsService settings;
  settings.setBrushSizeAxes(1, 1);
  Services::Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&fx.reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  ::TestHarness::setTestBrush(ctrl, fx.wb);

  ctrl.beginStroke(Modifiers::Alt, false);
  ctrl.continueStroke({14, 10, 7});
  ctrl.continueStroke({14, 7, 7});
  const auto badge = ctrl.getActiveCursorBadge();
  require(badge.has_value() && badge->text == "Wall Stretch: 3N (1w bay)",
          "Rubber bay badge must read 'Wall Stretch: 3N (1w bay)'");
  auto *ppPreview =
      dynamic_cast<Services::Preview::WallPushPullPreviewProvider *>(
          preview.getProvider());
  require(ppPreview && !ppPreview->getTiles().empty() &&
              ppPreview->getTiles().front().replace_map_hooks,
          "Wall stretch preview must be active with replace_map_hooks");
  require(ctrl.endStroke(false), "Rubber bay outward commit must succeed");

  const auto *dest = map.getTile({14, 7, 7});
  const auto *movedDoor = findItemById(dest, 3050);
  require(movedDoor && movedDoor->getDoorId() == 1 &&
              movedDoor->getActionId() == 501 &&
              movedDoor->getUniqueId() == 601 && hasId(dest, 3506) &&
              hasId(dest, 777),
          "Rubber bay must carry door metadata, deco, and hangable");
  require(map.getTile({14, 10, 7})->hasGround() &&
              hasId(map.getTile({14, 10, 7}), 999) &&
              !hasAnyWallOfBrush(map.getTile({14, 10, 7}), *fx.wb, fx.reg),
          "Rubber bay must leave ground and furniture at origin");
  require(hasAnyWallOfBrush(map.getTile({13, 9, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({13, 7, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({15, 7, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({10, 10, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({18, 10, 7}), *fx.wb, fx.reg) &&
              !hasAnyWallOfBrush(map.getTile({12, 9, 7}), *fx.wb, fx.reg),
          "Rubber bay must build flank walls at x=13/15 and leave wall intact");

  const auto invertPlan =
      Services::Map::planWallPushPull(map, fx.reg, {14, 7, 7}, {14, 12, 7});
  require(invertPlan.valid && invertPlan.delta == 5 &&
              Services::Map::applyWallPushPull(map, hist, invertPlan).applied &&
              !map.getTile({13, 7, 7}) && !map.getTile({13, 8, 7}) &&
              !map.getTile({13, 9, 7}) &&
              hasAnyWallOfBrush(map.getTile({13, 10, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({13, 12, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({14, 12, 7}), *fx.wb, fx.reg),
          "Invert notch must retract North flanks and extrude South notch");
  require(!hist.undo(&map).empty() &&
              hasAnyWallOfBrush(map.getTile({14, 7, 7}), *fx.wb, fx.reg) &&
              !map.getTile({13, 11, 7}) && !map.getTile({13, 12, 7}) &&
              !map.getTile({14, 12, 7}),
          "Invert notch undo must restore North bay");
  require(!hist.undo(&map).empty() && hasId(map.getTile({14, 10, 7}), 3050) &&
              !map.getTile({14, 7, 7}),
          "Rubber bay undo must restore flat wall");

  settings.setExactBrushSize(false);
  settings.setStandardSize(1);
  ctrl.beginStroke(Modifiers::Alt, false);
  ctrl.continueStroke({14, 10, 7});
  ctrl.continueStroke({14, 8, 7});
  const auto presetBadge = ctrl.getActiveCursorBadge();
  require(presetBadge.has_value() &&
              presetBadge->text == "Wall Stretch: 2N (3w bay)",
          "Standard preset size=1 must preview 'Wall Stretch: 2N (3w bay)'");
  require(ctrl.endStroke(false) &&
              hasAnyWallOfBrush(map.getTile({13, 8, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({14, 8, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({15, 8, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({12, 9, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({16, 9, 7}), *fx.wb, fx.reg),
          "Standard preset size=1 must stretch 3-tile inner bay");
}

// 3) Size=3 full 5x5 stretch, inward clamp, T-junction isolation, Esc, drag-back.
void testFullSpanStretchTJunctionAndCancel() {
  WallPushPullFixture fx;
  ChunkedMap map;
  map.createNew(40, 40, 1098);
  buildRoom(map, fx.reg, *fx.wb, 10, 10, 14, 14);
  HistoryManager hist;
  const auto expandPlan = Services::Map::planWallPushPull(
      map, fx.reg, {12, 10, 7}, {12, 8, 7}, Services::Map::WallPushAxis::None,
      true, 0, 3, 3);
  require(expandPlan.valid && expandPlan.innerWidth == 3 &&
              Services::Map::applyWallPushPull(map, hist, expandPlan).applied &&
              hasAnyWallOfBrush(map.getTile({10, 9, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(map.getTile({14, 9, 7}), *fx.wb, fx.reg),
          "Size=3 on 5x5 room must stretch full wall between corners");
  require(!hist.undo(&map).empty(), "Expand undo must succeed");

  const auto clampPlan = Services::Map::planWallPushPull(
      map, fx.reg, {12, 10, 7}, {12, 18, 7}, Services::Map::WallPushAxis::None,
      true, 0, 3, 3);
  require(clampPlan.valid && clampPlan.clamped && clampPlan.delta == 3,
          "Pulling past South wall y=14 must clamp at y=13 (delta=3)");

  const auto fullSpanDiag = Services::Map::planWallPushPull(
      map, fx.reg, {12, 10, 7}, {18, 8, 7}, Services::Map::WallPushAxis::None,
      true, 0, 3, 3);
  require(fullSpanDiag.valid && fullSpanDiag.deltaX == 0 &&
              fullSpanDiag.deltaY == -2,
          "Full-span stretch must not inflate lateral deltaX");

  ChunkedMap twoRoom;
  twoRoom.createNew(40, 40, 1098);
  buildRoom(twoRoom, fx.reg, *fx.wb, 10, 10, 20, 14);
  for (int32_t y = 11; y <= 13; ++y) {
    twoRoom.getOrCreateTile({15, y, 7})
        ->addItemDirect(makeOwned(fx.reg, *fx.wb, 3000));
  }
  for (int32_t y = 10; y <= 14; ++y) {
    fx.wb->rebuildTile(twoRoom, {15, y, 7});
  }
  const auto isoPlan = Services::Map::planWallPushPull(
      twoRoom, fx.reg, {12, 10, 7}, {12, 8, 7},
      Services::Map::WallPushAxis::None, true, 0, 5, 5);
  require(isoPlan.valid && isoPlan.innerWidth == 4 &&
              Services::Map::applyWallPushPull(twoRoom, hist, isoPlan).applied &&
              hasAnyWallOfBrush(twoRoom.getTile({10, 8, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(twoRoom.getTile({15, 8, 7}), *fx.wb, fx.reg) &&
              !hasAnyWallOfBrush(twoRoom.getTile({16, 8, 7}), *fx.wb, fx.reg) &&
              hasAnyWallOfBrush(twoRoom.getTile({16, 10, 7}), *fx.wb, fx.reg),
          "T-junction must isolate Room 1 stretch from Room 2");

  Services::BrushSettingsService settings;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&fx.reg);
  ctrl.setBrushSettingsService(&settings);
  ::TestHarness::setTestBrush(ctrl, fx.wb);
  const uint32_t revBefore = map.getRevision();
  ctrl.beginStroke(Modifiers::Alt, false);
  ctrl.continueStroke({12, 10, 7});
  ctrl.continueStroke({12, 8, 7});
  ctrl.cancelStroke();
  require(map.getRevision() == revBefore, "Esc cancel must leave map clean");

  ctrl.beginStroke(Modifiers::Alt, false);
  ctrl.continueStroke({12, 10, 7});
  ctrl.continueStroke({12, 8, 7});
  ctrl.continueStroke({12, 10, 7});
  const auto backBadge = ctrl.getActiveCursorBadge();
  require(backBadge.has_value() &&
              backBadge->text == "Wall Stretch: 0 (no change)",
          "Drag back badge must show 'Wall Stretch: 0 (no change)'");
  require(!ctrl.endStroke(false) && map.getRevision() == revBefore,
          "Drag back to origin must not mutate map");

  ChunkedMap blkMap;
  blkMap.createNew(24, 24, 1098);
  for (int32_t x = 10; x <= 14; ++x) {
    blkMap.getOrCreateTile({x, 10, 7})
        ->addItemDirect(makeOwned(fx.reg, *fx.wb, 3006));
    blkMap.getOrCreateTile({x, 11, 7})
        ->addItemDirect(makeOwned(fx.reg, *fx.wb, 3006));
  }
  ctrl.initialize(&blkMap, &hist, nullptr);
  ::TestHarness::setTestBrush(ctrl, fx.wb);
  const uint32_t blkRevBefore = blkMap.getRevision();
  ctrl.beginStroke(Modifiers::Alt, false);
  ctrl.continueStroke({12, 10, 7});
  ctrl.continueStroke({12, 13, 7});
  const auto zeroBadge = ctrl.getActiveCursorBadge();
  require(zeroBadge.has_value() &&
              zeroBadge->text == "Wall Stretch: 0 (no change)",
          "Clamped-to-0 collision badge must read 'Wall Stretch: 0 (no change)'");
  require(!ctrl.endStroke(false) && blkMap.getRevision() == blkRevBefore,
          "Clamped-to-0 stretch must not mutate map");
}

// 4) Stack ordering & parallel collision clamp.
void testStackOrderingAndParallelCollision() {
  WallPushPullFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  buildRoom(map, fx.reg, *fx.wb, 10, 10, 14, 14);
  auto *srcTile = map.getTile({12, 10, 7});
  srcTile->clearItems();
  auto wallItem = makeOwned(fx.reg, *fx.wb, 3006);
  wallItem->setType(&fx.wallBottomType);
  srcTile->addItemDirect(std::move(wallItem));
  srcTile->addItemDirect(makeOwned(fx.reg, *fx.deco, 3506));
  map.getOrCreateTile({12, 9, 7})->addItemDirect(std::make_unique<Item>(999));

  const auto stackPlan =
      Services::Map::planWallPushPull(map, fx.reg, {12, 10, 7}, {12, 9, 7});
  HistoryManager hist;
  require(stackPlan.valid &&
              Services::Map::applyWallPushPull(map, hist, stackPlan).applied,
          "Stack-order stretch must apply");
  const auto *dest = map.getTile({12, 9, 7});
  require(dest && dest->getItemCount() == 3 &&
              dest->getItem(0)->getServerId() == 3006 &&
              dest->getItem(1)->getServerId() == 3506 &&
              dest->getItem(2)->getServerId() == 999,
          "Moved AlwaysOnBottom wall + deco must precede furniture");

  ChunkedMap colMap;
  colMap.createNew(32, 32, 1098);
  for (int32_t x = 10; x <= 14; ++x) {
    colMap.getOrCreateTile({x, 10, 7})
        ->addItemDirect(makeOwned(fx.reg, *fx.wb, 3006));
    colMap.getOrCreateTile({x, 12, 7})
        ->addItemDirect(makeOwned(fx.reg, *fx.wb, 3006));
  }
  const auto colPlan =
      Services::Map::planWallPushPull(colMap, fx.reg, {12, 10, 7}, {12, 13, 7});
  require(colPlan.valid && colPlan.clamped && colPlan.delta == 1 &&
              Services::Map::applyWallPushPull(colMap, hist, colPlan).applied &&
              countWallsOfBrush(colMap.getTile({12, 12, 7}), *fx.wb, fx.reg) == 1,
          "Parallel wall collision must clamp at y=11 without stacking");
}

} // namespace

TME_TEST_MAIN(WallPushPullTests) {
  try {
    testAltClickDoorAndVariantCycle();
    testRubberBandBayAndInvertNotch();
    testFullSpanStretchTJunctionAndCancel();
    testStackOrderingAndParallelCollision();
    WallPushPullCornerCases::runAll();
    std::cout << "WallPushPullTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "WallPushPullTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
