#include "AlignedBrushTestFixtures.h"
#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include "Services/Map/Fill/SurfaceFillStrategies.h"
#include "Services/Preview/PreviewService.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Tests::AlignedFixtures;
using MapEditor::Services::Map::Fill::BucketRegionCollector;
using MapEditor::Services::Map::Fill::BucketRegionResult;
using MapEditor::Services::Map::Fill::CarpetTableFillStrategy;
using MapEditor::Services::Map::Fill::FillContext;

void buildWalledRoom(ChunkedMap &map, BrushRegistry &reg, WallBrush &wall,
                     uint16_t groundId, int32_t x0, int32_t y0, int32_t x1,
                     int32_t y1) {
  for (int32_t y = y0; y <= y1; ++y)
    for (int32_t x = x0; x <= x1; ++x) {
      auto *t = map.getOrCreateTile({x, y, 7});
      t->emplaceGround(groundId, nullptr);
      if (x == x0 || x == x1 || y == y0 || y == y1)
        t->addItemDirect(makeOwned(reg, wall, wall.getPreviewItemId()));
    }
}

bool collectAt(const ChunkedMap &map, const BrushRegistry &reg,
               const Services::BrushSettingsService &settings,
               const Services::ClientDataService *cd, const IBrush *brush,
               Position cur, bool eraseMode, std::span<const Position> mask,
               BucketRegionResult &out) {
  return BucketRegionCollector::collect(
      {.map = &map, .registry = &reg, .brush_settings = &settings,
       .client_data = cd, .brush = brush, .cursor_pos = cur,
       .viewport_bounds = {0, 0, 23, 23}, .erase_mode = eraseMode,
       .selection_mask = mask},
      out);
}

