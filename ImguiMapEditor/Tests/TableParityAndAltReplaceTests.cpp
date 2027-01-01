#include "AlignedBrushTestFixtures.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/Brushes/TableLookupService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Tests::AlignedFixtures;
using Mode = Services::Autoborder::PlacementMode;

void testLookup256DiagonalInvariance() {
  const Services::Brushes::TableLookupService svc;
  const uint8_t cardinalMask =
      static_cast<uint8_t>(TileNeighbor::North | TileNeighbor::South |
                           TileNeighbor::East | TileNeighbor::West);
  for (int m = 0; m < 256; ++m) {
    const auto mask = static_cast<TileNeighbor>(static_cast<uint8_t>(m));
    const auto card =
        static_cast<TileNeighbor>(static_cast<uint8_t>(m) & cardinalMask);
    require(svc.getTableType(mask) == svc.getTableType(card),
            "TableLookupService must be diagonal-invariant across all 256 masks");
  }
}

void testAloneLessEmptyHorizontalLessAndStackedDuplicates() {
  BrushRegistry reg;
  auto altarPtr = std::make_unique<TableBrush>("760 altar", 0, reg);
  altarPtr->addAlignedItem(TableAlign::North, 4001, 10);
  altarPtr->addAlignedItem(TableAlign::Horizontal, 4002, 10);
  auto *altar = altarPtr.get();
  reg.addBrush(std::move(altarPtr));

  auto horzOnlyPtr = std::make_unique<TableBrush>("horz_only", 0, reg);
  horzOnlyPtr->addAlignedItem(TableAlign::Horizontal, 4010, 10);
  auto *horzOnly = horzOnlyPtr.get();
  reg.addBrush(std::move(horzOnlyPtr));

  auto emptyPtr = std::make_unique<TableBrush>("empty_table", 0, reg);
  auto *emptyTable = emptyPtr.get();
  reg.addBrush(std::move(emptyPtr));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  History::HistoryManager hist;
  Services::Autoborder::AutoborderEngine engine;

  applyPlanned(engine, map, reg, nullptr, nullptr, altar, Mode::Draw,
               {{5, 5, 7}});
  require(getFirstItemId(map, {5, 5, 7}) == 4001,
          "Alone-less table must fall back to North (4001)");

  DrawContext hCtx{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(horzOnly)};
  require(horzOnly->placeAloneTile(*map.getOrCreateTile({7, 5, 7}), hCtx) &&
              getFirstItemId(map, {7, 5, 7}) == 4010,
          "Table missing Alone and North must fall back to Horizontal");

  const Position voidPos{9, 5, 7};
  Services::Autoborder::PlacementIntent emptyIntent;
  emptyIntent.brush = emptyTable;
  emptyIntent.mode = Mode::Draw;
  emptyIntent.positions = {voidPos};
  emptyIntent.context = {.brushRegistry = &reg,
                         .ownerBrushId = reg.getBrushId(emptyTable)};
  Services::Autoborder::AutoborderScratch scratch;
  Services::Autoborder::TileDiffList emptyDiffs;
  engine.planInto(map, emptyIntent, scratch, emptyDiffs, false);
  require(emptyDiffs.empty(),
          "Completely empty table must emit 0 diffs");
  const auto res = Services::Autoborder::applyPlannedIntentWithHistory(
      engine, map, hist, emptyIntent, scratch);
  require(res == Services::Autoborder::PlannedMutationResult::NoChange &&
              !hist.canUndo() && map.getTile(voidPos) == nullptr,
          "Empty table must leave no void tile shell and no undo");

  // Horizontal-less counter preserves existing ID on rebuildTile
  auto cntPtr = std::make_unique<TableBrush>("760 counter", 0, reg);
  cntPtr->addAlignedItem(TableAlign::Alone, 4101, 10);
  cntPtr->addAlignedItem(TableAlign::North, 4102, 10);
  cntPtr->addAlignedItem(TableAlign::South, 4103, 10);
  cntPtr->addAlignedItem(TableAlign::East, 4104, 10);
  cntPtr->addAlignedItem(TableAlign::West, 4105, 10);
  cntPtr->addAlignedItem(TableAlign::Vertical, 4107, 10);
  auto *counter = cntPtr.get();
  reg.addBrush(std::move(cntPtr));
  DrawContext cntCtx{.brushRegistry = &reg,
                     .ownerBrushId = reg.getBrushId(counter)};
  counter->draw(map, map.getOrCreateTile({10, 10, 7}), cntCtx);
  counter->draw(map, map.getOrCreateTile({11, 10, 7}), cntCtx);
  require(getFirstItemId(map, {11, 10, 7}) == 4104, "Precondition East end");
  counter->draw(map, map.getOrCreateTile({12, 10, 7}), cntCtx);
  require(getFirstItemId(map, {10, 10, 7}) == 4105 &&
              getFirstItemId(map, {12, 10, 7}) == 4104 &&
              getFirstItemId(map, {11, 10, 7}) == 4104,
          "Horizontal-less counter must keep middle ID (4104) while aligning ends");

  // Duplicate same-brush table items stacked on 1 tile preserve attributes & container
  auto tblPtr = makeFullTableBrush(reg, "Stacked Table", 1001);
  auto *table = tblPtr.get();
  reg.addBrush(std::move(tblPtr));
  ChunkedMap sMap;
  sMap.createNew(32, 32, 1098);
  auto *t0 = sMap.getOrCreateTile({10, 10, 7});
  auto first = makeOwned(reg, *table, 1001);
  first->setActionId(555);
  first->setText("bottom table");
  auto second = makeOwned(reg, *table, 1001);
  second->setActionId(666);
  second->setUniqueId(777);
  second->addContainerItem(std::make_unique<Item>(2148));
  t0->addItemDirect(std::move(first));
  t0->addItemDirect(std::move(second));

  DrawContext tCtx{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(table)};
  table->draw(sMap, sMap.getOrCreateTile({11, 10, 7}), tCtx);
  require(t0->getItemCount() == 2 &&
              t0->getItem(0)->getServerId() == 1005 &&
              t0->getItem(0)->getActionId() == 555 &&
              t0->getItem(0)->getText() == "bottom table" &&
              t0->getItem(1)->getServerId() == 1005 &&
              t0->getItem(1)->getActionId() == 666 &&
              t0->getItem(1)->getUniqueId() == 777 &&
              t0->getItem(1)->isContainer() &&
              t0->getItem(1)->getContainerItems().size() == 1 &&
              t0->getItem(1)->getContainerItems()[0]->getServerId() == 2148,
          "Stacked same-brush table items must realign preserving attributes and containers");
}

