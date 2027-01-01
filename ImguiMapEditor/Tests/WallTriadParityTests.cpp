#include "Tests/TestEntry.h"
#include "Application/EditorSession.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushTileResolver.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Brushes/WallHollowStroke.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapInstance.h"
#include "Domain/PatternCalculator.h"
#include "Domain/Tile.h"
#include "Brushes/Xml/BrushXmlReader.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapEditingService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/DoorBrushPreviewProvider.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/Selection/SelectionService.h"
#include "Rendering/Tile/TileHookUtils.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "WallTriadParityMore.h"
#include "WallTriadParityAudit.h"

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using MapEditor::Domain::History::HistoryManager;
using WallTriadParity::hasId;
using WallTriadParity::makeDoor;
using WallTriadParity::makeFullWall;
using WallTriadParity::makeOwned;
using WallTriadParity::require;

void testP0RebuildPreservesAltAndRealignsDoors() {
  BrushRegistry reg;
  auto wbPtr = makeFullWall("test_wall", 1000, reg);
  wbPtr->addWallItem(WallAlign::Horizontal, 1099, 0); // chance=0 ALT variant
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Normal, 1101, false));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Normal, 1102, true));
  wbPtr->addDoorItem(WallAlign::Vertical,
                     makeDoor(WallAlign::Vertical, DoorType::Normal, 1103, false));
  wbPtr->addDoorItem(WallAlign::Vertical,
                     makeDoor(WallAlign::Vertical, DoorType::Normal, 1104, true));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Archway, 1207, false));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Archway, 1208, false));
  auto *wb = wbPtr.get();
  reg.addBrush(std::move(wbPtr));

  ChunkedMap map;
  map.createNew(32, 32, 1098);

  const Position p1{10, 10, 7};
  map.getOrCreateTile({9, 10, 7})->addItemDirect(makeOwned(reg, *wb, 1000));
  map.getOrCreateTile(p1)->addItemDirect(makeOwned(reg, *wb, 1099));
  map.getOrCreateTile({11, 10, 7})->addItemDirect(makeOwned(reg, *wb, 1000));
  wb->rebuildTile(map, p1);
  require(hasId(map.getTile(p1), 1099),
          "P0-1: ALT chance=0 wall variant must survive aligned rebuildTile");

  const Position pDoor{20, 20, 7};
  map.getOrCreateTile(pDoor)->addItemDirect(makeOwned(reg, *wb, 1101));
  map.getOrCreateTile({20, 19, 7})->addItemDirect(makeOwned(reg, *wb, 1000));
  map.getOrCreateTile({20, 21, 7})->addItemDirect(makeOwned(reg, *wb, 1000));
  wb->rebuildTile(map, pDoor);
  require(hasId(map.getTile(pDoor), 1103),
          "P0-2: Horizontal door must rotate to vertical (1103) on rebuildTile");

  const Position pArch{25, 20, 7};
  map.getOrCreateTile(pArch)->addItemDirect(makeOwned(reg, *wb, 1208));
  map.getOrCreateTile({25, 19, 7})->addItemDirect(makeOwned(reg, *wb, 1000));
  map.getOrCreateTile({25, 21, 7})->addItemDirect(makeOwned(reg, *wb, 1000));
  wb->rebuildTile(map, pArch);
  require(hasId(map.getTile(pArch), 1208),
          "P0-2: 2nd archway pillar (1208) must not be clobbered to 1207");
}

void testP0InGameDoorToggleMapping() {
  BrushRegistry reg;
  auto wbPtr = makeFullWall("brick_synth", 5000, reg);
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Normal, 5098, false, true));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Normal, 5099, false, false));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Normal, 5100, true, false));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Archway, 1207, false, false));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Archway, 1208, false, false));
  auto *wb = wbPtr.get();
  reg.addBrush(std::move(wbPtr));

  Services::ClientDataService cds;
  wb->forEachDoorTogglePair([&](uint16_t fromId, uint16_t toId) {
    cds.registerDoorToggleMapping(fromId, toId);
  });

  require(cds.resolveToggledDoorId(5100) == 5099,
          "P0-3: open normal door 5100 must close to UNLOCKED 5099, not locked 5098");
  require(cds.resolveToggledDoorId(5099) == 5100,
          "P0-3: unlocked closed door 5099 must open to 5100");
  require(cds.resolveToggledDoorId(5098) == 5100,
          "P0-3: locked closed door 5098 must open to 5100");
  require(cds.resolveToggledDoorId(1207) == 0 && cds.resolveToggledDoorId(1208) == 0,
          "P0-3: closed archway pillars must NOT register as toggle pairs");
}