void testTableBucketSwapMaskAndEmptyBrushRejection() {
  BrushRegistry reg;
  auto wallPtr = std::make_unique<WallBrush>("tb_wall", 1000, reg);
  registerBasicWall(*wallPtr);
  auto *wall = wallPtr.get(); reg.addBrush(std::move(wallPtr));
  auto tAPtr = makeFullTableBrush(reg, "table_a", 3200);
  auto *tableA = tAPtr.get(); reg.addBrush(std::move(tAPtr));
  auto tBPtr = makeFullTableBrush(reg, "table_b", 3300);
  auto *tableB = tBPtr.get(); reg.addBrush(std::move(tBPtr));

  ChunkedMap map; map.createNew(24, 24, 1098);
  buildWalledRoom(map, reg, *wall, 400, 2, 2, 6, 6);
  History::HistoryManager hist;
  Services::BrushSettingsService settings;
  Services::Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr); ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings); ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);

  ::TestHarness::setTestBrush(ctrl, tableA);
  require(mode.toggleBucketMode(), "Table Bucket enters mode");
  BucketRegionResult res;
  require(!collectAt(map, reg, settings, nullptr, tableA, {4, 4, 7}, false, {}, res) &&
              res.tiles.empty() && res.badge_text.find("Table Swap") != std::string::npos &&
              !ctrl.confirmBucketAt({4, 4, 7}) && !hist.canUndo(),
          "Unmasked Table Bucket on empty floor must refuse");

  DrawContext ctxA{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(tableA)};
  for (int32_t x = 3; x <= 5; ++x)
    tableA->draw(map, map.getOrCreateTile({x, 3, 7}), ctxA);
  tableA->draw(map, map.getOrCreateTile({5, 5, 7}), ctxA);

  ::TestHarness::setTestBrush(ctrl, tableB);
  require(collectAt(map, reg, settings, nullptr, tableB, {4, 3, 7}, false, {}, res) &&
              res.valid && res.tiles.size() == 3u &&
              ctrl.confirmBucketAt({4, 3, 7}) &&
              getFirstItemId(map, {3, 3, 7}) == 3304 &&
              getFirstItemId(map, {4, 3, 7}) == 3305 &&
              getFirstItemId(map, {5, 3, 7}) == 3303 &&
              tableA->ownsItem(map.getTile({5, 5, 7})->getItem(0)) &&
              !hist.undo(&map).empty() &&
              tableA->ownsItem(map.getTile({4, 3, 7})->getItem(0)),
          "Table A->B swap + undo failed");

  DrawContext ctxB{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(tableB)};
  tableB->draw(map, map.getOrCreateTile({12, 5, 7}), ctxB);
  tableB->draw(map, map.getOrCreateTile({13, 5, 7}), ctxB);
  require(ctrl.confirmBucketAt({12, 5, 7}, Modifiers::Ctrl) &&
              map.getTile({12, 5, 7}) == nullptr &&
              map.getTile({13, 5, 7}) == nullptr &&
              !hist.undo(&map).empty() && map.getTile({12, 5, 7}) != nullptr,
          "Table void Ctrl-erase must prune and undo cleanly");

  const std::array<Position, 2> mask{{{3, 4, 7}, {4, 4, 7}}};
  require(ctrl.confirmBucketAt({3, 4, 7}, 0, nullptr, mask) &&
              getFirstItemId(map, {3, 4, 7}) == 3304 &&
              getFirstItemId(map, {4, 4, 7}) == 3303,
          "Selection-masked Table fill failed");

  auto emptyPtr = std::make_unique<TableBrush>("empty_tbl", 0, reg);
  auto *emptyTbl = emptyPtr.get(); reg.addBrush(std::move(emptyPtr));
  auto zeroPtr = std::make_unique<TableBrush>("zero_tbl", 0, reg);
  zeroPtr->addAlignedItem(TableAlign::Alone, 3401, 0);
  auto *zeroTbl = zeroPtr.get(); reg.addBrush(std::move(zeroPtr));
  CarpetTableFillStrategy strat;
  for (TableBrush *bad : {emptyTbl, zeroTbl}) {
    BucketRegionResult p1, p2;
    require(!collectAt(map, reg, settings, nullptr, bad, {3, 4, 7}, false, {}, p1) &&
                !collectAt(map, reg, settings, nullptr, bad, {3, 4, 7}, false, mask, p2) &&
                !strat.plan({.map = &map, .registry = &reg, .brushSettings = &settings, .brush = bad}, {3, 4, 7}, {}).valid &&
                !strat.plan({.map = &map, .registry = &reg, .brushSettings = &settings, .brush = bad}, {3, 4, 7}, mask).valid,
            "Empty/zero-chance TableBrush must be rejected in preview & commit");
    ::TestHarness::setTestBrush(ctrl, bad);
    require(!ctrl.confirmBucketAt({3, 4, 7}) &&
                !ctrl.confirmBucketAt({3, 4, 7}, 0, nullptr, mask) &&
                getFirstItemId(map, {3, 4, 7}) == 3304,
            "Empty/zero-chance TableBrush must preserve existing tables");
  }
  ::TestHarness::setTestBrush(ctrl, tableB);
  require(ctrl.confirmBucketAt({3, 4, 7}, Modifiers::Ctrl, nullptr, mask) &&
              map.getTile({3, 4, 7})->getItemCount() == 0,
          "Selection-masked Table Ctrl-erase failed");
}