void testMultiVariantDeterminismDistinctBrushesAndUnderProps() {
  Services::ClientDataService cd;
  std::vector<ItemDefinition> defs = {
      makeDef(100, ItemGroup::Ground),
      makeDef(200, ItemGroup::None, true, 1),
      makeDef(300),
      makeDef(4401, ItemGroup::None, false, 0),
      makeDef(4404, ItemGroup::None, true, 2),
      makeDef(4405, ItemGroup::None, true, 2),
      makeDef(5001), makeDef(5002),
  };
  for (uint16_t id : {uint16_t{4201}, uint16_t{4202}, uint16_t{4203},
                      uint16_t{4211}, uint16_t{4212}, uint16_t{4213},
                      uint16_t{4221}, uint16_t{4222}, uint16_t{4223},
                      uint16_t{4231}, uint16_t{4232}}) {
    defs.push_back(makeDef(id));
  }
  for (uint16_t id = 1001; id <= 1007; ++id) defs.push_back(makeDef(id));
  for (uint16_t id = 2001; id <= 2007; ++id) defs.push_back(makeDef(id));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto multiPtr = std::make_unique<TableBrush>("multi_table", 0, reg);
  for (uint16_t id : {uint16_t{4201}, uint16_t{4202}, uint16_t{4203}})
    multiPtr->addAlignedItem(TableAlign::Alone, id, 10);
  for (uint16_t id : {uint16_t{4211}, uint16_t{4212}, uint16_t{4213}})
    multiPtr->addAlignedItem(TableAlign::West, id, 10);
  for (uint16_t id : {uint16_t{4221}, uint16_t{4222}, uint16_t{4223}})
    multiPtr->addAlignedItem(TableAlign::East, id, 10);
  multiPtr->addAlignedItem(TableAlign::Horizontal, 4231, 10);
  multiPtr->addAlignedItem(TableAlign::Horizontal, 4232, 10);
  auto *multi = multiPtr.get();
  reg.addBrush(std::move(multiPtr));

  Services::BrushSettingsService settings;
  settings.setStandardSize(0);
  Services::Autoborder::AutoborderEngine engine;
  std::vector<uint16_t> seenEast;
  for (int trial = 0; trial < 12; ++trial) {
    ChunkedMap map;
    map.createNew(32, 32, 1098);
    const Position left{10, 10, 7}, cursor{11, 10, 7};
    map.getOrCreateTile(left)->addItemDirect(
        makeTyped(cd, 4201, reg.getBrushId(multi)));
    Services::Preview::AutoborderBrushPreviewProvider prev(
        multi, &settings, &map, &reg, &cd);
    for (int r = 0; r <= trial; ++r) prev.rerollSeed();
    const auto seed = prev.getCurrentSeed();
    require(seed.has_value() && *seed != 0u, "table rerollSeed failed");
    prev.updateCursorPosition(cursor);
    const auto pred = captureAbsPreview(prev, cursor);
    applyPlanned(engine, map, reg, &cd, &settings, multi, Mode::Draw, {cursor},
                 0, *seed);
    requirePreviewEqLive(map, pred, "Multi-variant table preview==commit failed");
    seenEast.push_back(getFirstItemId(map, cursor));
  }
  std::sort(seenEast.begin(), seenEast.end());
  seenEast.erase(std::unique(seenEast.begin(), seenEast.end()), seenEast.end());
  require(seenEast.size() >= 2, "Table rerollSeed must pick distinct variants");
}

