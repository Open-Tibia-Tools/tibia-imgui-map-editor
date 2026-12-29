#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/WallPushPull.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/WallPushPullPreviewProvider.h"
#include "Tests/TestBrushModeHelper.h"
#include "Tests/WallUxTestHelpers.h"
#include <cstdint>
#include <memory>

namespace WallPushPullCornerCases {

inline void testDiagonalWideningAndCornerStretch() {
  using namespace WallUxTests;

  BrushRegistry reg;
  auto wbPtr = makeFullWall("pp_corner_wall", 3000, reg);
  auto *wb = wbPtr.get();
  reg.addBrush(std::move(wbPtr));

  ItemType groundType;
  groundType.group = ItemGroup::Ground;

  HistoryManager hist;
  Services::BrushSettingsService settings;
  settings.setBrushSizeAxes(1, 1);

  ChunkedMap diagE;
  ChunkedMap diagW;
  diagE.createNew(40, 40, 1098);
  diagW.createNew(40, 40, 1098);
  buildRoom(diagE, reg, *wb, 10, 10, 18, 14);
  buildRoom(diagW, reg, *wb, 10, 10, 18, 14);
  const auto wideE =
      Services::Map::planWallPushPull(diagE, reg, {14, 10, 7}, {16, 7, 7});
  require(wideE.valid && wideE.innerWidth == 3 && wideE.deltaX == 2 &&
              wideE.deltaY == -3 &&
              Services::Map::applyWallPushPull(diagE, hist, wideE).applied &&
              hasAnyWallOfBrush(diagE.getTile({13, 7, 7}), *wb, reg) &&
              hasAnyWallOfBrush(diagE.getTile({17, 7, 7}), *wb, reg) &&
              !hasAnyWallOfBrush(diagE.getTile({14, 10, 7}), *wb, reg) &&
              !hasAnyWallOfBrush(diagE.getTile({16, 10, 7}), *wb, reg),
          "Diagonal widened bay East must move [14..16] with flanks x=13/17");
  const auto wideW =
      Services::Map::planWallPushPull(diagW, reg, {14, 10, 7}, {12, 7, 7});
  require(wideW.valid && wideW.innerWidth == 3 && wideW.deltaX == -2 &&
              wideW.deltaY == -3 &&
              Services::Map::applyWallPushPull(diagW, hist, wideW).applied &&
              hasAnyWallOfBrush(diagW.getTile({11, 7, 7}), *wb, reg) &&
              hasAnyWallOfBrush(diagW.getTile({15, 7, 7}), *wb, reg) &&
              !hasAnyWallOfBrush(diagW.getTile({12, 10, 7}), *wb, reg) &&
              !hasAnyWallOfBrush(diagW.getTile({14, 10, 7}), *wb, reg),
          "Diagonal widened bay West must move [12..14] with flanks x=11/15");

  ChunkedMap crossMap;
  crossMap.createNew(40, 40, 1098);
  buildRoom(crossMap, reg, *wb, 10, 10, 18, 14);
  const auto crossW =
      Services::Map::planWallPushPull(crossMap, reg, {12, 10, 7}, {9, 7, 7});
  require(crossW.valid && crossW.innerWidth == 2 && crossW.deltaX == -1 &&
              crossW.deltaY == -3 &&
              containsPos(crossW.placedPositions, {11, 7, 7}) &&
              !containsPos(crossW.removedPositions, {13, 10, 7}),
          "Corner-crossing drag West must clamp to [11..12]");

  ChunkedMap cMap;
  cMap.createNew(40, 40, 1098);
  buildRoom(cMap, reg, *wb, 10, 10, 14, 14);
  cMap.getOrCreateTile({13, 12, 7})->emplaceGround(100, &groundType);
  cMap.getTile({12, 10, 7})->clearItems();
  cMap.getTile({12, 10, 7})->addItemDirect(makeOwned(reg, *wb, 3050));
  cMap.getTile({14, 12, 7})->clearItems();
  cMap.getTile({14, 12, 7})->addItemDirect(makeOwned(reg, *wb, 3053));

  BrushController ctrl;
  ctrl.initialize(&cMap, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ::TestHarness::setTestBrush(ctrl, wb);
  ctrl.beginStroke(Modifiers::Alt, false);
  ctrl.continueStroke({14, 10, 7});
  ctrl.continueStroke({17, 7, 7});
  const auto cornerBadge = ctrl.getActiveCursorBadge();
  require(cornerBadge.has_value() &&
              cornerBadge->text == "Wall Stretch: 3E 3N (corner)",
          "Corner badge must read 'Wall Stretch: 3E 3N (corner)'");
  require(ctrl.endStroke(false) && hasId(cMap.getTile({12, 7, 7}), 3050) &&
              hasId(cMap.getTile({17, 12, 7}), 3053) &&
              hasAnyWallOfBrush(cMap.getTile({17, 7, 7}), *wb, reg) &&
              hasAnyWallOfBrush(cMap.getTile({17, 14, 7}), *wb, reg),
          "2D corner stretch 5x5->8x8 must carry both doors");
  require(!hist.undo(&cMap).empty() && hasId(cMap.getTile({12, 10, 7}), 3050) &&
              hasId(cMap.getTile({14, 12, 7}), 3053) &&
              !cMap.getTile({17, 7, 7}),
          "2D corner stretch undo must restore 5x5 room atomically");

  const auto shrink =
      Services::Map::planWallPushPull(cMap, reg, {14, 10, 7}, {12, 12, 7});
  require(shrink.valid && shrink.is2DCorner && shrink.deltaX == -2 &&
              shrink.deltaY == 2 &&
              !containsPos(shrink.placedPositions, {13, 12, 7}) &&
              !containsPos(shrink.removedPositions, {13, 12, 7}) &&
              containsPos(shrink.removedPositions, {14, 10, 7}) &&
              containsPos(shrink.removedPositions, {14, 12, 7}) &&
              containsPos(shrink.placedPositions, {12, 12, 7}),
          "Shrink must not touch interior tile (13,12)");
  require(Services::Map::applyWallPushPull(cMap, hist, shrink).applied &&
              hasAnyWallOfBrush(cMap.getTile({12, 12, 7}), *wb, reg) &&
              !cMap.getTile({14, 10, 7}) && !cMap.getTile({14, 12, 7}) &&
              cMap.getTile({13, 12, 7}) &&
              cMap.getTile({13, 12, 7})->hasGround(),
          "2D corner shrink 5x5->3x3 must keep interior ground");
  require(!hist.undo(&cMap).empty() &&
              hasId(cMap.getTile({12, 10, 7}), 3050) &&
              hasId(cMap.getTile({14, 12, 7}), 3053) &&
              hasAnyWallOfBrush(cMap.getTile({14, 10, 7}), *wb, reg) &&
              !hasAnyWallOfBrush(cMap.getTile({12, 12, 7}), *wb, reg),
          "2D corner shrink undo must restore original 5x5 room");
}

inline void testFreestandingBendsAndPoleRoom() {
  using namespace WallUxTests;

  BrushRegistry reg;
  auto wbPtr = makeFullWall("pp_bend_wall", 3000, reg);
  auto *wb = wbPtr.get();
  reg.addBrush(std::move(wbPtr));

  ItemType groundType;
  groundType.group = ItemGroup::Ground;
  HistoryManager hist;

  ChunkedMap fMap;
  ChunkedMap vfMap;
  ChunkedMap sMap;
  fMap.createNew(40, 40, 1098);
  for (int32_t x = 10; x <= 14; ++x) {
    fMap.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *wb, 3006));
  }
  const auto bend =
      Services::Map::planWallPushPull(fMap, reg, {14, 10, 7}, {17, 7, 7});
  require(bend.valid && bend.deltaX == 3 && bend.deltaY == -3 &&
              Services::Map::applyWallPushPull(fMap, hist, bend).applied &&
              hasAnyWallOfBrush(fMap.getTile({17, 10, 7}), *wb, reg) &&
              hasAnyWallOfBrush(fMap.getTile({17, 7, 7}), *wb, reg),
          "Freestanding horizontal endpoint drag must lengthen and bend");