void testP0DoorResolveAndWallDecoPickSplit() {
  BrushRegistry reg;
  auto wbPtr = makeFullWall("stone_synth", 2000, reg);
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Quest, 2100, false));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Quest, 2101, true));
  auto *wb = wbPtr.get();
  reg.addBrush(std::move(wbPtr));

  auto decoPtr = std::make_unique<WallDecorationBrush>("moss_synth", 2200, reg);
  decoPtr->addWallItem(WallAlign::Horizontal, 2200, 10);
  decoPtr->addDoorItem(WallAlign::Horizontal,
                       makeDoor(WallAlign::Horizontal, DoorType::Normal, 2210, false));
  auto *deco = decoPtr.get();
  reg.addBrush(std::move(decoPtr));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  const Position p{5, 5, 7};
  auto *tile = map.getOrCreateTile(p);
  tile->addItemDirect(makeOwned(reg, *wb, 2100));
  tile->addItemDirect(makeOwned(reg, *deco, 2210));
  auto chair = std::make_unique<Item>(9001);
  auto *chairPtr = chair.get();
  tile->addItemDirect(std::move(chair));

  const auto chairRes = resolveDoorTarget(tile, &reg, chairPtr);
  require(!chairRes.wallBrush && !chairRes.item,
          "P0-4: resolveDoorTarget with non-door preferredItem must return empty");

  const auto tileRes = resolveDoorTarget(tile, &reg, nullptr);
  require(tileRes.wallBrush == wb && tileRes.item && tileRes.item->getServerId() == 2100,
          "P0-4: resolveDoorTarget must skip WallDecoration and return base door");

  require(BrushTileResolver::getDoorTypeForTile(*tile, &reg) == DoorType::Quest,
          "P1-13: getDoorTypeForTile must return Quest, not WallDecoration's Normal");

  BrushController ctrl;
  HistoryManager hist;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  const auto pickWall = ctrl.resolveBrushFromTile(*tile, BrushPickMode::Wall);
  const auto pickDeco =
      ctrl.resolveBrushFromTile(*tile, BrushPickMode::WallDecoration);
  require(pickWall && pickWall->brush == wb,
          "BrushPickMode::Wall must pick base WallBrush, not WallDecoration");
  require(pickDeco && pickDeco->brush == deco,
          "BrushPickMode::WallDecoration must pick WallDecorationBrush");
}

void testHollowUnionDrag() {
  std::vector<Position> sq;
  for (int y = 0; y < 5; ++y)
    for (int x = 0; x < 5; ++x) sq.push_back({x, y, 7});
  const auto sqBound = computeOuterBoundary8(sq);
  require(sqBound.size() == 16, "5x5 square outer boundary must be 16 tiles");

  std::vector<Position> u = sq;
  for (int y = 2; y < 7; ++y)
    for (int x = 2; x < 7; ++x) u.push_back({x, y, 7});
  const auto uBound = computeOuterBoundary8(u);
  auto inBound = [&](int x, int y) {
    return std::find(uBound.begin(), uBound.end(), Position{x, y, 7}) != uBound.end();
  };
  require(!inBound(2, 2) && !inBound(3, 3) && !inBound(4, 4),
          "Hollow union interior tiles must be excluded");
  require(inBound(4, 2) && inBound(2, 4),
          "Hollow union concave notch tiles must remain in outer boundary");

  BrushRegistry reg;
  auto wbPtr = makeFullWall("hollow_wall", 3000, reg);
  auto *wb = wbPtr.get();
  reg.addBrush(std::move(wbPtr));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  map.getOrCreateTile({11, 11, 7})->setGround(std::make_unique<Item>(100));
  map.getOrCreateTile({12, 11, 7})->setGround(std::make_unique<Item>(100));

  HistoryManager hist;
  Services::BrushSettingsService settings;
  settings.setStandardSize(2);
  settings.setBrushShape(Services::BrushShape::Square);
  settings.setAutoBorder(true);

  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ::TestHarness::setTestBrush(ctrl, wb);

  ctrl.beginStroke(0, false);
  ctrl.continueStroke({10, 10, 7});
  ctrl.continueStroke({12, 12, 7});
  require(ctrl.endStroke(), "Hollow union drag must commit");

  auto hasWall = [&](int x, int y) {
    const Tile *t = map.getTile({x, y, 7});
    if (!t) return false;
    for (const auto &it : t->getItems())
      if (wb->ownsItem(it.get())) return true;
    return false;
  };
  require(!hasWall(11, 11) && !hasWall(12, 11) && !hasWall(10, 10),
          "Hollow union drag must carve interior walls");
  require(map.getTile({11, 11, 7})->hasGround() &&
              map.getTile({12, 11, 7})->hasGround(),
          "Hollow union drag must preserve pre-existing interior ground");
  // Bresenham passes through (11,11), filling [9..13]^2 too: notches sit at (13,9)/(9,13).
  require(hasWall(8, 8) && hasWall(14, 14) && hasWall(13, 9) && hasWall(9, 13) &&
              !hasWall(12, 10) && !hasWall(10, 12),
          "Hollow union drag must keep outer & concave-notch walls and carve interior");

  require(hist.canUndo(), "Hollow union drag must record undo");
  hist.undo(&map, nullptr);
  require(!hasWall(8, 8) && !hasWall(14, 14) &&
              map.getTile({11, 11, 7})->hasGround(),
          "Single Undo must revert entire hollow union drag");
}