void testDistinctBrushesUnderPropsAndAlwaysOnBottomInvariant() {
  Services::ClientDataService cd;
  std::vector<ItemDefinition> defs = {
      makeDef(100, ItemGroup::Ground),
      makeDef(200, ItemGroup::None, true, 1),
      makeDef(300),
      makeDef(4401, ItemGroup::None, false, 0),
      makeDef(4404, ItemGroup::None, true, 2),
      makeDef(4405, ItemGroup::None, true, 2),
      makeDef(5001), makeDef(5002),
  };
  for (uint16_t id = 1001; id <= 1007; ++id) defs.push_back(makeDef(id));
  for (uint16_t id = 2001; id <= 2007; ++id) defs.push_back(makeDef(id));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  Services::BrushSettingsService settings;
  auto tAPtr = makeFullTableBrush(reg, "table_a", 1001);
  auto *tA = tAPtr.get();
  reg.addBrush(std::move(tAPtr));
  auto tBPtr = makeFullTableBrush(reg, "table_b", 2001);
  auto *tB = tBPtr.get();
  reg.addBrush(std::move(tBPtr));
  auto cPtr = std::make_unique<CarpetBrush>("under_carpet", 0, reg);
  cPtr->addAlignedItem(EdgeType::Center, 300, 10);
  auto *carpet = cPtr.get();
  reg.addBrush(std::move(cPtr));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  tA->draw(map, map.getOrCreateTile({10, 10, 7}),
           {.clientData = &cd, .brushRegistry = &reg,
            .ownerBrushId = reg.getBrushId(tA)});
  tB->draw(map, map.getOrCreateTile({11, 10, 7}),
           {.clientData = &cd, .brushRegistry = &reg,
            .ownerBrushId = reg.getBrushId(tB)});
  require(getFirstItemId(map, {10, 10, 7}) == 1001 &&
              getFirstItemId(map, {11, 10, 7}) == 2001,
          "Distinct adjacent table brushes must not cross-join");

  auto setupPropTile = [&](const Position &pos) {
    auto *t = map.getOrCreateTile(pos);
    t->emplaceGround(100, cd.getItemTypeByServerId(100));
    t->addItem(makeTyped(cd, 200));
    t->addItem(makeTyped(cd, 300, reg.getBrushId(carpet)));
    auto candle = makeTyped(cd, 5001); candle->setActionId(321);
    auto mug = makeTyped(cd, 5002); mug->setCount(5); mug->setText("beer");
    t->addItem(std::move(candle)); t->addItem(std::move(mug));
    return t;
  };
  auto *tNull = setupPropTile({5, 5, 7});
  tA->draw(map, tNull,
           {.brushSettings = nullptr, .clientData = &cd, .brushRegistry = &reg,
            .ownerBrushId = reg.getBrushId(tA)});
  require(tileItemIds(tNull) == std::vector<uint16_t>{200, 300, 1001, 5001, 5002},
          "Table must slide after carpet and under props even without settings");

  auto *tDef = setupPropTile({10, 5, 7});
  DrawContext ctxA{.brushSettings = &settings, .clientData = &cd,
                   .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(tA)};
  tA->draw(map, tDef, ctxA);
  tA->draw(map, map.getOrCreateTile({11, 5, 7}), ctxA);
  require(tileItemIds(tDef) == std::vector<uint16_t>{200, 300, 1005, 5001, 5002} &&
              tDef->getItem(3)->getActionId() == 321 &&
              tDef->getItem(4)->getText() == "beer",
          "Realigning table under props must keep props on top with attributes");

  // AlwaysOnBottom prefix invariant across non-bottom <-> order-2 transitions
  auto mixedPtr = std::make_unique<TableBrush>("mixed_bottom_table", 0, reg);
  mixedPtr->addAlignedItem(TableAlign::Alone, 4401, 10);
  mixedPtr->addAlignedItem(TableAlign::West, 4405, 10);
  mixedPtr->addAlignedItem(TableAlign::East, 4404, 10);
  auto *mixed = mixedPtr.get();
  reg.addBrush(std::move(mixedPtr));
  auto *tm = map.getOrCreateTile({20, 20, 7});
  tm->addItem(makeTyped(cd, 200));
  tm->addItem(makeTyped(cd, 5001));
  tm->addItem(makeTyped(cd, 4401, reg.getBrushId(mixed)));
  DrawContext mCtx{.clientData = &cd, .brushRegistry = &reg,
                   .ownerBrushId = reg.getBrushId(mixed)};
  mixed->draw(map, map.getOrCreateTile({21, 20, 7}), mCtx);
  require(tileItemIds(tm) == std::vector<uint16_t>{200, 4405, 5001},
          "Transition to AlwaysOnBottom order-2 must relocate into bottom prefix");
  mixed->undraw(map, map.getTile({21, 20, 7}), mCtx);
  require(tileItemIds(tm) == std::vector<uint16_t>{200, 4401, 5001} &&
              tm->getItem(0)->getType()->isOnBottom() &&
              !tm->getItem(1)->getType()->isOnBottom(),
          "Transition back to non-bottom must maintain valid bottom prefix under props");
}