  vfMap.createNew(40, 40, 1098);
  for (int32_t y = 10; y <= 14; ++y) {
    vfMap.getOrCreateTile({10, y, 7})->addItemDirect(makeOwned(reg, *wb, 3000));
  }
  vfMap.getOrCreateTile({13, 16, 7})->emplaceGround(100, &groundType);
  vfMap.getOrCreateTile({13, 16, 7})->addItemDirect(
      std::make_unique<Item>(999));
  vfMap.getOrCreateTile({14, 16, 7})->emplaceGround(100, &groundType);
  const auto vBend =
      Services::Map::planWallPushPull(vfMap, reg, {10, 14, 7}, {14, 16, 7});
  require(vBend.valid && vBend.deltaX == 4 && vBend.deltaY == 2 &&
              Services::Map::applyWallPushPull(vfMap, hist, vBend).applied &&
              hasAnyWallOfBrush(vfMap.getTile({10, 16, 7}), *wb, reg) &&
              hasAnyWallOfBrush(vfMap.getTile({14, 16, 7}), *wb, reg) &&
              vfMap.getTile({13, 16, 7})->hasGround() &&
              hasId(vfMap.getTile({13, 16, 7}), 999) &&
              vfMap.getTile({14, 16, 7})->hasGround(),
          "Vertical freestanding bend must preserve ground and items");

