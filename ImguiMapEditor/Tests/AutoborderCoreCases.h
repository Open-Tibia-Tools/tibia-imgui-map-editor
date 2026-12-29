#pragma once

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/GroundFillStrategy.h"
#include "Services/Map/GroundFloodFill.h"
#include "Tests/TestBrushModeHelper.h"
#include <algorithm>
#include <memory>
#include <vector>

namespace {

inline void requireAutoborderCoreCases() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services::Autoborder;

  // 1. Cluster merge by templateId & inner cluster zOrder = neighbor->getZOrder()
  {
    BrushRegistry reg;
    auto centerPtr = std::make_unique<GroundBrush>("center", 100, reg);
    centerPtr->setZOrder(50);
    centerPtr->addGroundItem(100, 10);
    BorderBlock tLow;
    tLow.addItem(EdgeType::N, 501, 1);
    tLow.addItem(EdgeType::E, 502, 1);
    tLow.addItem(EdgeType::CNW, 503, 1);
    tLow.addItem(EdgeType::DNW, 504, 1);
    reg.registerBorderTemplate(700, tLow);

    BorderBlock bN;
    bN.setTemplateId(700);
    bN.addItem(EdgeType::N, 501, 1);
    bN.addItem(EdgeType::E, 502, 1);
    bN.addItem(EdgeType::CNW, 503, 1);
    bN.addItem(EdgeType::DNE, 505, 1);
    centerPtr->addBorderRule({.block = bN, .outer = false, .targetName = "n_brush"});
    centerPtr->addBorderRule({.block = bN, .outer = false, .targetName = "e_brush"});

    auto nPtr = std::make_unique<GroundBrush>("n_brush", 101, reg);
    nPtr->setZOrder(10);
    nPtr->addGroundItem(101, 10);
    auto ePtr = std::make_unique<GroundBrush>("e_brush", 102, reg);
    ePtr->setZOrder(20);
    ePtr->addGroundItem(102, 10);

    auto *cB = centerPtr.get();
    auto *nB = nPtr.get();
    auto *eB = ePtr.get();
    reg.addBrush(std::move(centerPtr));
    reg.addBrush(std::move(nPtr));
    reg.addBrush(std::move(ePtr));

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    DrawContext cCtx{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(cB)};
    DrawContext nCtx{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(nB)};
    DrawContext eCtx{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(eB)};
    cB->draw(map, map.getOrCreateTile({10, 10, 7}), cCtx);
    nB->draw(map, map.getOrCreateTile({10, 9, 7}), nCtx);
    eB->draw(map, map.getOrCreateTile({11, 10, 7}), eCtx);
    const auto *t = map.getTile({10, 10, 7});
    const auto ids = tileItemIds(t);
    // Merged N+E cluster should produce single diagonal DNE (505) instead of separate 501+502.
    require(std::find(ids.begin(), ids.end(), 505) != ids.end(),
            "clusters sharing templateId must merge into diagonal DNE (505)");

    // Safe eraseFromTile preserves foreign ground items
    auto *foreignTile = map.getTile({10, 9, 7});
    cB->eraseFromTile(*foreignTile);
    require(foreignTile->hasGround() && foreignTile->getGround()->getServerId() == 101,
            "GroundBrush::eraseFromTile must preserve foreign ground item");

    // Inner cluster zOrder = neighborBrush->getZOrder() check:
    // low (z=10) at N emits 601; high (z=30) at S emits 602. With z-order sorting,
    // high renders on top (closer to front) -> 602 before/after check.
    BrushRegistry zReg;
    auto cZPtr = std::make_unique<GroundBrush>("cZ", 200, zReg);
    cZPtr->setZOrder(5);
    cZPtr->addGroundItem(200, 10);
    BorderBlock bLow;
    bLow.setTemplateId(801);
    bLow.addItem(EdgeType::N, 601, 1);
    BorderBlock bHigh;
    bHigh.setTemplateId(802);
    bHigh.addItem(EdgeType::S, 602, 1);
    cZPtr->addBorderRule({.block = bLow, .outer = false, .targetName = "lowN"});
    cZPtr->addBorderRule({.block = bHigh, .outer = false, .targetName = "highS"});
    auto lowNPtr = std::make_unique<GroundBrush>("lowN", 201, zReg);
    lowNPtr->setZOrder(10);
    lowNPtr->addGroundItem(201, 10);
    auto highSPtr = std::make_unique<GroundBrush>("highS", 202, zReg);
    highSPtr->setZOrder(30);
    highSPtr->addGroundItem(202, 10);
    auto *cZ = cZPtr.get();
    auto *lowN = lowNPtr.get();
    auto *highS = highSPtr.get();
    zReg.addBrush(std::move(cZPtr));
    zReg.addBrush(std::move(lowNPtr));
    zReg.addBrush(std::move(highSPtr));
    ChunkedMap zMap;
    zMap.createNew(16, 16, 1098);
    cZ->draw(zMap, zMap.getOrCreateTile({5, 5, 7}), {.brushRegistry = &zReg, .ownerBrushId = zReg.getBrushId(cZ)});
    lowN->draw(zMap, zMap.getOrCreateTile({5, 4, 7}), {.brushRegistry = &zReg, .ownerBrushId = zReg.getBrushId(lowN)});
    highS->draw(zMap, zMap.getOrCreateTile({5, 6, 7}), {.brushRegistry = &zReg, .ownerBrushId = zReg.getBrushId(highS)});
    const auto zIds = tileItemIds(zMap.getTile({5, 5, 7}));
    const auto pos601 = std::find(zIds.begin(), zIds.end(), 601);
    const auto pos602 = std::find(zIds.begin(), zIds.end(), 602);
    require(pos601 != zIds.end() && pos602 != zIds.end() && pos601 < pos602,
            "inner cluster zOrder must order lower-z neighbor (601) before higher-z neighbor (602)");
  }