void testAltReplaceAutoBorderOnAndOffPreviewParity() {
  Services::ClientDataService cd;
  std::vector<ItemDefinition> defs = {makeDef(100, ItemGroup::Ground)};
  for (uint16_t id = 1001; id <= 1007; ++id) defs.push_back(makeDef(id));
  for (uint16_t id = 2001; id <= 2007; ++id) defs.push_back(makeDef(id));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto tAPtr = makeFullTableBrush(reg, "swap_a", 1001);
  auto *tA = tAPtr.get();
  reg.addBrush(std::move(tAPtr));
  auto tBPtr = makeFullTableBrush(reg, "swap_b", 2001);
  auto *tB = tBPtr.get();
  reg.addBrush(std::move(tBPtr));

  Services::BrushSettingsService settings;
  settings.setStandardSize(0);
  settings.setAutoBorder(true);
  Services::Autoborder::AutoborderEngine engine;

  // AutoBorder=ON + Alt-Replace
  {
    ChunkedMap map;
    map.createNew(32, 32, 1098);
    DrawContext ctxA{.brushSettings = &settings, .clientData = &cd,
                     .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(tA)};
    for (int32_t x = 10; x <= 12; ++x) {
      tA->draw(map, map.getOrCreateTile({x, 10, 7}), ctxA);
    }
    map.getTile({11, 10, 7})->getItem(0)->setActionId(888);

    Services::Autoborder::PlacementIntent altEmpty;
    altEmpty.brush = tB;
    altEmpty.mode = Mode::Draw;
    altEmpty.positions = {{15, 10, 7}};
    altEmpty.context = {.modifiers = Modifiers::Alt, .brushSettings = &settings,
                        .clientData = &cd, .brushRegistry = &reg,
                        .ownerBrushId = reg.getBrushId(tB)};
    Services::Autoborder::AutoborderScratch scratch;
    Services::Autoborder::TileDiffList altEmptyDiffs;
    engine.planInto(map, altEmpty, scratch, altEmptyDiffs, false);
    require(altEmptyDiffs.empty() &&
                map.getTile({15, 10, 7}) == nullptr,
            "Table Alt-Replace on empty tile must emit 0 diffs and leave no shell");

    applyPlanned(engine, map, reg, &cd, &settings, tB, Mode::Draw, {{11, 10, 7}},
                 Modifiers::Alt);
    require(getFirstItemId(map, {11, 10, 7}) == 2001 &&
                map.getTile({11, 10, 7})->getItem(0)->getActionId() == 888 &&
                getFirstItemId(map, {10, 10, 7}) == 1001 &&
                getFirstItemId(map, {12, 10, 7}) == 1001,
            "Table Alt-Replace must swap middle tile keeping actionId and rebuild foreign neighbors");
    applyPlanned(engine, map, reg, &cd, &settings, tB, Mode::Draw, {{12, 10, 7}},
                 Modifiers::Alt);
    require(getFirstItemId(map, {11, 10, 7}) == 2005 &&
                getFirstItemId(map, {12, 10, 7}) == 2004,
            "Swapping adjacent table to tableB must join tableB chain [West, East]");
  }

  // AutoBorder=OFF + Alt-Replace draw & preview parity
  {
    ChunkedMap map = makeGroundMap(&cd, 100);
    History::HistoryManager hist;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, &cd);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);

    settings.setAutoBorder(true);
    DrawContext ctxA{.brushSettings = &settings, .clientData = &cd,
                     .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(tA)};
    for (int32_t x = 10; x <= 12; ++x) {
      tA->draw(map, map.getTile({x, 10, 7}), ctxA);
    }
    require(getFirstItemId(map, {10, 10, 7}) == 1005 &&
                getFirstItemId(map, {11, 10, 7}) == 1006 &&
                getFirstItemId(map, {12, 10, 7}) == 1004,
            "Precondition: tableA chain [West, Horizontal, East]");

    settings.setAutoBorder(false);
    Services::Preview::AutoborderBrushPreviewProvider prev(
        tB, &settings, &map, &reg, &cd);
    prev.updateModifiers(Modifiers::Alt);

    prev.updateCursorPosition({15, 10, 7});
    prev.prepare();
    require(prev.getTiles().empty(),
            "AutoBorder=OFF Table Alt-Replace preview on empty tile must be empty");

    prev.updateCursorPosition({11, 10, 7});
    const auto pred = captureAbsPreview(prev, {11, 10, 7});
    require(pred.size() == 1u &&
                pred.at({11, 10, 7}) == std::vector<uint32_t>{100u, 2006u},
            "AutoBorder=OFF Table Alt-Replace preview must swap Horizontal in place");

    ::TestHarness::setTestBrush(ctrl, tB);
    require(ctrl.applyBrush({11, 10, 7}, Modifiers::Alt),
            "AutoBorder=OFF Table Alt-Replace applyBrush must succeed");
    requirePreviewEqLive(map, pred,
                         "AutoBorder=OFF Table Alt-Replace preview==commit mismatch");
    require(getFirstItemId(map, {10, 10, 7}) == 1005 &&
                getFirstItemId(map, {12, 10, 7}) == 1004,
            "AutoBorder=OFF Table Alt-Replace must not rebuild neighbors");

    // Re-applying Alt-Replace on already-matching tableB is a no-op in preview & commit
    map.markChanged();
    prev.prepare();
    require(prev.getTiles().empty() &&
                !ctrl.applyBrush({11, 10, 7}, Modifiers::Alt),
            "AutoBorder=OFF Table Alt-Replace on already-matching table must be no-op");
  }
}