  sMap.createNew(40, 40, 1098);
  for (int32_t x = 10; x <= 14; ++x) {
    sMap.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *wb, 3006));
  }
  const auto shortenBend =
      Services::Map::planWallPushPull(sMap, reg, {14, 10, 7}, {12, 7, 7});
  require(shortenBend.valid && shortenBend.deltaX == -2 &&
              shortenBend.deltaY == -3 &&
              Services::Map::applyWallPushPull(sMap, hist, shortenBend).applied &&
              !sMap.getTile({13, 10, 7}) && !sMap.getTile({14, 10, 7}) &&
              hasAnyWallOfBrush(sMap.getTile({12, 10, 7}), *wb, reg) &&
              hasAnyWallOfBrush(sMap.getTile({12, 7, 7}), *wb, reg),
          "Freestanding endpoint shorten+bend must retract tail and bend");

  ChunkedMap pMap;
  pMap.createNew(40, 40, 1098);
  pMap.getOrCreateTile({10, 10, 7})->addItemDirect(makeOwned(reg, *wb, 3000));
  const auto rect =
      Services::Map::planWallPushPull(pMap, reg, {10, 10, 7}, {13, 12, 7});
  require(rect.valid && rect.deltaX == 3 && rect.deltaY == 2 &&
              Services::Map::applyWallPushPull(pMap, hist, rect).applied &&
              hasAnyWallOfBrush(pMap.getTile({13, 12, 7}), *wb, reg) &&
              hasAnyWallOfBrush(pMap.getTile({10, 12, 7}), *wb, reg) &&
              hasAnyWallOfBrush(pMap.getTile({13, 10, 7}), *wb, reg) &&
              !pMap.getTile({11, 11, 7}),
          "Isolated pole diagonal drag must pull a hollow 4x3 room");
}