void testCarpetBucketSwapEmptyRejectionAndVoidPrune() {
  constexpr uint16_t kGrass = 400, kDirt = 401;
  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(kGrass, ItemGroup::Ground), makeDef(kDirt, ItemGroup::Ground),
      makeDef(3001), makeDef(3002), makeDef(3101), makeDef(3102),
  });
  BrushRegistry reg; reg.setClientDataService(&cd);
  auto cAPtr = std::make_unique<CarpetBrush>("carpet_a", 0, reg);
  cAPtr->addAlignedItem(EdgeType::Center, 3001, 10);
  cAPtr->addAlignedItem(EdgeType::CSW, 3002, 10);
  auto *cA = cAPtr.get(); reg.addBrush(std::move(cAPtr));
  auto cBPtr = std::make_unique<CarpetBrush>("carpet_b", 0, reg);
  cBPtr->addAlignedItem(EdgeType::Center, 3101, 10);
  cBPtr->addAlignedItem(EdgeType::CSW, 3102, 10);
  auto *cB = cBPtr.get(); reg.addBrush(std::move(cBPtr));

  ChunkedMap map; map.createNew(24, 24, 1098);
  History::HistoryManager hist;
  Services::BrushSettingsService settings;
  settings.setCarpetStackMode(false);
  Services::Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, &cd); ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings); ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);

  DrawContext ctxA{.clientData = &cd, .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(cA)};
  cA->draw(map, map.getOrCreateTile({16, 4, 7}), ctxA);
  cA->draw(map, map.getOrCreateTile({17, 4, 7}), ctxA);
  ::TestHarness::setTestBrush(ctrl, cA);
  require(mode.toggleBucketMode() &&
              ctrl.confirmBucketAt({16, 4, 7}, Modifiers::Ctrl) &&
              map.getTile({16, 4, 7}) == nullptr && map.getTile({17, 4, 7}) == nullptr &&
              !hist.undo(&map).empty() && map.getTile({16, 4, 7}) != nullptr,
          "Carpet void Ctrl-erase must prune and undo cleanly");

  for (int32_t x = 2; x <= 4; ++x)
    map.getOrCreateTile({x, 3, 7})->emplaceGround(kGrass, cd.getItemTypeByServerId(kGrass));
  for (int32_t x = 3; x <= 4; ++x)
    map.getOrCreateTile({x, 2, 7})->emplaceGround(kDirt, cd.getItemTypeByServerId(kDirt));
  DrawContext ctxB{.clientData = &cd, .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(cB)};
  cB->draw(map, map.getTile({3, 2, 7}), ctxB);
  cB->draw(map, map.getTile({4, 2, 7}), ctxB);
  cB->draw(map, map.getTile({4, 3, 7}), ctxB);

  BucketRegionResult res;
  require(!collectAt(map, reg, settings, &cd, cA, {2, 3, 7}, false, {}, res) &&
              res.badge_text.find("Carpet Swap") != std::string::npos &&
              !ctrl.confirmBucketAt({2, 3, 7}),
          "Unmasked Carpet Bucket on bare floor must refuse");

  const std::array<Position, 3> rowMask{{{2, 3, 7}, {3, 3, 7}, {4, 3, 7}}};
  require(ctrl.confirmBucketAt({2, 3, 7}, 0, nullptr, rowMask) &&
              cA->ownsItem(map.getTile({4, 3, 7})->getItem(0)) &&
              getFirstItemId(map, {4, 2, 7}) == 3101,
          "Masked fill overwriting foreign carpet must rebuild exterior");

  ::TestHarness::setTestBrush(ctrl, cB);
  require(ctrl.confirmBucketAt({3, 3, 7}) &&
              cB->ownsItem(map.getTile({2, 3, 7})->getItem(0)) &&
              !hist.undo(&map).empty() &&
              cA->ownsItem(map.getTile({3, 3, 7})->getItem(0)),
          "Connected Carpet Swap A->B + undo failed");

  auto emptyCpPtr = std::make_unique<CarpetBrush>("empty_cp", 0, reg);
  auto *emptyCp = emptyCpPtr.get(); reg.addBrush(std::move(emptyCpPtr));
  auto zeroCpPtr = std::make_unique<CarpetBrush>("zero_cp", 0, reg);
  zeroCpPtr->addAlignedItem(EdgeType::Center, 3999, 0);
  auto *zeroCp = zeroCpPtr.get(); reg.addBrush(std::move(zeroCpPtr));
  CarpetTableFillStrategy strat;
  for (CarpetBrush *bad : {emptyCp, zeroCp}) {
    BucketRegionResult p1, p2;
    require(!collectAt(map, reg, settings, &cd, bad, {3, 3, 7}, false, {}, p1) &&
                !collectAt(map, reg, settings, &cd, bad, {3, 3, 7}, false, rowMask, p2) &&
                !strat.plan({.map = &map, .registry = &reg, .brushSettings = &settings,
                             .clientData = &cd, .brush = bad}, {3, 3, 7}, {}).valid,
            "Empty/zero-chance CarpetBrush must be rejected in preview & plan");
    ::TestHarness::setTestBrush(ctrl, bad);
    require(!ctrl.confirmBucketAt({3, 3, 7}) &&
                !ctrl.confirmBucketAt({3, 3, 7}, 0, nullptr, rowMask) &&
                cA->ownsItem(map.getTile({3, 3, 7})->getItem(0)),
            "Empty/zero-chance CarpetBrush must preserve existing carpets");
  }
}

