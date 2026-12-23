#pragma once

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
#include "Services/Map/WallMaterialSwap.h"
#include "Services/Map/WallPushPull.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/WallPushPullPreviewProvider.h"
#include "Services/Preview/WallSwapPreviewProvider.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace WallUxTests {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using MapEditor::Domain::History::HistoryManager;

inline void require(bool cond, std::string_view msg) {
  if (!cond) throw std::runtime_error(std::string(msg));
}

inline std::unique_ptr<Item> makeOwned(BrushRegistry &reg, const IBrush &b, uint16_t sid) {
  auto it = std::make_unique<Item>(sid);
  it->setOwnerBrushId(reg.getBrushId(&b));
  return it;
}

inline bool hasId(const Tile *t, uint16_t sid) {
  if (!t) return false;
  for (const auto &it : t->getItems()) if (it && it->getServerId() == sid) return true;
  return false;
}

inline const Item *findItemById(const Tile *t, uint16_t sid) {
  if (!t) return nullptr;
  for (const auto &it : t->getItems()) if (it && it->getServerId() == sid) return it.get();
  return nullptr;
}

inline bool containsPos(const std::vector<Position> &vec, const Position &p) {
  return std::find(vec.begin(), vec.end(), p) != vec.end();
}

inline DoorNode makeDoor(WallAlign align, DoorType type, uint32_t id, bool open, bool locked = false) {
  DoorNode d;
  d.alignment = align;
  d.type = type;
  d.items.push_back(id);
  d.isOpen = open;
  d.isLocked = locked;
  return d;
}

inline std::unique_ptr<WallBrush> makeFullWall(std::string name, uint16_t base, BrushRegistry &reg, bool withDoors = true) {
  auto wb = std::make_unique<WallBrush>(std::move(name), base, reg);
  for (size_t i = 0; i < WallBrush::kWallAlignCount; ++i) {
    const auto align = static_cast<WallAlign>(i);
    if (align == WallAlign::Untouchable) continue;
    wb->addWallItem(align, static_cast<uint16_t>(base + i), 10);
  }
  if (withDoors) {
    const uint16_t db = static_cast<uint16_t>(base + 50);
    wb->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Normal, db + 0, false, false));
    wb->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Normal, db + 1, true, false));
    wb->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Normal, db + 2, false, true));
    wb->addDoorItem(WallAlign::Vertical, makeDoor(WallAlign::Vertical, DoorType::Normal, db + 3, false, false));
    wb->addDoorItem(WallAlign::Vertical, makeDoor(WallAlign::Vertical, DoorType::Normal, db + 4, true, false));
    wb->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Window, db + 5, false, false));
    wb->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::HatchWindow, db + 6, false, false));
    wb->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Archway, db + 7, false, false));
    wb->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Archway, db + 8, false, false));
  }
  return wb;
}

inline void buildRoom(ChunkedMap &map, BrushRegistry &reg, const WallBrush &wb,
                      int32_t x0, int32_t y0, int32_t x1, int32_t y1, int16_t z = 7) {
  for (int32_t y = y0; y <= y1; ++y)
    for (int32_t x = x0; x <= x1; ++x)
      if (x == x0 || x == x1 || y == y0 || y == y1)
        map.getOrCreateTile({x, y, z})->addItemDirect(makeOwned(reg, wb, wb.getPreviewItemId()));
  for (int32_t y = y0; y <= y1; ++y)
    for (int32_t x = x0; x <= x1; ++x)
      if (x == x0 || x == x1 || y == y0 || y == y1) wb.rebuildTile(map, {x, y, z});
}

inline bool hasAnyWallOfBrush(const Tile *t, const WallBrush &wb, BrushRegistry &reg) {
  if (!t) return false;
  for (const auto &it : t->getItems()) if (it && WallBrush::resolveWallBrushForItem(*it, reg) == &wb) return true;
  return false;
}

inline size_t countWallsOfBrush(const Tile *t, const WallBrush &wb, BrushRegistry &reg) {
  if (!t) return 0;
  size_t n = 0;
  for (const auto &it : t->getItems()) if (it && WallBrush::resolveWallBrushForItem(*it, reg) == &wb) ++n;
  return n;
}