inline void testMidStrokeBucketAndAltEmptyTileGuards() {
  using namespace WallUxTests;

  BrushRegistry reg;
  auto stonePtr = makeFullWall("rev_stone", 4000, reg);
  auto *stone = stonePtr.get();
  reg.addBrush(std::move(stonePtr));

  // Ctrl+D mid-stroke must be rejected without corrupting stroke/undo.
  {
    ChunkedMap map;
    map.createNew(32, 32, 1098);
    HistoryManager hist;
    Services::BrushSettingsService settings;
    Services::Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, stone);

    ctrl.beginStroke();
    ctrl.continueStroke({10, 10, 7});
    require(!mode.toggleBucketMode() && !ctrl.isBucketMode(),
            "Ctrl+D mid-stroke must be rejected while strokeActive_");
    require(ctrl.endStroke() &&
                hasAnyWallOfBrush(map.getTile({10, 10, 7}), *stone, reg) &&
                hist.canUndo() && !hist.undo(&map).empty() &&
                !map.getTile({10, 10, 7}),
            "Active stroke commit and undo must survive rejected Ctrl+D");
  }

  // Alt+Click (Size=1,3) matches preview/commit/applyBrush; empty Alt+Drag places nothing.
  for (int sz : {1, 3}) {
    ChunkedMap map;
    map.createNew(32, 32, 1098);
    HistoryManager hist;
    Services::BrushSettingsService settings;
    settings.setBrushSizeAxes(sz, sz);
    Services::Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    ::TestHarness::setTestBrush(ctrl, stone);

    Services::Preview::AutoborderBrushPreviewProvider pv(stone, &settings, &map,
                                                         &reg, nullptr);
    pv.updateModifiers(Modifiers::Alt);
    pv.updateCursorPosition({12, 12, 7});
    pv.prepare();
    require(pv.getTiles().size() == 1 &&
                pv.getTiles()[0].relativePosition == Position{0, 0, 0},
            "Wall Alt preview on empty tile must show 1 tile regardless of size");

    ctrl.beginStroke(Modifiers::Alt, false);
    ctrl.continueStroke({12, 12, 7});
    require(ctrl.endStroke(false) &&
                hasAnyWallOfBrush(map.getTile({12, 12, 7}), *stone, reg) &&
                !map.getTile({13, 12, 7}),
            "Alt+Click on empty tile must place exactly 1 wall");

    ctrl.applyBrush({25, 25, 7}, Modifiers::Alt);
    require(hasAnyWallOfBrush(map.getTile({25, 25, 7}), *stone, reg) &&
                !map.getTile({26, 25, 7}) && !map.getTile({24, 25, 7}),
            "applyBrush with Alt must place 1 wall even when Size > 1");

    const uint32_t revBefore = map.getRevision();
    ctrl.beginStroke(Modifiers::Alt, false);
    ctrl.continueStroke({20, 20, 7});
    ctrl.continueStroke({23, 20, 7});
    require(!ctrl.endStroke(false) && !map.getTile({20, 20, 7}) &&
                map.getRevision() == revBefore,
            "Alt+Drag starting on empty tile must not place walls");
  }
}