void testCarpetBucketBorderCollisionAndProtectMountains() {
  constexpr uint16_t kGrass = 400, kWater = 408, kShared = 4644,
                     kTinyCenter = 4645, kMtnG = 919, kMtnC = 920;
  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(kGrass, ItemGroup::Ground), makeDef(kWater, ItemGroup::Ground),
      makeDefFlags(kShared, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1),
      makeDefFlags(kTinyCenter, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1),
      makeDefFlags(kMtnG, ItemGroup::Ground,
                   ItemFlag::Unpassable | ItemFlag::BlockMissiles, 0),
      makeDefFlags(kMtnC, ItemGroup::None,
                   ItemFlag::AlwaysOnBottom | ItemFlag::Unpassable |
                       ItemFlag::BlockMissiles,
                   2),
      makeDef(3101),
  });
  BrushRegistry reg; reg.setClientDataService(&cd);
  BorderBlock wBlk; wBlk.addItem(EdgeType::W, kShared, 10);
  auto wPtr = std::make_unique<GroundBrush>("water", kWater, reg);
  wPtr->addGroundItem(kWater, 10);
  wPtr->addBorderRule({.block = wBlk, .outer = true, .targetName = "all"});
  auto *water = wPtr.get(); reg.addBrush(std::move(wPtr));

  BorderBlock cBlk; cBlk.addItem(EdgeType::N, kMtnC, 10);
  auto mPtr = std::make_unique<GroundBrush>("mountain", kMtnG, reg);
  mPtr->addGroundItem(kMtnG, 10);
  mPtr->addBorderRule({.block = cBlk, .outer = true, .targetName = "all"});
  reg.addBrush(std::move(mPtr));

  auto tinyPtr = std::make_unique<CarpetBrush>("sea (tiny)", 0, reg);
  tinyPtr->addAlignedItem(EdgeType::W, kShared, 10);
  tinyPtr->addAlignedItem(EdgeType::Center, kTinyCenter, 10);
  auto *seaTiny = tinyPtr.get(); reg.addBrush(std::move(tinyPtr));

  auto cBPtr = std::make_unique<CarpetBrush>("carpet_b", 0, reg);
  cBPtr->addAlignedItem(EdgeType::Center, 3101, 10);
  auto *cB = cBPtr.get(); reg.addBrush(std::move(cBPtr));

  ChunkedMap map; map.createNew(24, 24, 1098);
  History::HistoryManager hist;
  Services::BrushSettingsService settings;
  settings.setCarpetStackMode(false);
  Services::Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, &cd); ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings); ctrl.setPreviewService(&preview);

  auto *tGB = map.getOrCreateTile({10, 10, 7});
  tGB->emplaceGround(kGrass, cd.getItemTypeByServerId(kGrass));
  tGB->addItemDirect(makeTyped(cd, kShared, reg.getBrushId(water)));
  auto *tTiny = map.getOrCreateTile({11, 10, 7});
  tTiny->emplaceGround(kGrass, cd.getItemTypeByServerId(kGrass));
  tTiny->addItemDirect(makeTyped(cd, kShared, reg.getBrushId(seaTiny)));

  ::TestHarness::setTestBrush(ctrl, seaTiny);
  AppLogic::CanvasModeCoordinator mode(ctrl);
  require(mode.toggleBucketMode(), "Enter seaTiny Bucket");
  const std::array<Position, 2> colMask{{{10, 10, 7}, {11, 10, 7}}};
  BucketRegionResult res;
  require(collectAt(map, reg, settings, &cd, seaTiny, {11, 10, 7}, true, colMask, res) &&
              res.tiles == std::vector<Position>{{11, 10, 7}} &&
              ctrl.confirmBucketAt({11, 10, 7}, Modifiers::Ctrl, nullptr, colMask) &&
              tTiny->getItemCount() == 0 && tGB->getItemCount() == 1 &&
              tGB->getItem(0)->getOwnerBrushId() == reg.getBrushId(water),
          "Masked carpet erase must protect GroundBrush-owned colliding border");

  map.getOrCreateTile({3, 15, 7})->emplaceGround(kMtnG, cd.getItemTypeByServerId(kMtnG));
  map.getOrCreateTile({6, 14, 7})->emplaceGround(kGrass, cd.getItemTypeByServerId(kGrass));
  auto *tCliff = map.getOrCreateTile({7, 14, 7});
  tCliff->emplaceGround(kGrass, cd.getItemTypeByServerId(kGrass));
  tCliff->addItemDirect(makeTyped(cd, kMtnC));
  const std::array<Position, 3> mtnMask{{{6, 14, 7}, {7, 14, 7}, {3, 15, 7}}};

  ::TestHarness::setTestBrush(ctrl, cB);
  settings.setProtectMountains(false);
  require(collectAt(map, reg, settings, &cd, cB, {6, 14, 7}, false, mtnMask, res) &&
              res.tiles.size() == 3u,
          "Protect Mountains OFF must include all 3 masked tiles");
  settings.setProtectMountains(true);
  require(collectAt(map, reg, settings, &cd, cB, {6, 14, 7}, false, mtnMask, res) &&
              res.tiles == std::vector<Position>{{6, 14, 7}} &&
              ctrl.confirmBucketAt({6, 14, 7}, 0, nullptr, mtnMask) &&
              cB->ownsItem(map.getTile({6, 14, 7})->getItem(0)) &&
              tCliff->getItemCount() == 1 &&
              map.getTile({3, 15, 7})->getItemCount() == 0,
          "Protect Mountains ON must skip mountain ground and cliff border");
}