  // 2. Void optional border placement + cleanup when optional neighbor removed + independent diagonal fallback
  {
    BrushRegistry reg;
    auto optPtr = std::make_unique<GroundBrush>("opt_ground", 300, reg);
    optPtr->setZOrder(50);
    optPtr->addGroundItem(300, 10);
    BorderBlock optBlock;
    optBlock.setTemplateId(901);
    optBlock.addItem(EdgeType::N, 701, 1);
    optPtr->setOptionalBorder(optBlock, false);
    auto *optG = optPtr.get();
    reg.addBrush(std::move(optPtr));

    // Also test independent single-side diagonal fallback: only EdgeType::N defined (no E, no DNE)
    auto diagPtr = std::make_unique<GroundBrush>("diag_c", 310, reg);
    diagPtr->setZOrder(1);
    diagPtr->addGroundItem(310, 10);
    BorderBlock diagBlock;
    diagBlock.setTemplateId(902);
    diagBlock.addItem(EdgeType::N, 711, 1);
    diagPtr->addBorderRule({.block = diagBlock, .outer = false, .targetName = "diag_n"});
    auto diagNPtr = std::make_unique<GroundBrush>("diag_n", 311, reg);
    diagNPtr->setZOrder(20);
    diagNPtr->addGroundItem(311, 10);
    auto *diagC = diagPtr.get();
    auto *diagN = diagNPtr.get();
    reg.addBrush(std::move(diagPtr));
    reg.addBrush(std::move(diagNPtr));

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    optG->draw(map, map.getOrCreateTile({5, 4, 7}), {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(optG)});
    auto *voidTile = map.getOrCreateTile({5, 5, 7});
    voidTile->setOptionalBorder(true);
    optG->rebuildTile(map, {5, 5, 7});
    const auto voidIds = tileItemIds(voidTile);
    require(std::find(voidIds.begin(), voidIds.end(), 701) != voidIds.end(),
            "void tile with optional border must receive optional border item 701");
    optG->eraseFromTile(*map.getTile({5, 4, 7}));
    optG->rebuildTile(map, {5, 5, 7});
    require(!voidTile->hasOptionalBorder() && voidTile->getItemCount() == 0,
            "void tile must clear stale optional border when optional neighbor is removed");

    diagC->draw(map, map.getOrCreateTile({15, 15, 7}), {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(diagC)});
    diagN->draw(map, map.getOrCreateTile({15, 14, 7}), {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(diagN)});
    diagN->draw(map, map.getOrCreateTile({16, 15, 7}), {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(diagN)});
    const auto diagIds = tileItemIds(map.getTile({15, 15, 7}));
    require(std::find(diagIds.begin(), diagIds.end(), 711) != diagIds.end(),
            "independent single-side diagonal fallback must emit N (711) even when E is missing");
  }