void testDirtyMarkingNoPhantomDiffUnownedRawClaimAndNoOp() {
  Services::ClientDataService cd;
  std::vector<ItemDefinition> defs;
  for (uint16_t id = 1001; id <= 1007; ++id) defs.push_back(makeDef(id));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto tAPtr = makeFullTableBrush(reg, "claim_table", 1001);
  auto *tA = tAPtr.get();
  reg.addBrush(std::move(tAPtr));
  auto *raw1001 = dynamic_cast<RawBrush *>(reg.getOrCreateRAWBrush(1001));
  raw1001->setCachedType(cd.getItemTypeByServerId(1001));
  const BrushId tableId = reg.getBrushId(tA);

  // Dirty marking & no phantom diff on unchanged OTBM diagonal neighbor
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  const Position p{5, 5, 7};
  map.getOrCreateTile(p)->addItemDirect(makeTyped(cd, 1001, tableId));
  map.getOrCreateTile({6, 5, 7})->addItemDirect(makeTyped(cd, 1001, tableId));
  Chunk *chunk = getMutableChunk(map, p);
  require(chunk != nullptr, "table chunk missing");
  chunk->setDirty(false);
  const uint32_t v0 = chunk->getContentVersion();
  tA->rebuildTile(map, p);
  require(getFirstItemId(map, p) == 1005 && chunk->isDirty() &&
              chunk->getContentVersion() > v0,
          "Table alignment change must dirty chunk");
  chunk->setDirty(false);
  const uint32_t v1 = chunk->getContentVersion();
  tA->rebuildTile(map, p);
  require(!chunk->isDirty() && chunk->getContentVersion() == v1,
          "No-op rebuildTile must not dirty chunk");

  ChunkedMap otbmMap;
  otbmMap.createNew(32, 32, 1098);
  otbmMap.getOrCreateTile({10, 10, 7})
      ->addItemDirect(makeTyped(cd, 1001, InvalidBrushId));
  Services::Autoborder::AutoborderEngine engine;
  Services::Autoborder::PlacementIntent diagPaint;
  diagPaint.brush = tA;
  diagPaint.mode = Mode::Draw;
  diagPaint.positions = {{11, 11, 7}};
  diagPaint.context = {.clientData = &cd, .brushRegistry = &reg,
                       .ownerBrushId = tableId};
  Services::Autoborder::AutoborderScratch scratch;
  Services::Autoborder::TileDiffList diffs;
  engine.planInto(otbmMap, diagPaint, scratch, diffs, false);
  require(diffs.size() == 1u && diffs[0].position == Position{11, 11, 7},
          "Unchanged unowned OTBM diagonal table neighbor must emit 0 phantom diffs");

  // Painting over unowned or Raw-owned matching ID updates ownerBrushId; true no-op returns false
  DrawContext ctx{.clientData = &cd, .brushRegistry = &reg,
                  .ownerBrushId = tableId};
  for (const BrushId initialOwner : {InvalidBrushId, reg.getBrushId(raw1001)}) {
    Tile tile({15, 15, 7});
    tile.addItemDirect(makeTyped(cd, 1001, initialOwner));
    require(tA->placeAloneTile(tile, ctx) &&
                tile.getItemCount() == 1 &&
                tile.getItem(0)->getServerId() == 1001 &&
                tile.getItem(0)->getOwnerBrushId() == tableId,
            "Painting over unowned/Raw matching table ID must update ownerBrushId and return true");
    require(!tA->placeAloneTile(tile, ctx),
            "Repainting already-owned matching table Alone ID must be a true no-op returning false");
  }
}

} // namespace

TME_TEST_MAIN(TableParityAndAltReplaceTests) {
  try {
    testLookup256DiagonalInvariance();
    testAloneLessEmptyHorizontalLessAndStackedDuplicates();
    testMultiVariantDeterminismDistinctBrushesAndUnderProps();
    testDistinctBrushesUnderPropsAndAlwaysOnBottomInvariant();
    testAltReplaceAutoBorderOnAndOffPreviewParity();
    testDirtyMarkingNoPhantomDiffUnownedRawClaimAndNoOp();
    std::cout << "TableParityAndAltReplaceTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "TableParityAndAltReplaceTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