void testOrderIndependentForeignBrushMaskedErase() {
  Services::ClientDataService cd;
  std::vector<ItemDefinition> defs = {makeDef(100, ItemGroup::Ground)};
  for (uint16_t id = 4394; id <= 4402; ++id) defs.push_back(makeDef(id));
  for (uint16_t id = 5569; id <= 5577; ++id) defs.push_back(makeDef(id));
  for (uint16_t id = 1001; id <= 1007; ++id) defs.push_back(makeDef(id));
  for (uint16_t id = 2001; id <= 2007; ++id) defs.push_back(makeDef(id));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  BrushRegistry reg; reg.setClientDataService(&cd);
  auto cFPtr = make1098CarpetBrush(reg, "foreign_carpet", 4394);
  auto *cF = cFPtr.get(); reg.addBrush(std::move(cFPtr));
  auto cTPtr = make1098CarpetBrush(reg, "target_carpet", 5569);
  auto *cT = cTPtr.get(); reg.addBrush(std::move(cTPtr));
  auto tFPtr = makeFullTableBrush(reg, "foreign_table", 1001);
  auto *tF = tFPtr.get(); reg.addBrush(std::move(tFPtr));
  auto tTPtr = makeFullTableBrush(reg, "target_table", 2001);
  auto *tT = tTPtr.get(); reg.addBrush(std::move(tTPtr));

  Services::BrushSettingsService settings;
  settings.setAutoBorder(true); settings.setCarpetStackMode(false);
  CarpetTableFillStrategy strat;

  // Carpet masked erase: Tile A = [Foreign, Target], Tile B = [Target, Foreign]
  {
    ChunkedMap map = makeGroundMap(&cd, 100);
    const BrushId fId = reg.getBrushId(cF), tId = reg.getBrushId(cT);
    map.getTile({5, 5, 7})->addItemDirect(makeTyped(cd, 4394, fId));
    map.getTile({5, 6, 7})->addItemDirect(makeTyped(cd, 4400, fId));
    map.getTile({6, 5, 7})->addItemDirect(makeTyped(cd, 4396, fId));
    map.getTile({6, 5, 7})->addItemDirect(makeTyped(cd, 5573, tId));
    map.getTile({7, 5, 7})->addItemDirect(makeTyped(cd, 5573, tId));
    map.getTile({7, 5, 7})->addItemDirect(makeTyped(cd, 4398, fId));
    const std::array<Position, 2> mask{{{6, 5, 7}, {7, 5, 7}}};
    History::HistoryManager hist;
    const FillContext ctx{.map = &map, .registry = &reg, .brushSettings = &settings,
                          .clientData = &cd, .brush = cT, .seed = 11u,
                          .autoBorder = true, .eraseMode = true};
    auto plan = strat.plan(ctx, {6, 5, 7}, mask);
    require(plan.valid && strat.apply(map, hist, ctx, std::move(plan)).applied &&
                tileItemIds(map.getTile({6, 5, 7})).empty() &&
                tileItemIds(map.getTile({7, 5, 7})).empty() &&
                tileItemIds(map.getTile({5, 5, 7})) == std::vector<uint16_t>{4398},
            "Order-independent carpet masked erase failed");
  }

  // Table masked erase: Tile A = [Foreign, Target], Tile B = [Target, Foreign]
  {
    ChunkedMap map = makeGroundMap(&cd, 100);
    const BrushId fId = reg.getBrushId(tF), tId = reg.getBrushId(tT);
    map.getTile({5, 10, 7})->addItemDirect(makeTyped(cd, 1005, fId));
    map.getTile({6, 10, 7})->addItemDirect(makeTyped(cd, 1004, fId));
    map.getTile({6, 10, 7})->addItemDirect(makeTyped(cd, 2001, tId));
    map.getTile({7, 10, 7})->addItemDirect(makeTyped(cd, 2001, tId));
    map.getTile({7, 10, 7})->addItemDirect(makeTyped(cd, 1001, fId));
    const std::array<Position, 2> mask{{{6, 10, 7}, {7, 10, 7}}};
    History::HistoryManager hist;
    const FillContext ctx{.map = &map, .registry = &reg, .brushSettings = &settings,
                          .clientData = &cd, .brush = tT, .seed = 12u,
                          .autoBorder = true, .eraseMode = true};
    auto plan = strat.plan(ctx, {6, 10, 7}, mask);
    require(plan.valid && strat.apply(map, hist, ctx, std::move(plan)).applied &&
                tileItemIds(map.getTile({6, 10, 7})).empty() &&
                tileItemIds(map.getTile({7, 10, 7})).empty() &&
                tileItemIds(map.getTile({5, 10, 7})) == std::vector<uint16_t>{1001},
            "Order-independent table masked erase failed");
  }
}