void testRedirectsHateFriendsAndAltClick() {
  BrushRegistry reg;
  auto aPtr = makeFullWall("wall_a", 4000, reg);
  auto bPtr = makeFullWall("wall_b", 4100, reg);
  auto cPtr = makeFullWall("wall_c", 4200, reg);
  auto emptyPtr = std::make_unique<WallBrush>("empty_wall", 0, reg);

  aPtr->addFriendName("wall_b");
  bPtr->addFriendName("wall_c");
  aPtr->addRedirectName("wall_b");
  bPtr->addRedirectName("wall_a");
  bPtr->addWallHateMeItem(4999);
  bPtr->addDoorItem(WallAlign::Horizontal,
                    makeDoor(WallAlign::Horizontal, DoorType::Normal, 4150, false));
  bPtr->addDoorItem(WallAlign::Horizontal,
                    makeDoor(WallAlign::Horizontal, DoorType::Normal, 4151, true));

  auto *a = aPtr.get();
  auto *b = bPtr.get();
  auto *c = cPtr.get();
  auto *emptyWall = emptyPtr.get();
  reg.addBrush(std::move(aPtr));
  reg.addBrush(std::move(bPtr));
  reg.addBrush(std::move(cPtr));
  reg.addBrush(std::move(emptyPtr));

  Item bItem(4100);
  require(a->ownsItem(&bItem), "P1-1: ownsItem must follow redirect chain A->B");

  auto dPtr = makeFullWall("wall_d", 4300, reg);
  auto *d = dPtr.get();
  reg.addBrush(std::move(dPtr));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  const Position d1{5, 10, 7}, d2{6, 10, 7};
  map.getOrCreateTile(d1)->addItemDirect(makeOwned(reg, *d, 4300));
  map.getOrCreateTile(d2)->addItemDirect(makeOwned(reg, *d, 4300));
  map.getTile(d2)->addItemDirect(std::make_unique<Item>(4999));
  d->rebuildTile(map, d1);
  require(hasId(map.getTile(d1), static_cast<uint16_t>(4300 + static_cast<int>(WallAlign::WestEnd))),
          "P1-2: unrelated brush's hate item must not poison wall_d");

  const Position bp{10, 10, 7}, cp{11, 10, 7};
  map.getOrCreateTile(bp)->addItemDirect(makeOwned(reg, *b, 4100));
  map.getOrCreateTile(cp)->addItemDirect(makeOwned(reg, *c, 4200));
  a->rebuildTile(map, bp);
  require(hasId(map.getTile(bp), static_cast<uint16_t>(4100 + static_cast<int>(WallAlign::WestEnd))),
          "P1-3: friend rebuild via A must preserve B's connection to C");

  const Position dp{15, 10, 7};
  auto *dTile = map.getOrCreateTile(dp);
  dTile->addItemDirect(makeOwned(reg, *b, 4150));
  DrawContext altCtx;
  altCtx.specialAction = true;
  altCtx.modifiers = Modifiers::Alt;
  altCtx.brushRegistry = &reg;
  const auto res = a->placeWallTile(*dTile, altCtx);
  require(res.changed && dTile->getItemCount() == 1 && hasId(dTile, 4151),
          "P1-4: ALT-click with wall_a on wall_b door must toggle it without stacking");

  Services::Autoborder::AutoborderEngine engine;
  Services::Autoborder::PlacementIntent intent;
  intent.brush = emptyWall;
  intent.mode = Services::Autoborder::PlacementMode::Draw;
  intent.positions = {{29, 29, 7}};
  intent.context.brushRegistry = &reg;
  Services::Autoborder::AutoborderScratch scratch;
  Services::Autoborder::TileDiffList emptyWallDiffs;
  engine.planInto(map, intent, scratch, emptyWallDiffs, false);
  require(emptyWallDiffs.empty(),
          "P1-16: empty wall brush on void must produce zero diffs");
}

