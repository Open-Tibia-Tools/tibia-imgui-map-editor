#pragma once

#include "WallUxFeaturesTestsExtra.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"

namespace WallUxTests {

inline void testReviewRegressions() {
  BrushRegistry reg;
  auto stonePtr = makeFullWall("rev_stone", 4000, reg);
  auto brickPtr = makeFullWall("rev_brick", 4200, reg); // non-friend of rev_stone
  auto *stone = stonePtr.get();
  auto *brick = brickPtr.get();
  reg.addBrush(std::move(stonePtr));
  reg.addBrush(std::move(brickPtr));

  // P1 #2: Ctrl+D mid-stroke must be rejected without corrupting stroke/undo.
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
    ctrl.setBrush(stone);

    ctrl.beginStroke();
    ctrl.continueStroke({10, 10, 7});
    require(!ctrl.floodFillAt({10, 10, 7}) && !ctrl.isWallSwapPreviewActive(),
            "P1 #2: Ctrl+D mid-stroke must be rejected while strokeActive_");
    require(ctrl.endStroke() && hasAnyWallOfBrush(map.getTile({10, 10, 7}), *stone, reg) &&
                hist.canUndo() && !hist.undo(&map).empty() && !map.getTile({10, 10, 7}),
            "P1 #2: active stroke commit and undo must survive rejected Ctrl+D");
  }

  // P1 #4 & Auditor B #3: Alt+Click (Size=1,3) matches preview, commit, and applyBrush();
  // Alt+Drag starting on empty tile places nothing.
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
    ctrl.setBrush(stone);

    Services::Preview::AutoborderBrushPreviewProvider pv(stone, &settings, &map, &reg, nullptr);
    pv.updateModifiers(Modifiers::Alt);
    pv.updateCursorPosition({12, 12, 7});
    require(pv.getTiles().size() == 1 && pv.getTiles()[0].relativePosition == Position{0, 0, 0},
            "P1 #4: Wall Alt preview on empty tile must show 1 tile regardless of brush size");

    ctrl.beginStroke(Modifiers::Alt, false);
    ctrl.continueStroke({12, 12, 7});
    require(ctrl.endStroke(Modifiers::Alt, false) &&
                hasAnyWallOfBrush(map.getTile({12, 12, 7}), *stone, reg) && !map.getTile({13, 12, 7}),
            "P1 #4: Alt+Click on empty tile must place exactly 1 wall matching preview");

    ctrl.applyBrush({25, 25, 7}, Modifiers::Alt);
    require(hasAnyWallOfBrush(map.getTile({25, 25, 7}), *stone, reg) &&
                !map.getTile({26, 25, 7}) && !map.getTile({24, 25, 7}),
            "Auditor B #3: applyBrush with Alt must place 1 wall even when Size > 1");