void testDefaultOnCarpetStackModeBucketFillEraseAndSwap() {
  Services::ClientDataService cd;
  std::vector<ItemDefinition> defs = {makeDef(100, ItemGroup::Ground), makeDef(9500)};
  for (uint16_t id = 4394; id <= 4402; ++id) defs.push_back(makeDef(id));
  for (uint16_t id = 5569; id <= 5586; ++id)
    defs.push_back(makeDef(id, ItemGroup::None, true, 1));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  BrushRegistry reg; reg.setClientDataService(&cd);
  auto rPtr = make1098CarpetBrush(reg, "red", 4394);
  auto *red = rPtr.get(); reg.addBrush(std::move(rPtr));
  auto bPtr = make1098CarpetBrush(reg, "blue", 5569);
  auto *blue = bPtr.get(); reg.addBrush(std::move(bPtr));
  auto gPtr = make1098CarpetBrush(reg, "green", 5578);
  auto *green = gPtr.get(); reg.addBrush(std::move(gPtr));

  Services::Autoborder::AutoborderEngine engine;
  Services::BrushSettingsService settings;
  require(settings.getCarpetStackMode(), "Default carpetStackMode must be ON");
  settings.setAutoBorder(true);
  CarpetTableFillStrategy strat;

  // Same-brush selection-masked 3x3 fill stacks over base 3x3 + furniture
  ChunkedMap map = makeGroundMap(&cd, 100);
  applyPlanned(engine, map, reg, &cd, &settings, red,
               Services::Autoborder::PlacementMode::Draw, make3x3Positions(10, 10));
  auto chair = makeTyped(cd, 9500); chair->setActionId(5151);
  map.getTile({12, 12, 7})->addItem(std::move(chair));
  const auto sel3x3 = make3x3Positions(12, 12);
  History::HistoryManager hist;
  const FillContext fillCtx{.map = &map, .registry = &reg, .brushSettings = &settings,
                            .clientData = &cd, .brush = red, .seed = 91u,
                            .autoBorder = true, .eraseMode = false};
  auto fillPlan = strat.plan(fillCtx, {12, 12, 7}, sel3x3);
  require(fillPlan.valid && fillPlan.affectedPositions.size() == 9u &&
              strat.apply(map, hist, fillCtx, std::move(fillPlan)).applied &&
              tileItemIds(map.getTile({12, 12, 7})) == std::vector<uint16_t>{4402, 4394, 9500} &&
              map.getTile({12, 12, 7})->getItem(2)->getActionId() == 5151 &&
              tileItemIds(map.getTile({11, 12, 7})) == std::vector<uint16_t>{4401} &&
              !hist.undo(&map, &cd.getItemDefinitionStore()).empty() &&
              tileItemIds(map.getTile({12, 12, 7})) == std::vector<uint16_t>{4402, 9500},
          "Same-brush stack-mode Bucket Fill + undo failed");

  // Unmasked stack-mode Swap A->B & Bucket Erase preserve underlying layers
  applyPlanned(engine, map, reg, &cd, &settings, blue,
               Services::Autoborder::PlacementMode::Draw,
               {{2, 2, 7}, {3, 2, 7}, {2, 3, 7}, {3, 3, 7}});
  applyPlanned(engine, map, reg, &cd, &settings, green,
               Services::Autoborder::PlacementMode::Draw,
               {{3, 2, 7}, {4, 2, 7}, {3, 3, 7}, {4, 3, 7}});
  const FillContext swapCtx{.map = &map, .registry = &reg, .brushSettings = &settings,
                            .clientData = &cd, .brush = blue, .seed = 37u,
                            .autoBorder = true, .eraseMode = false};
  auto swapPlan = strat.plan(swapCtx, {3, 2, 7}, {});
  require(swapPlan.valid && swapPlan.affectedPositions.size() == 4u &&
              strat.apply(map, hist, swapCtx, std::move(swapPlan)).applied &&
              tileItemIds(map.getTile({2, 2, 7})) == std::vector<uint16_t>{5569} &&
              tileItemIds(map.getTile({3, 2, 7})) == std::vector<uint16_t>{5571, 5569} &&
              tileItemIds(map.getTile({4, 2, 7})) == std::vector<uint16_t>{5571} &&
              !hist.undo(&map, &cd.getItemDefinitionStore()).empty() &&
              tileItemIds(map.getTile({3, 2, 7})) == std::vector<uint16_t>{5571, 5578},
          "Stack-mode Swap A->B + undo failed");

  const FillContext eraseCtx{.map = &map, .registry = &reg, .brushSettings = &settings,
                             .clientData = &cd, .brush = green, .seed = 41u,
                             .autoBorder = true, .eraseMode = true};
  auto erasePlan = strat.plan(eraseCtx, {3, 2, 7}, {});
  require(erasePlan.valid && erasePlan.affectedPositions.size() == 4u &&
              strat.apply(map, hist, eraseCtx, std::move(erasePlan)).applied &&
              tileItemIds(map.getTile({2, 2, 7})) == std::vector<uint16_t>{5569} &&
              tileItemIds(map.getTile({3, 2, 7})) == std::vector<uint16_t>{5571} &&
              tileItemIds(map.getTile({3, 3, 7})) == std::vector<uint16_t>{5577} &&
              tileItemIds(map.getTile({4, 2, 7})).empty(),
          "Stack-mode Bucket Erase must preserve underlying blue intact");
}

} // namespace

int main() {
  try {
    testTableBucketSwapMaskAndEmptyBrushRejection();
    testCarpetBucketSwapEmptyRejectionAndVoidPrune();
    testCarpetBucketBorderCollisionAndProtectMountains();
    testOrderIndependentForeignBrushMaskedErase();
    testDefaultOnCarpetStackModeBucketFillEraseAndSwap();
    std::cout << "SurfaceBucketAlignedTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SurfaceBucketAlignedTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