void testDoorIdCleanupSwitchGuardAndPreview() {
  BrushRegistry reg;
  auto wbPtr = makeFullWall("door_wall", 6000, reg);
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Normal, 6100, false));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Normal, 6101, true));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Window, 6120, true));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Archway, 6130, false));
  wbPtr->addDoorItem(WallAlign::Horizontal,
                     makeDoor(WallAlign::Horizontal, DoorType::Archway, 6131, false));
  auto *wb = wbPtr.get();
  reg.addBrush(std::move(wbPtr));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  auto house = std::make_unique<House>(1);
  house->name = "H";
  const Position p{10, 10, 7};
  house->tiles.push_back(p);
  map.addHouse(std::move(house));
  auto *tile = map.getOrCreateTile(p);
  tile->setHouseId(1);
  tile->addItemDirect(makeOwned(reg, *wb, 6006));

  HistoryManager hist;
  Services::BrushSettingsService settings;
  settings.setAutoAssignDoorId(true);
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);

  ::TestHarness::setTestBrush(ctrl, ctrl.getNormalDoorBrush());
  require(ctrl.applyBrush(p) && tile->getItem(0)->getDoorId() == 1,
          "Normal house door must get doorId 1");
  ::TestHarness::setTestBrush(ctrl, ctrl.getArchwayBrush());
  require(ctrl.applyBrush(p) && tile->getItem(0)->getDoorId() == 0,
          "P1-9: converting real door to archway must clear doorId");

  require(!ctrl.canSwitchDoorAt(p),
          "P1-10: closed-only archway must not be switchable");
  require(!wb->switchDoor(map, *tile, tile->getItem(0), false),
          "P1-10: switchDoor must return false on closed-only archway");

  const Position pArch2{11, 10, 7};
  map.getOrCreateTile(pArch2)->addItemDirect(makeOwned(reg, *wb, 6006));
  Services::Preview::DoorBrushPreviewProvider archPreview(
      ctrl.getArchwayBrush(), &settings, &map);
  archPreview.updateCursorPosition(pArch2);
  archPreview.prepare();
  require(!archPreview.getTiles().empty() &&
              archPreview.getTiles().front().items.front().itemId == 6131,
          "P1-11: archway preview next to pillar 6130 must show pillar 6131");

  Services::Preview::DoorBrushPreviewProvider normPreview(
      ctrl.getNormalDoorBrush(), &settings, &map);
  normPreview.updateCursorPosition(p);
  normPreview.prepare();
  require(!normPreview.getTiles().empty() &&
              normPreview.getTiles().front().items.front().itemId == 6100,
          "Normal door preview initially 6100");
  wb->applyDoor(map, *tile, DoorType::Normal, true, false);
  normPreview.prepare();
  require(!normPreview.getTiles().empty() &&
              normPreview.getTiles().front().items.front().itemId == 6101,
          "P1-11: DoorBrushPreviewProvider must refresh on map revision change");
  wb->removeDoor(map, *tile);
  require(tile->getItem(0)->getDoorId() == 0,
          "P1-9: removeDoor must clear doorId");

  // Issue #58: built-in DoorBrush (lookId == 0) must not leak an arbitrary
  // WallBrush's door item via getFallbackItemId(), while explicit lookId works.
  DoorBrush explicitDoor("explicit door", 6100, DoorType::Normal, reg);
  require(explicitDoor.getFallbackItemId() == 6100,
          "DoorBrush with explicit lookId must return lookId from getFallbackItemId()");
  require(ctrl.getNormalDoorBrush()->getFallbackItemId() == 0 &&
              ctrl.getArchwayBrush()->getFallbackItemId() == 0,
          "Built-in DoorBrush (lookId == 0) must return 0 even when WallBrushes define doors");

  // Compatible wall emits item + valid + indicator; empty/incompatible tile
  // emits zero items + invalid + matching Door TileIndicatorType.
  const Position emptyPos{2, 2, 7};
  struct DoorIndicatorCase {
    DoorBrush *(BrushController::*getter)();
    Core::TileIndicatorType expectedIndicator;
  };
  constexpr std::array<DoorIndicatorCase, 8> kDoorCases = {{
      {&BrushController::getNormalDoorBrush, Core::TileIndicatorType::DoorNormal},
      {&BrushController::getNormalAltDoorBrush,
       Core::TileIndicatorType::DoorNormalAlt},
      {&BrushController::getLockedDoorBrush, Core::TileIndicatorType::DoorLocked},
      {&BrushController::getQuestDoorBrush, Core::TileIndicatorType::DoorQuest},
      {&BrushController::getMagicDoorBrush, Core::TileIndicatorType::DoorMagic},
      {&BrushController::getArchwayBrush, Core::TileIndicatorType::DoorArchway},
      {&BrushController::getWindowBrush, Core::TileIndicatorType::DoorWindow},
      {&BrushController::getHatchWindowBrush,
       Core::TileIndicatorType::DoorHatchWindow},
  }};
  for (const auto &dc : kDoorCases) {
    auto *db = (ctrl.*dc.getter)();
    require(db != nullptr, "Built-in door brush must exist");
    Services::Preview::DoorBrushPreviewProvider prov(db, &settings, &map);
    prov.updateCursorPosition(emptyPos);
    prov.prepare();
    require(prov.getTiles().size() == 1,
            "DoorBrushPreviewProvider on empty tile must emit 1 indicator tile");
    const auto &emptyTile = prov.getTiles().front();
    require(emptyTile.is_invalid && emptyTile.items.empty() &&
                emptyTile.indicator_type == dc.expectedIndicator,
            "DoorBrushPreviewProvider on empty tile must be invalid, itemless, and carry matching Door indicator");
  }
  require(!archPreview.getTiles().empty() &&
              !archPreview.getTiles().front().is_invalid &&
              archPreview.getTiles().front().indicator_type ==
                  Core::TileIndicatorType::DoorArchway,
          "Archway preview on compatible wall must carry DoorArchway indicator");
  // Incompatible wall (wb has no Quest door) must emit itemless invalid tile.
  Services::Preview::DoorBrushPreviewProvider questOnWb(
      ctrl.getQuestDoorBrush(), &settings, &map);
  questOnWb.updateCursorPosition(p);
  questOnWb.prepare();
  require(questOnWb.getTiles().size() == 1 &&
              questOnWb.getTiles().front().is_invalid &&
              questOnWb.getTiles().front().items.empty() &&
              questOnWb.getTiles().front().indicator_type ==
                  Core::TileIndicatorType::DoorQuest,
          "DoorBrushPreviewProvider on incompatible wall must be invalid, itemless, and carry DoorQuest indicator");
}

} // namespace

TME_TEST_MAIN(WallTriadParityTests) {
  try {
    testP0RebuildPreservesAltAndRealignsDoors();
    testP0InGameDoorToggleMapping();
    testP0DoorResolveAndWallDecoPickSplit();
    testHollowUnionDrag();
    testRedirectsHateFriendsAndAltClick();
    testDoorIdCleanupSwitchGuardAndPreview();
    WallTriadParity::testMoveSelectionDeleteRebuildDecoPreviewHangablesAndXml();
    WallTriadParity::testAll8DoorTypesMultiWallUndrawAndReal1098Data();
    WallTriadParity::testAuditGapRegressions();
    std::cout << "WallTriadParityTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "WallTriadParityTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