    map.clearChanges();
    ctrl.beginStroke(Modifiers::Alt, false);
    ctrl.continueStroke({20, 20, 7});
    ctrl.continueStroke({23, 20, 7});
    require(!ctrl.endStroke(Modifiers::Alt, false) && !map.getTile({20, 20, 7}),
            "P1 #4: Alt+Drag starting on empty tile must not place walls");
  }

  // P1 #3 & Auditor B #1/#2: Case 1 shrink 5x5->3x2 / 2x2, L-stub/L-corner, and
  // non-friend collision on Case 4 inner/flanks, Case 2 bend, and Case 3 pole.
  {
    HistoryManager hist;
    ChunkedMap rMap;
    rMap.createNew(32, 32, 1098);
    buildRoom(rMap, reg, *stone, 10, 10, 14, 14);
    const auto s32 = Services::Map::planWallPushPull(rMap, reg, {14, 10, 7}, {12, 13, 7});
    require(s32.valid && s32.deltaY == 3 && s32.deltaX == -2 &&
                Services::Map::applyWallPushPull(rMap, hist, s32).applied &&
                hasAnyWallOfBrush(rMap.getTile({12, 13, 7}), *stone, reg) &&
                !rMap.getTile({14, 13, 7}) && !rMap.getTile({14, 14, 7}),
            "P1 #3: Case 1 shrink 5x5->3x2 must shrink X cleanly");
    require(!hist.undo(&rMap).empty(), "P1 #3: 3x2 shrink undo failed");

    const auto s22 = Services::Map::planWallPushPull(rMap, reg, {14, 10, 7}, {10, 14, 7});
    require(s22.valid && s22.clamped && s22.deltaY == 3 && s22.deltaX == -3 &&
                Services::Map::applyWallPushPull(rMap, hist, s22).applied &&
                hasAnyWallOfBrush(rMap.getTile({10, 13, 7}), *stone, reg) &&
                hasAnyWallOfBrush(rMap.getTile({11, 13, 7}), *stone, reg) &&
                hasAnyWallOfBrush(rMap.getTile({10, 14, 7}), *stone, reg) &&
                hasAnyWallOfBrush(rMap.getTile({11, 14, 7}), *stone, reg) &&
                !rMap.getTile({12, 13, 7}) && !rMap.getTile({14, 14, 7}),
            "P1 #3: Case 1 shrink 5x5->2x2 must clamp cleanly at 2x2");

    ChunkedMap lMap;
    lMap.createNew(32, 32, 1098);
    lMap.getOrCreateTile({14, 10, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
    lMap.getOrCreateTile({15, 10, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
    lMap.getOrCreateTile({14, 11, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
    const auto lInward = Services::Map::planWallPushPull(lMap, reg, {14, 10, 7}, {16, 12, 7});
    require(lInward.valid && lInward.clamped && lInward.deltaX == 0 && lInward.deltaY == 0,
            "P1 #3: 2x2 L-stub inward drag must clamp at minimum 2x2 size");
    const auto lOut = Services::Map::planWallPushPull(lMap, reg, {14, 10, 7}, {12, 8, 7});
    require(lOut.valid && lOut.deltaX == -2 && lOut.deltaY == -2 &&
                Services::Map::applyWallPushPull(lMap, hist, lOut).applied &&
                hasAnyWallOfBrush(lMap.getTile({12, 8, 7}), *stone, reg) &&
                hasAnyWallOfBrush(lMap.getTile({15, 8, 7}), *stone, reg) &&
                hasAnyWallOfBrush(lMap.getTile({12, 11, 7}), *stone, reg),
            "P1 #3: 2x2 L-stub outward NW drag must expand cleanly");

    ChunkedMap l4Map;
    l4Map.createNew(32, 32, 1098);
    for (int32_t x = 14; x <= 17; ++x) l4Map.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
    for (int32_t y = 11; y <= 13; ++y) l4Map.getOrCreateTile({14, y, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
    const auto l4In = Services::Map::planWallPushPull(l4Map, reg, {14, 10, 7}, {16, 12, 7});
    require(l4In.valid && l4In.deltaX == 2 && l4In.deltaY == 2 &&
                Services::Map::applyWallPushPull(l4Map, hist, l4In).applied &&
                hasAnyWallOfBrush(l4Map.getTile({16, 12, 7}), *stone, reg) &&
                hasAnyWallOfBrush(l4Map.getTile({17, 12, 7}), *stone, reg) &&
                hasAnyWallOfBrush(l4Map.getTile({17, 10, 7}), *stone, reg) &&
                hasAnyWallOfBrush(l4Map.getTile({15, 13, 7}), *stone, reg) &&
                hasAnyWallOfBrush(l4Map.getTile({16, 13, 7}), *stone, reg) &&
                !l4Map.getTile({14, 10, 7}),
            "P1 #3: 4x4 L-corner inward SE drag must retract cleanly");
    require(!hist.undo(&l4Map).empty() && hasAnyWallOfBrush(l4Map.getTile({14, 10, 7}), *stone, reg),
            "P1 #3: 4x4 L-corner undo failed");

    // Non-friend brick wall clamps Case 4 inner & flanks, Case 2 bend, and Case 3 pole.
    ChunkedMap nfMap;
    nfMap.createNew(32, 32, 1098);
    for (int32_t x = 10; x <= 14; ++x) {
      nfMap.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *stone, 4006));
      nfMap.getOrCreateTile({x, 12, 7})->addItemDirect(makeOwned(reg, *brick, 4206));
    }
    const auto nf4 = Services::Map::planWallPushPull(nfMap, reg, {12, 10, 7}, {12, 13, 7});
    require(nf4.valid && nf4.clamped && nf4.delta == 1,
            "P2 #11: non-friend brick wall must clamp Case 4 stone wall stretch");
    const auto nf2 = Services::Map::planWallPushPull(nfMap, reg, {14, 10, 7}, {14, 13, 7});
    require(nf2.valid && nf2.clamped && nf2.deltaY == 1,
            "P2 #11: non-friend brick wall must clamp Case 2 freestanding bend");

    ChunkedMap flankMap;
    flankMap.createNew(32, 32, 1098);
    for (int32_t x = 10; x <= 14; ++x) flankMap.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *stone, 4006));
    flankMap.getOrCreateTile({11, 12, 7})->addItemDirect(makeOwned(reg, *brick, 4206)); // uLeft flank only!
    const auto nfFlank = Services::Map::planWallPushPull(flankMap, reg, {12, 10, 7}, {12, 13, 7});
    require(nfFlank.valid && nfFlank.clamped && nfFlank.delta == 1 &&
                Services::Map::applyWallPushPull(flankMap, hist, nfFlank).applied &&
                countWallsOfBrush(flankMap.getTile({11, 12, 7}), *stone, reg) == 0 &&
                countWallsOfBrush(flankMap.getTile({11, 12, 7}), *brick, reg) == 1,
            "Auditor B #1: non-friend wall at flank uLeft must clamp without double-stacking");

    ChunkedMap poleMap;
    poleMap.createNew(32, 32, 1098);
    poleMap.getOrCreateTile({10, 10, 7})->addItemDirect(makeOwned(reg, *stone, 4000));
    poleMap.getOrCreateTile({13, 12, 7})->addItemDirect(makeOwned(reg, *brick, 4200));
    const auto nfPole = Services::Map::planWallPushPull(poleMap, reg, {10, 10, 7}, {14, 13, 7});
    require(nfPole.valid && nfPole.clamped &&
                Services::Map::applyWallPushPull(poleMap, hist, nfPole).applied &&
                countWallsOfBrush(poleMap.getTile({13, 12, 7}), *stone, reg) == 0 &&
                countWallsOfBrush(poleMap.getTile({13, 12, 7}), *brick, reg) == 1,
            "Auditor B #2: Case 3 isolated pole must clamp before non-friend wall without stacking");
  }

  // P2 #12, Auditor B #4 & P3: initialize() clears wallSwapActive AND pushPullArmed
  // while active; mid-stretch size change refreshes both badge and preview provider tiles.
  {
    ChunkedMap map1, map2;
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
    ctrl.setBrush(stone);

    require(ctrl.toggleWallSwapPreview({10, 10, 7}) && ctrl.isWallSwapPreviewActive(),
            "Wall swap preview should activate");
    ctrl.initialize(&map2, &hist, nullptr);
    require(!ctrl.isWallSwapPreviewActive(),
            "P2 #12: BrushController::initialize must clear wallSwapActive");

    ctrl.initialize(&map1, &hist, nullptr);
    ctrl.beginStroke(Modifiers::Alt, false);
    ctrl.continueStroke({14, 10, 7});
    ctrl.continueStroke({14, 7, 7});
    auto *pp = dynamic_cast<Services::Preview::WallPushPullPreviewProvider *>(preview.getProvider());
    require(pp != nullptr && ctrl.getActiveCursorBadge()->text == "Wall Stretch: 3N (1w bay)",
            "Initial mid-stretch badge must show 1w bay");
    const size_t tiles1w = pp->getTiles().size();
    settings.setBrushSizeAxes(3, 3);
    require(ctrl.getActiveCursorBadge()->text == "Wall Stretch: 3N (3w bay)" &&
                pp->getTiles().size() > tiles1w,
            "P3: changing brush size mid-stretch must refresh badge and preview tiles immediately");
    // Call initialize() BEFORE cancelStroke() so we actually test initialize() clearing pushPullArmed!
    require(ctrl.isWallPushPullActive(), "pushPullArmed must be active before initialize()");
    ctrl.initialize(&map2, &hist, nullptr);
    require(!ctrl.isWallPushPullActive(),
            "Auditor B #4: BrushController::initialize must clear pushPullArmed directly");
    ctrl.cancelStroke();
  }
}

} // namespace WallUxTests