inline void testWallPushPullSuite() {
  BrushRegistry reg;
  auto wbPtr = makeFullWall("pp_wall", 3000, reg);
  wbPtr->addWallItem(WallAlign::Horizontal, 3099, 0);
  auto decoPtr = std::make_unique<WallDecorationBrush>("pp_deco", 3500, reg);
  decoPtr->addWallItem(WallAlign::Horizontal, 3506, 10);
  auto *wb = wbPtr.get();
  auto *deco = decoPtr.get();
  reg.addBrush(std::move(wbPtr));
  reg.addBrush(std::move(decoPtr));

  ItemType hangableType, groundType, wallBottomType;
  hangableType.flags = ItemFlag::IsHangable;
  groundType.group = ItemGroup::Ground;
  wallBottomType.flags = ItemFlag::AlwaysOnBottom;
  wallBottomType.always_on_top_order = 1;

  // 1) Alt+Click without drag preserves door toggle and chance=0 variant cycle.
  {
    ChunkedMap map;
    map.createNew(32, 32, 1098);
    HistoryManager hist;
    Services::BrushSettingsService settings;
    Services::Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr); ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings); ctrl.setPreviewService(&preview);
    ctrl.setBrush(wb);

    const Position pDoor{10, 10, 7}, pVar{12, 10, 7};
    map.getOrCreateTile(pDoor)->addItemDirect(makeOwned(reg, *wb, 3050));
    map.getOrCreateTile(pVar)->addItemDirect(makeOwned(reg, *wb, 3006));
    ctrl.beginStroke(Modifiers::Alt, false); ctrl.continueStroke(pDoor);
    require(ctrl.endStroke(Modifiers::Alt, false) && hasId(map.getTile(pDoor), 3051),
            "Alt+Click without drag must toggle door 3050->3051");
    ctrl.beginStroke(Modifiers::Alt, false); ctrl.continueStroke(pVar);
    require(ctrl.endStroke(Modifiers::Alt, false) && hasId(map.getTile(pVar), 3099),
            "Alt+Click without drag must cycle chance=0 variant");
  }

  // 2) Option B rubber-band bay (Size=1) on 9-tile room wall + invert notch + preset 3w bay.
  {
    ChunkedMap map;
    map.createNew(40, 40, 1098);
    buildRoom(map, reg, *wb, 10, 10, 18, 14);
    auto *doorTile = map.getTile({14, 10, 7});
    doorTile->clearItems();
    auto door = makeOwned(reg, *wb, 3050);
    door->setDoorId(1); door->setActionId(501); door->setUniqueId(601);
    doorTile->addItemDirect(std::move(door));
    doorTile->addItemDirect(makeOwned(reg, *deco, 3506));
    auto torch = std::make_unique<Item>(777);
    torch->setType(&hangableType);
    doorTile->addItemDirect(std::move(torch));
    doorTile->emplaceGround(100, &groundType);
    doorTile->addItemDirect(std::make_unique<Item>(999));

    HistoryManager hist;
    Services::BrushSettingsService settings;
    settings.setBrushSizeAxes(1, 1);
    Services::Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr); ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings); ctrl.setPreviewService(&preview);
    ctrl.setBrush(wb);

    ctrl.beginStroke(Modifiers::Alt, false);
    ctrl.continueStroke({14, 10, 7});
    ctrl.continueStroke({14, 7, 7});
    const auto badge = ctrl.getActiveCursorBadge();
    require(badge.has_value() && badge->text == "Wall Stretch: 3N (1w bay)",
            "Rubber bay badge must read 'Wall Stretch: 3N (1w bay)'");
    auto *ppPreview = dynamic_cast<Services::Preview::WallPushPullPreviewProvider *>(preview.getProvider());
    require(ppPreview && !ppPreview->getTiles().empty() && ppPreview->getTiles().front().replace_map_hooks,
            "Wall stretch preview must be active with replace_map_hooks");
    require(ctrl.endStroke(Modifiers::Alt, false), "Rubber bay outward commit must succeed");

    const auto *dest = map.getTile({14, 7, 7});
    const auto *movedDoor = findItemById(dest, 3050);
    require(movedDoor && movedDoor->getDoorId() == 1 && movedDoor->getActionId() == 501 &&
                movedDoor->getUniqueId() == 601 && hasId(dest, 3506) && hasId(dest, 777),
            "Rubber bay must carry door metadata, deco, and hangable");
    require(map.getTile({14, 10, 7})->hasGround() && hasId(map.getTile({14, 10, 7}), 999) &&
                !hasAnyWallOfBrush(map.getTile({14, 10, 7}), *wb, reg),
            "Rubber bay must leave ground and furniture at origin");
    require(hasAnyWallOfBrush(map.getTile({13, 9, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({13, 7, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({15, 7, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({10, 10, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({18, 10, 7}), *wb, reg) &&
                !hasAnyWallOfBrush(map.getTile({12, 9, 7}), *wb, reg),
            "Rubber bay must build flank walls at x=13/15 and leave rest of room wall intact");

    const auto invertPlan = Services::Map::planWallPushPull(map, reg, {14, 7, 7}, {14, 12, 7});
    require(invertPlan.valid && invertPlan.delta == 5 &&
                Services::Map::applyWallPushPull(map, hist, invertPlan).applied &&
                !map.getTile({13, 7, 7}) && !map.getTile({13, 8, 7}) && !map.getTile({13, 9, 7}) &&
                hasAnyWallOfBrush(map.getTile({13, 10, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({13, 12, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({14, 12, 7}), *wb, reg),
            "Invert notch must retract North flanks and extrude South notch");
    require(!hist.undo(&map).empty() && hasAnyWallOfBrush(map.getTile({14, 7, 7}), *wb, reg) &&
                !map.getTile({13, 11, 7}) && !map.getTile({13, 12, 7}) && !map.getTile({14, 12, 7}),
            "Invert notch undo must remove South notch and restore North bay");
    require(!hist.undo(&map).empty() && hasId(map.getTile({14, 10, 7}), 3050) && !map.getTile({14, 7, 7}),
            "Rubber bay undo must restore flat wall");

    settings.setExactBrushSize(false);
    settings.setStandardSize(1);
    ctrl.beginStroke(Modifiers::Alt, false);
    ctrl.continueStroke({14, 10, 7});
    ctrl.continueStroke({14, 8, 7});
    const auto presetBadge = ctrl.getActiveCursorBadge();
    require(presetBadge.has_value() && presetBadge->text == "Wall Stretch: 2N (3w bay)",
            "Standard preset size=1 (effective span 3) must preview 'Wall Stretch: 2N (3w bay)'");
    require(ctrl.endStroke(Modifiers::Alt, false) &&
                hasAnyWallOfBrush(map.getTile({13, 8, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({14, 8, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({15, 8, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({12, 9, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({16, 9, 7}), *wb, reg),
            "Standard preset size=1 must stretch 3-tile inner bay with flanks at x=12/16");
  }

  // 3) Size=3 full 5x5 stretch, inward clamp, T-junction isolation, Esc, drag-back & clamped-to-0 badge.
  {
    ChunkedMap map;
    map.createNew(40, 40, 1098);
    buildRoom(map, reg, *wb, 10, 10, 14, 14);
    HistoryManager hist;
    const auto expandPlan = Services::Map::planWallPushPull(
        map, reg, {12, 10, 7}, {12, 8, 7}, Services::Map::WallPushAxis::None, true, 0, 3, 3);
    require(expandPlan.valid && expandPlan.innerWidth == 3 &&
                Services::Map::applyWallPushPull(map, hist, expandPlan).applied &&
                hasAnyWallOfBrush(map.getTile({10, 9, 7}), *wb, reg) &&
                hasAnyWallOfBrush(map.getTile({14, 9, 7}), *wb, reg),
            "Size=3 on 5x5 room must stretch full wall between corners");
    require(!hist.undo(&map).empty(), "Expand undo must succeed");

    const auto clampPlan = Services::Map::planWallPushPull(
        map, reg, {12, 10, 7}, {12, 18, 7}, Services::Map::WallPushAxis::None, true, 0, 3, 3);
    require(clampPlan.valid && clampPlan.clamped && clampPlan.delta == 3,
            "Pulling past South wall y=14 must clamp at y=13 (delta=3)");

    // span >= wallLen - 2: lateral delta must report 0 (not raw duRaw).
    const auto fullSpanDiag = Services::Map::planWallPushPull(
        map, reg, {12, 10, 7}, {18, 8, 7}, Services::Map::WallPushAxis::None, true, 0, 3, 3);
    require(fullSpanDiag.valid && fullSpanDiag.deltaX == 0 && fullSpanDiag.deltaY == -2,
            "Full-span wall stretch must not inflate lateral deltaX with raw cursor offset");

    ChunkedMap twoRoom;
    twoRoom.createNew(40, 40, 1098);
    buildRoom(twoRoom, reg, *wb, 10, 10, 20, 14);
    for (int32_t y = 11; y <= 13; ++y) {
      twoRoom.getOrCreateTile({15, y, 7})->addItemDirect(makeOwned(reg, *wb, 3000));
    }
    for (int32_t y = 10; y <= 14; ++y) wb->rebuildTile(twoRoom, {15, y, 7});
    const auto isoPlan = Services::Map::planWallPushPull(
        twoRoom, reg, {12, 10, 7}, {12, 8, 7}, Services::Map::WallPushAxis::None, true, 0, 5, 5);
    require(isoPlan.valid && isoPlan.innerWidth == 4 &&
                Services::Map::applyWallPushPull(twoRoom, hist, isoPlan).applied &&
                hasAnyWallOfBrush(twoRoom.getTile({10, 8, 7}), *wb, reg) &&
                hasAnyWallOfBrush(twoRoom.getTile({15, 8, 7}), *wb, reg) &&
                !hasAnyWallOfBrush(twoRoom.getTile({16, 8, 7}), *wb, reg) &&
                hasAnyWallOfBrush(twoRoom.getTile({16, 10, 7}), *wb, reg),
            "T-junction must isolate Room 1 stretch from Room 2");

    Services::BrushSettingsService settings;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr); ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings); ctrl.setBrush(wb);
    map.clearChanges();
    ctrl.beginStroke(Modifiers::Alt, false); ctrl.continueStroke({12, 10, 7}); ctrl.continueStroke({12, 8, 7});
    ctrl.cancelStroke();
    require(!map.hasChanges(), "Esc cancel must leave map clean");

    ctrl.beginStroke(Modifiers::Alt, false); ctrl.continueStroke({12, 10, 7});
    ctrl.continueStroke({12, 8, 7}); ctrl.continueStroke({12, 10, 7});
    const auto backBadge = ctrl.getActiveCursorBadge();
    require(backBadge.has_value() && backBadge->text == "Wall Stretch: 0 (no change)",
            "Drag back badge must show 'Wall Stretch: 0 (no change)'");
    require(!ctrl.endStroke(Modifiers::Alt, false) && !map.hasChanges(),
            "Drag back to origin must not mutate map");

    // Immediate collision clamp to 0 must display '0 (no change)' badge.
    ChunkedMap blkMap;
    blkMap.createNew(24, 24, 1098);
    for (int32_t x = 10; x <= 14; ++x) {
      blkMap.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *wb, 3006));
      blkMap.getOrCreateTile({x, 11, 7})->addItemDirect(makeOwned(reg, *wb, 3006));
    }
    ctrl.initialize(&blkMap, &hist, nullptr); ctrl.setBrush(wb); blkMap.clearChanges();
    ctrl.beginStroke(Modifiers::Alt, false); ctrl.continueStroke({12, 10, 7}); ctrl.continueStroke({12, 13, 7});
    const auto zeroBadge = ctrl.getActiveCursorBadge();
    require(zeroBadge.has_value() && zeroBadge->text == "Wall Stretch: 0 (no change)",
            "Clamped-to-0 collision badge must read 'Wall Stretch: 0 (no change)'");
    require(!ctrl.endStroke(Modifiers::Alt, false) && !blkMap.hasChanges(),
            "Clamped-to-0 stretch must not mutate map");
  }

  // 4) Stack ordering (AlwaysOnBottom wall before furniture) & parallel collision clamp.
  {
    ChunkedMap map;
    map.createNew(32, 32, 1098);
    buildRoom(map, reg, *wb, 10, 10, 14, 14);
    auto *srcTile = map.getTile({12, 10, 7});
    srcTile->clearItems();
    auto wallItem = makeOwned(reg, *wb, 3006);
    wallItem->setType(&wallBottomType);
    srcTile->addItemDirect(std::move(wallItem));
    srcTile->addItemDirect(makeOwned(reg, *deco, 3506));
    map.getOrCreateTile({12, 9, 7})->addItemDirect(std::make_unique<Item>(999));

    const auto stackPlan = Services::Map::planWallPushPull(map, reg, {12, 10, 7}, {12, 9, 7});
    HistoryManager hist;
    require(stackPlan.valid && Services::Map::applyWallPushPull(map, hist, stackPlan).applied,
            "Stack-order stretch must apply");
    const auto *dest = map.getTile({12, 9, 7});
    require(dest && dest->getItemCount() == 3 && dest->getItem(0)->getServerId() == 3006 &&
                dest->getItem(1)->getServerId() == 3506 && dest->getItem(2)->getServerId() == 999,
            "Moved AlwaysOnBottom wall + deco must insert before furniture in stack order");

    ChunkedMap colMap;
    colMap.createNew(32, 32, 1098);
    for (int32_t x = 10; x <= 14; ++x) {
      colMap.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *wb, 3006));
      colMap.getOrCreateTile({x, 12, 7})->addItemDirect(makeOwned(reg, *wb, 3006));
    }
    const auto colPlan = Services::Map::planWallPushPull(colMap, reg, {12, 10, 7}, {12, 13, 7});
    require(colPlan.valid && colPlan.clamped && colPlan.delta == 1 &&
                Services::Map::applyWallPushPull(colMap, hist, colPlan).applied &&
                countWallsOfBrush(colMap.getTile({12, 12, 7}), *wb, reg) == 1,
            "Parallel wall collision must clamp at y=11 without stacking duplicate walls");
  }

  // 5) Free 2D rubber stretch: diagonal widening, corner expand/shrink, bends & pole room.
  {
    HistoryManager hist;
    Services::BrushSettingsService settings;
    settings.setBrushSizeAxes(1, 1);

    // 5a) Apply both wideE and wideW + corner-crossing lateral widening (Gap #2/#3).
    ChunkedMap diagE, diagW;
    diagE.createNew(40, 40, 1098);
    diagW.createNew(40, 40, 1098);
    buildRoom(diagE, reg, *wb, 10, 10, 18, 14);
    buildRoom(diagW, reg, *wb, 10, 10, 18, 14);
    const auto wideE = Services::Map::planWallPushPull(diagE, reg, {14, 10, 7}, {16, 7, 7});
    require(wideE.valid && wideE.innerWidth == 3 && wideE.deltaX == 2 && wideE.deltaY == -3 &&
                Services::Map::applyWallPushPull(diagE, hist, wideE).applied &&
                hasAnyWallOfBrush(diagE.getTile({13, 7, 7}), *wb, reg) &&
                hasAnyWallOfBrush(diagE.getTile({17, 7, 7}), *wb, reg) &&
                !hasAnyWallOfBrush(diagE.getTile({14, 10, 7}), *wb, reg) &&
                !hasAnyWallOfBrush(diagE.getTile({16, 10, 7}), *wb, reg),
            "Diagonal widened bay East must move [14..16] with flanks x=13/17");
    const auto wideW = Services::Map::planWallPushPull(diagW, reg, {14, 10, 7}, {12, 7, 7});
    require(wideW.valid && wideW.innerWidth == 3 && wideW.deltaX == -2 && wideW.deltaY == -3 &&
                Services::Map::applyWallPushPull(diagW, hist, wideW).applied &&
                hasAnyWallOfBrush(diagW.getTile({11, 7, 7}), *wb, reg) &&
                hasAnyWallOfBrush(diagW.getTile({15, 7, 7}), *wb, reg) &&
                !hasAnyWallOfBrush(diagW.getTile({12, 10, 7}), *wb, reg) &&
                !hasAnyWallOfBrush(diagW.getTile({14, 10, 7}), *wb, reg),
            "Diagonal widened bay West must move [12..14] with flanks x=11/15");
    ChunkedMap crossMap;
    crossMap.createNew(40, 40, 1098);
    buildRoom(crossMap, reg, *wb, 10, 10, 18, 14);
    const auto crossW = Services::Map::planWallPushPull(crossMap, reg, {12, 10, 7}, {9, 7, 7});
    require(crossW.valid && crossW.innerWidth == 2 && crossW.deltaX == -1 && crossW.deltaY == -3 &&
                containsPos(crossW.placedPositions, {11, 7, 7}) &&
                !containsPos(crossW.removedPositions, {13, 10, 7}),
            "Corner-crossing drag West must clamp to [11..12] (deltaX=-1), never flip East");

    // 5b) 2D Corner Stretch: 5x5->8x8 with '(corner)' badge + Undo, and 5x5->3x3 shrink + Undo.
    ChunkedMap cMap;
    cMap.createNew(40, 40, 1098);
    buildRoom(cMap, reg, *wb, 10, 10, 14, 14);
    cMap.getOrCreateTile({13, 12, 7})->emplaceGround(100, &groundType);
    cMap.getTile({12, 10, 7})->clearItems();
    cMap.getTile({12, 10, 7})->addItemDirect(makeOwned(reg, *wb, 3050));
    cMap.getTile({14, 12, 7})->clearItems();
    cMap.getTile({14, 12, 7})->addItemDirect(makeOwned(reg, *wb, 3053));

    BrushController ctrl;
    ctrl.initialize(&cMap, &hist, nullptr); ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings); ctrl.setBrush(wb);
    ctrl.beginStroke(Modifiers::Alt, false); ctrl.continueStroke({14, 10, 7}); ctrl.continueStroke({17, 7, 7});
    const auto cornerBadge = ctrl.getActiveCursorBadge();
    require(cornerBadge.has_value() && cornerBadge->text == "Wall Stretch: 3E 3N (corner)",
            "Corner badge must read 'Wall Stretch: 3E 3N (corner)'");
    require(ctrl.endStroke(Modifiers::Alt, false) &&
                hasId(cMap.getTile({12, 7, 7}), 3050) &&
                hasId(cMap.getTile({17, 12, 7}), 3053) &&
                hasAnyWallOfBrush(cMap.getTile({17, 7, 7}), *wb, reg) &&
                hasAnyWallOfBrush(cMap.getTile({17, 14, 7}), *wb, reg),
            "2D corner stretch 5x5->8x8 must carry both doors and extend walls");
    require(!hist.undo(&cMap).empty() && hasId(cMap.getTile({12, 10, 7}), 3050) &&
                hasId(cMap.getTile({14, 12, 7}), 3053) && !cMap.getTile({17, 7, 7}),
            "2D corner stretch undo must restore 5x5 room atomically");

    const auto shrink = Services::Map::planWallPushPull(cMap, reg, {14, 10, 7}, {12, 12, 7});
    require(shrink.valid && shrink.is2DCorner && shrink.deltaX == -2 && shrink.deltaY == 2 &&
                !containsPos(shrink.placedPositions, {13, 12, 7}) &&
                !containsPos(shrink.removedPositions, {13, 12, 7}) &&
                containsPos(shrink.removedPositions, {14, 10, 7}) &&
                containsPos(shrink.removedPositions, {14, 12, 7}) &&
                containsPos(shrink.placedPositions, {12, 12, 7}),
            "Case 1 shrink must not wash untouched interior tile (13,12) as placed or removed");
    require(Services::Map::applyWallPushPull(cMap, hist, shrink).applied &&
                hasAnyWallOfBrush(cMap.getTile({12, 12, 7}), *wb, reg) &&
                !cMap.getTile({14, 10, 7}) && !cMap.getTile({14, 12, 7}) &&
                cMap.getTile({13, 12, 7}) && cMap.getTile({13, 12, 7})->hasGround(),
            "2D corner shrink 5x5->3x3 must retract both walls and keep interior ground");
    require(!hist.undo(&cMap).empty() && hasId(cMap.getTile({12, 10, 7}), 3050) &&
                hasId(cMap.getTile({14, 12, 7}), 3053) &&
                hasAnyWallOfBrush(cMap.getTile({14, 10, 7}), *wb, reg) &&
                !hasAnyWallOfBrush(cMap.getTile({12, 12, 7}), *wb, reg),
            "2D corner shrink undo must restore original 5x5 room");

    // 5c) Freestanding horizontal bend, vertical bend on populated ground (Gap #1), and shorten+bend.
    ChunkedMap fMap, vfMap, sMap;
    fMap.createNew(40, 40, 1098);
    for (int32_t x = 10; x <= 14; ++x) fMap.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *wb, 3006));
    const auto bend = Services::Map::planWallPushPull(fMap, reg, {14, 10, 7}, {17, 7, 7});
    require(bend.valid && bend.deltaX == 3 && bend.deltaY == -3 &&
                Services::Map::applyWallPushPull(fMap, hist, bend).applied &&
                hasAnyWallOfBrush(fMap.getTile({17, 10, 7}), *wb, reg) &&
                hasAnyWallOfBrush(fMap.getTile({17, 7, 7}), *wb, reg),
            "Freestanding horizontal endpoint drag must lengthen East and bend North");

    vfMap.createNew(40, 40, 1098);
    for (int32_t y = 10; y <= 14; ++y) vfMap.getOrCreateTile({10, y, 7})->addItemDirect(makeOwned(reg, *wb, 3000));
    vfMap.getOrCreateTile({13, 16, 7})->emplaceGround(100, &groundType);
    vfMap.getOrCreateTile({13, 16, 7})->addItemDirect(std::make_unique<Item>(999));
    vfMap.getOrCreateTile({14, 16, 7})->emplaceGround(100, &groundType);
    const auto vBend = Services::Map::planWallPushPull(vfMap, reg, {10, 14, 7}, {14, 16, 7});
    require(vBend.valid && vBend.deltaX == 4 && vBend.deltaY == 2 &&
                Services::Map::applyWallPushPull(vfMap, hist, vBend).applied &&
                hasAnyWallOfBrush(vfMap.getTile({10, 16, 7}), *wb, reg) &&
                hasAnyWallOfBrush(vfMap.getTile({14, 16, 7}), *wb, reg) &&
                vfMap.getTile({13, 16, 7})->hasGround() && hasId(vfMap.getTile({13, 16, 7}), 999) &&
                vfMap.getTile({14, 16, 7})->hasGround(),
            "Vertical freestanding bend must clone bent leg halo and preserve ground/items");

    sMap.createNew(40, 40, 1098);
    for (int32_t x = 10; x <= 14; ++x) sMap.getOrCreateTile({x, 10, 7})->addItemDirect(makeOwned(reg, *wb, 3006));
    const auto shortenBend = Services::Map::planWallPushPull(sMap, reg, {14, 10, 7}, {12, 7, 7});
    require(shortenBend.valid && shortenBend.deltaX == -2 && shortenBend.deltaY == -3 &&
                Services::Map::applyWallPushPull(sMap, hist, shortenBend).applied &&
                !sMap.getTile({13, 10, 7}) && !sMap.getTile({14, 10, 7}) &&
                hasAnyWallOfBrush(sMap.getTile({12, 10, 7}), *wb, reg) &&
                hasAnyWallOfBrush(sMap.getTile({12, 7, 7}), *wb, reg),
            "Freestanding endpoint shorten+bend must retract tail and bend North at x=12");

    // 5d) Isolated pole dragged diagonally creates a hollow 2D room rectangle.
    ChunkedMap pMap;
    pMap.createNew(40, 40, 1098);
    pMap.getOrCreateTile({10, 10, 7})->addItemDirect(makeOwned(reg, *wb, 3000));
    const auto rect = Services::Map::planWallPushPull(pMap, reg, {10, 10, 7}, {13, 12, 7});
    require(rect.valid && rect.deltaX == 3 && rect.deltaY == 2 &&
                Services::Map::applyWallPushPull(pMap, hist, rect).applied &&
                hasAnyWallOfBrush(pMap.getTile({13, 12, 7}), *wb, reg) &&
                hasAnyWallOfBrush(pMap.getTile({10, 12, 7}), *wb, reg) &&
                hasAnyWallOfBrush(pMap.getTile({13, 10, 7}), *wb, reg) &&
                !pMap.getTile({11, 11, 7}),
            "Isolated pole diagonal drag must pull a hollow 4x3 room");
  }
}

} // namespace WallUxTests