  // 3. Cursor-locked Alt-replace (including raw ground lock) & isBorderItemOnAnyBrush
  {
    BrushRegistry reg;
    auto gAPtr = std::make_unique<GroundBrush>("gA", 400, reg);
    gAPtr->addGroundItem(400, 10);
    auto gBPtr = std::make_unique<GroundBrush>("gB", 401, reg);
    gBPtr->addGroundItem(401, 10);
    BorderBlock b401;
    b401.setTemplateId(950);
    b401.addItem(EdgeType::N, 401, 1);
    gBPtr->addBorderRule({.block = b401, .outer = false, .targetName = "gA"});
    auto *gA = gAPtr.get();
    auto *gB = gBPtr.get();
    reg.addBrush(std::move(gAPtr));
    reg.addBrush(std::move(gBPtr));
    require(reg.isRegisteredBorderItem(401),
            "item registered as ground on gB and border on gB must be recognized as border item");

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    Domain::History::HistoryManager hist;
    Services::BrushSettingsService settings;
    settings.setStandardSize(2);
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);

    // Center has raw unbrushed ground 999; neighbor has gA. Alt-replace locks emptyOnly=true -> leaves gA untouched.
    map.getOrCreateTile({10, 10, 7})->setGround(std::make_unique<Item>(999));
    gA->draw(map, map.getOrCreateTile({11, 10, 7}), {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(gA)});
    ::TestHarness::setTestBrush(ctrl, gB);
    ctrl.applyBrush({10, 10, 7}, 0x0004);
    require(map.getTile({11, 10, 7})->getGround()->getServerId() == 400,
            "cursor-locked Alt-replace starting on raw ground must not overwrite brushed ground gA");
  }

  // 4. match_group-only specific case (getRequiredMatchCount() == 1)
  {
    BrushRegistry reg;
    BorderBlock grpBlock;
    grpBlock.setGroup(9);
    grpBlock.addItem(EdgeType::N, 801, 1);
    reg.registerBorderTemplate(910, grpBlock);

    auto ownerPtr = std::make_unique<GroundBrush>("mg_owner", 500, reg);
    ownerPtr->setZOrder(10);
    ownerPtr->addGroundItem(500, 10);
    BorderBlock ruleBlock;
    ruleBlock.setGroup(9);
    ruleBlock.addItem(EdgeType::N, 801, 1);
    SpecificCaseBlock sc;
    sc.addMatchGroup(9, EdgeType::N);
    sc.setDeleteAll(true);
    ruleBlock.addSpecificCase(sc);
    ownerPtr->addBorderRule({.block = ruleBlock, .outer = false, .targetName = "mg_n"});
    auto nPtr = std::make_unique<GroundBrush>("mg_n", 501, reg);
    nPtr->setZOrder(1);
    nPtr->addGroundItem(501, 10);
    auto *owner = ownerPtr.get();
    auto *nb = nPtr.get();
    reg.addBrush(std::move(ownerPtr));
    reg.addBrush(std::move(nPtr));

    ChunkedMap map;
    map.createNew(16, 16, 1098);
    nb->draw(map, map.getOrCreateTile({5, 4, 7}), {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(nb)});
    owner->draw(map, map.getOrCreateTile({5, 5, 7}), {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(owner)});
    const auto ids = tileItemIds(map.getTile({5, 5, 7}));
    require(std::find(ids.begin(), ids.end(), 801) == ids.end(),
            "match_group-only specific case with delete_all must remove group-matched border");
  }

  // 5. GroundFloodFill: connected fill, cap, single undo/redo, autoBorder on & off
  {
    BrushRegistry reg;
    auto g1Ptr = std::make_unique<GroundBrush>("ff_g1", 600, reg);
    g1Ptr->setZOrder(1);
    g1Ptr->addGroundItem(600, 10);
    auto g2Ptr = std::make_unique<GroundBrush>("ff_g2", 601, reg);
    g2Ptr->setZOrder(10);
    g2Ptr->addGroundItem(601, 10);
    BorderBlock bb;
    bb.setTemplateId(960);
    bb.addItem(EdgeType::N, 650, 1);
    g2Ptr->addBorderRule({.block = bb, .outer = false, .targetName = "ff_g1"});
    auto *g1 = g1Ptr.get();
    auto *g2 = g2Ptr.get();
    reg.addBrush(std::move(g1Ptr));
    reg.addBrush(std::move(g2Ptr));

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    for (int x = 1; x <= 4; ++x) {
      g1->draw(map, map.getOrCreateTile({x, 1, 7}), {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(g1)});
    }
    // Contiguous identical unbrushed RAW ground tiles are filled; different RAW ids stay untouched
    map.getOrCreateTile({10, 10, 7})->setGround(std::make_unique<Item>(999));
    map.getOrCreateTile({11, 10, 7})->setGround(std::make_unique<Item>(999));
    map.getOrCreateTile({12, 10, 7})->setGround(std::make_unique<Item>(888));

    Domain::History::HistoryManager hist;
    Services::BrushSettingsService settings;
    settings.setAutoBorder(true);
    AutoborderEngine engine;
    DrawContext ctx{.brushSettings = &settings, .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(g2)};
    Services::Map::Fill::GroundFillStrategy fillStrategy;
    auto runGroundFill = [&](ChunkedMap &targetMap,
                             Domain::History::HistoryManager &targetHist,
                             const GroundBrush &brush,
                             const Position &startPos) {
      Services::Map::Fill::FillContext fillCtx{
          .map = &targetMap,
          .registry = &reg,
          .brushSettings = &settings,
          .autoborderEngine = &engine,
          .brush = &brush,
          .autoBorder = settings.getAutoBorder(),
      };
      auto plan = fillStrategy.plan(fillCtx, startPos, {});
      return fillStrategy.apply(targetMap, targetHist, fillCtx, std::move(plan));
    };

    const auto rawRes = runGroundFill(map, hist, *g2, {10, 10, 7});
    require(rawRes.applied && rawRes.affectedTiles == 2 &&
                map.getTile({10, 10, 7})->getGround()->getServerId() == 601 &&
                map.getTile({11, 10, 7})->getGround()->getServerId() == 601 &&
                map.getTile({12, 10, 7})->getGround()->getServerId() == 888,
            "GroundFillStrategy must fill contiguous identical RAW ground and stop at different RAW id");
    const auto sameRes = runGroundFill(map, hist, *g1, {1, 1, 7});
    require(!sameRes.applied, "GroundFillStrategy must ignore same ground brush");

    auto cappedRaw = Services::Map::planGroundFloodFill(
        map, engine, *g2, {1, 1, 7}, ctx, 2);
    Services::Map::Fill::FillPlan cappedPlan{
        .valid = cappedRaw.valid,
        .capped = cappedRaw.capped,
        .affectedPositions = std::move(cappedRaw.affected_positions),
        .diffs = std::move(cappedRaw.diffs),
        .targetBrushName = g2->getName(),
    };
    const Services::Map::Fill::FillContext cappedCtx{
        .map = &map,
        .registry = &reg,
        .brushSettings = &settings,
        .autoborderEngine = &engine,
        .brush = g2,
        .autoBorder = settings.getAutoBorder(),
    };
    const auto cappedRes =
        fillStrategy.apply(map, hist, cappedCtx, std::move(cappedPlan));
    require(cappedRes.applied && cappedRes.capped && cappedRes.affectedTiles == 2,
            "GroundFloodFill must respect max_tiles cap and set capped=true");
    require(hist.canUndo(), "GroundFloodFill must record single undo op");
    hist.undo(&map, nullptr);
    require(map.getTile({1, 1, 7})->getGround()->getServerId() == 600,
            "GroundFloodFill undo must restore original ground");
    hist.redo(&map, nullptr);
    require(map.getTile({1, 1, 7})->getGround()->getServerId() == 601,
            "GroundFloodFill redo must restore filled ground");

    // autoBorder == false fills directly without border items
    settings.setAutoBorder(false);
    const auto noAutoRes = runGroundFill(map, hist, *g2, {3, 1, 7});
    require(noAutoRes.applied && noAutoRes.affectedTiles == 2,
            "GroundFillStrategy with autoBorder=false must fill remaining connected tiles");
    require(map.getTile({3, 1, 7})->getGround()->getServerId() == 601 &&
                map.getTile({4, 1, 7})->getGround()->getServerId() == 601,
            "GroundFillStrategy with autoBorder=false did not update all target tiles");

    // Bug #2: Enclosed 80x50 (~3,200+ interior tiles) fills cleanly with default max_tiles (no 2048 diamond cutoff)
    ChunkedMap bigMap;
    bigMap.createNew(128, 128, 1098);
    constexpr int32_t xMin = 20, xMax = 99, yMin = 30, yMax = 79;
    for (int32_t y = yMin; y <= yMax; ++y) {
      for (int32_t x = xMin; x <= xMax; ++x) {
        const bool isBorder = (x == xMin || x == xMax || y == yMin || y == yMax);
        GroundBrush *b = isBorder ? g2 : g1;
        b->draw(bigMap, bigMap.getOrCreateTile({x, y, 7}),
                {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(b)});
      }
    }
    Domain::History::HistoryManager bigHist;
    settings.setAutoBorder(false);
    const auto bigRes = runGroundFill(bigMap, bigHist, *g2, {60, 55, 7});
    require(bigRes.applied && !bigRes.capped && bigRes.affectedTiles == 78 * 48,
            "GroundFillStrategy must fill entire 78x48 interior without hitting 2048 diamond cutoff");
    require(bigMap.getTile({xMin + 1, yMin + 1, 7})->getGround()->getServerId() == 601 &&
                bigMap.getTile({xMax - 1, yMax - 1, 7})->getGround()->getServerId() == 601,
            "GroundFloodFill must reach far corners of enclosed region");

    // Bug #3: GroundBrush + Alt starting on unbrushed RAW ground replaces ONLY matching RAW ground id
    ChunkedMap altMap;
    altMap.createNew(16, 16, 1098);
    altMap.getOrCreateTile({1, 1, 7})->setGround(std::make_unique<Item>(999));
    altMap.getOrCreateTile({2, 1, 7})->setGround(std::make_unique<Item>(999));
    altMap.getOrCreateTile({3, 1, 7})->setGround(std::make_unique<Item>(888));
    g1->draw(altMap, altMap.getOrCreateTile({4, 1, 7}),
             {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(g1)});
    altMap.getOrCreateTile({5, 1, 7});
    Domain::History::HistoryManager altHist;
    BrushController altCtrl;
    altCtrl.initialize(&altMap, &altHist, nullptr);
    altCtrl.setBrushRegistry(&reg);
    altCtrl.setBrushSettingsService(&settings);
    settings.setAutoBorder(false);
    ::TestHarness::setTestBrush(altCtrl, g2);
    altCtrl.beginStroke(Modifiers::Alt, false);
    altCtrl.continueStroke({1, 1, 7});
    altCtrl.continueStroke({2, 1, 7});
    altCtrl.continueStroke({3, 1, 7});
    altCtrl.continueStroke({4, 1, 7});
    altCtrl.continueStroke({5, 1, 7});
    altCtrl.endStroke();
    require(altMap.getTile({1, 1, 7})->getGround()->getServerId() == 601 &&
                altMap.getTile({2, 1, 7})->getGround()->getServerId() == 601,
            "GroundBrush+Alt on RAW ground must replace matching RAW ground tiles");
    require(altMap.getTile({3, 1, 7})->getGround()->getServerId() == 888,
            "GroundBrush+Alt on RAW ground must leave different RAW ground untouched");
    require(altMap.getTile({4, 1, 7})->getGround()->getServerId() == 600,
            "GroundBrush+Alt on RAW ground must leave brushed ground untouched");
    require(!altMap.getTile({5, 1, 7})->hasGround(),
            "GroundBrush+Alt on RAW ground must leave empty tile untouched");
  }
}

} // namespace