inline void testCornerShrinkLStubAndNonFriendCollisions() {
  using namespace WallUxTests;

  BrushRegistry reg;
  auto stonePtr = makeFullWall("rev_stone_c", 4000, reg);
  auto brickPtr = makeFullWall("rev_brick_c", 4200, reg);
  auto *stone = stonePtr.get();
  auto *brick = brickPtr.get();
  reg.addBrush(std::move(stonePtr));
  reg.addBrush(std::move(brickPtr));

  HistoryManager hist;
  ChunkedMap rMap;
  rMap.createNew(32, 32, 1098);
  buildRoom(rMap, reg, *stone, 10, 10, 14, 14);
  const auto s32 =
      Services::Map::planWallPushPull(rMap, reg, {14, 10, 7}, {12, 13, 7});
  require(s32.valid && s32.deltaY == 3 && s32.deltaX == -2 &&
              Services::Map::applyWallPushPull(rMap, hist, s32).applied &&
              hasAnyWallOfBrush(rMap.getTile({12, 13, 7}), *stone, reg) &&
              !rMap.getTile({14, 13, 7}) && !rMap.getTile({14, 14, 7}),
          "Case 1 shrink 5x5->3x2 must shrink X cleanly");
  require(!hist.undo(&rMap).empty(), "3x2 shrink undo failed");

  const auto s22 =
      Services::Map::planWallPushPull(rMap, reg, {14, 10, 7}, {10, 14, 7});
  require(s22.valid && s22.clamped && s22.deltaY == 3 && s22.deltaX == -3 &&
              Services::Map::applyWallPushPull(rMap, hist, s22).applied &&
              hasAnyWallOfBrush(rMap.getTile({10, 13, 7}), *stone, reg) &&
              hasAnyWallOfBrush(rMap.getTile({11, 13, 7}), *stone, reg) &&
              hasAnyWallOfBrush(rMap.getTile({10, 14, 7}), *stone, reg) &&
              hasAnyWallOfBrush(rMap.getTile({11, 14, 7}), *stone, reg) &&
              !rMap.getTile({12, 13, 7}) && !rMap.getTile({14, 14, 7}),
          "Case 1 shrink 5x5->2x2 must clamp cleanly at 2x2");

  ChunkedMap lMap;
  lMap.createNew(32, 32, 1098);
  lMap.getOrCreateTile({14, 10, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
  lMap.getOrCreateTile({15, 10, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
  lMap.getOrCreateTile({14, 11, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
  const auto lInward =
      Services::Map::planWallPushPull(lMap, reg, {14, 10, 7}, {16, 12, 7});
  require(lInward.valid && lInward.clamped && lInward.deltaX == 0 &&
              lInward.deltaY == 0,
          "2x2 L-stub inward drag must clamp at minimum 2x2 size");
  const auto lOut =
      Services::Map::planWallPushPull(lMap, reg, {14, 10, 7}, {12, 8, 7});
  require(lOut.valid && lOut.deltaX == -2 && lOut.deltaY == -2 &&
              Services::Map::applyWallPushPull(lMap, hist, lOut).applied &&
              hasAnyWallOfBrush(lMap.getTile({12, 8, 7}), *stone, reg) &&
              hasAnyWallOfBrush(lMap.getTile({15, 8, 7}), *stone, reg) &&
              hasAnyWallOfBrush(lMap.getTile({12, 11, 7}), *stone, reg),
          "2x2 L-stub outward NW drag must expand cleanly");

  ChunkedMap l4Map;
  l4Map.createNew(32, 32, 1098);
  for (int32_t x = 14; x <= 17; ++x) {
    l4Map.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
  }
  for (int32_t y = 11; y <= 13; ++y) {
    l4Map.getOrCreateTile({14, y, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
  }
  const auto l4In =
      Services::Map::planWallPushPull(l4Map, reg, {14, 10, 7}, {16, 12, 7});
  require(l4In.valid && l4In.deltaX == 2 && l4In.deltaY == 2 &&
              Services::Map::applyWallPushPull(l4Map, hist, l4In).applied &&
              hasAnyWallOfBrush(l4Map.getTile({16, 12, 7}), *stone, reg) &&
              hasAnyWallOfBrush(l4Map.getTile({17, 12, 7}), *stone, reg) &&
              hasAnyWallOfBrush(l4Map.getTile({17, 10, 7}), *stone, reg) &&
              hasAnyWallOfBrush(l4Map.getTile({15, 13, 7}), *stone, reg) &&
              hasAnyWallOfBrush(l4Map.getTile({16, 13, 7}), *stone, reg) &&
              !l4Map.getTile({14, 10, 7}),
          "4x4 L-corner inward SE drag must retract cleanly");
  require(!hist.undo(&l4Map).empty() &&
              hasAnyWallOfBrush(l4Map.getTile({14, 10, 7}), *stone, reg),
          "4x4 L-corner undo failed");

  ChunkedMap nfMap;
  nfMap.createNew(32, 32, 1098);
  for (int32_t x = 10; x <= 14; ++x) {
    nfMap.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *stone, 4006));
    nfMap.getOrCreateTile({x, 12, 7})->addItemDirect(makeOwned(reg, *brick, 4206));
  }
  const auto nf4 =
      Services::Map::planWallPushPull(nfMap, reg, {12, 10, 7}, {12, 13, 7});
  require(nf4.valid && nf4.clamped && nf4.delta == 1,
          "Non-friend brick wall must clamp Case 4 stone wall stretch");
  const auto nf2 =
      Services::Map::planWallPushPull(nfMap, reg, {14, 10, 7}, {14, 13, 7});
  require(nf2.valid && nf2.clamped && nf2.deltaY == 1,
          "Non-friend brick wall must clamp Case 2 freestanding bend");

  ChunkedMap flankMap;
  flankMap.createNew(32, 32, 1098);
  for (int32_t x = 10; x <= 14; ++x) {
    flankMap.getOrCreateTile({x, 10, 7})
        ->addItemDirect(makeOwned(reg, *stone, 4006));
  }
  flankMap.getOrCreateTile({11, 12, 7})
      ->addItemDirect(makeOwned(reg, *brick, 4206));
  const auto nfFlank =
      Services::Map::planWallPushPull(flankMap, reg, {12, 10, 7}, {12, 13, 7});
  require(nfFlank.valid && nfFlank.clamped && nfFlank.delta == 1 &&
              Services::Map::applyWallPushPull(flankMap, hist, nfFlank).applied &&
              countWallsOfBrush(flankMap.getTile({11, 12, 7}), *stone, reg) == 0 &&
              countWallsOfBrush(flankMap.getTile({11, 12, 7}), *brick, reg) == 1,
          "Non-friend wall at flank uLeft must clamp without stacking");

  ChunkedMap poleMap;
  poleMap.createNew(32, 32, 1098);
  poleMap.getOrCreateTile({10, 10, 7})
      ->addItemDirect(makeOwned(reg, *stone, 4000));
  poleMap.getOrCreateTile({13, 12, 7})
      ->addItemDirect(makeOwned(reg, *brick, 4200));
  const auto nfPole =
      Services::Map::planWallPushPull(poleMap, reg, {10, 10, 7}, {14, 13, 7});
  require(nfPole.valid && nfPole.clamped &&
              Services::Map::applyWallPushPull(poleMap, hist, nfPole).applied &&
              countWallsOfBrush(poleMap.getTile({13, 12, 7}), *stone, reg) == 0 &&
              countWallsOfBrush(poleMap.getTile({13, 12, 7}), *brick, reg) == 1,
          "Isolated pole must clamp before non-friend wall without stacking");
}

inline void testInitializeResetAndMidStretchSizeRefresh() {
  using namespace WallUxTests;

  BrushRegistry reg;
  auto stonePtr = makeFullWall("rev_stone_init", 4000, reg);
  auto *stone = stonePtr.get();
  reg.addBrush(std::move(stonePtr));

  ChunkedMap map1;
  ChunkedMap map2;
  map1.createNew(32, 32, 1098);
  map2.createNew(32, 32, 1098);
  buildRoom(map1, reg, *stone, 10, 10, 18, 14);
  HistoryManager hist;
  Services::BrushSettingsService settings;
  settings.setBrushSizeAxes(1, 1);
  Services::Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map1, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);
  ::TestHarness::setTestBrush(ctrl, stone);

  require(mode.toggleBucketMode() && ctrl.isBucketMode(),
          "Bucket mode should activate");
  ctrl.initialize(&map2, &hist, nullptr);
  require(!ctrl.isBucketMode(),
          "BrushController::initialize must clear bucket mode");

  ctrl.initialize(&map1, &hist, nullptr);
  ctrl.beginStroke(Modifiers::Alt, false);
  ctrl.continueStroke({14, 10, 7});
  ctrl.continueStroke({14, 7, 7});
  auto *pp = dynamic_cast<Services::Preview::WallPushPullPreviewProvider *>(
      preview.getProvider());
  require(pp != nullptr &&
              ctrl.getActiveCursorBadge()->text == "Wall Stretch: 3N (1w bay)",
          "Initial mid-stretch badge must show 1w bay");
  const size_t tiles1w = pp->getTiles().size();
  settings.setBrushSizeAxes(3, 3);
  require(ctrl.getActiveCursorBadge()->text == "Wall Stretch: 3N (3w bay)" &&
              pp->getTiles().size() > tiles1w,
          "Changing brush size mid-stretch must refresh badge and preview");
  require(ctrl.isWallPushPullActive(),
          "pushPullArmed must be active before initialize()");
  ctrl.initialize(&map2, &hist, nullptr);
  require(!ctrl.isWallPushPullActive(),
          "BrushController::initialize must clear pushPullArmed directly");
  ctrl.cancelStroke();
}

inline void runAll() {
  testDiagonalWideningAndCornerStretch();
  testFreestandingBendsAndPoleRoom();
  testMidStrokeBucketAndAltEmptyTileGuards();
  testCornerShrinkLStubAndNonFriendCollisions();
  testInitializeResetAndMidStretchSizeRefresh();
}

} // namespace WallPushPullCornerCases
