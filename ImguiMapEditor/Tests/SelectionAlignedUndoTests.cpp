#include "AlignedBrushTestFixtures.h"
#include "Application/EditorSession.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CopyBuffer.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapInstance.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/ClipboardService.h"
#include "Services/Map/MapEditingService.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <span>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::AppLogic;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Tests::AlignedFixtures;
using MapEditor::Domain::History::HistoryManager;
using MapEditor::Domain::Selection::SelectionEntry;
using MapEditor::Services::ClipboardService;
using MapEditor::Services::MapEditingService;
using MapEditor::Services::Selection::SelectionActions;
using MapEditor::Services::Selection::SelectionService;

struct SelectionAlignedEnv {
  Services::ClientDataService cd;
  BrushSystem bs;
  CarpetBrush *carpet = nullptr;
  CarpetBrush *order1Carpet = nullptr;
  TableBrush *table = nullptr;
  WallBrush *wall = nullptr;
  SelectionSettings selSettings;

  SelectionAlignedEnv() {
    std::vector<ItemDefinition> defs = {makeDef(100, ItemGroup::Ground)};
    for (uint16_t id = 3600; id <= 3608; ++id)
      defs.push_back(makeDef(id, ItemGroup::None, true, 1));
    for (uint16_t id = 3501; id <= 3502; ++id)
      defs.push_back(makeDef(id, ItemGroup::None, true, 1));
    for (uint16_t id = 4001; id <= 4007; ++id) defs.push_back(makeDef(id));
    for (uint16_t id = 1000; id <= 1006; ++id)
      defs.push_back(makeDef(id, ItemGroup::None, true, 2));
    cd.getMutableItemDefinitionStore().setItems(std::move(defs));

    auto &reg = bs.getRegistry();
    reg.setClientDataService(&cd);
    bs.getSettingsService().setAutoBorder(true);

    auto cPtr = makeFullCarpetBrush(reg, "sym_run_carpet", 3600);
    carpet = cPtr.get();
    reg.addBrush(std::move(cPtr));

    auto o1Ptr = std::make_unique<CarpetBrush>("order1_carpet", 0, reg);
    o1Ptr->addAlignedItem(EdgeType::Center, 3501, 10);
    o1Ptr->addAlignedItem(EdgeType::CSW, 3502, 10);
    order1Carpet = o1Ptr.get();
    reg.addBrush(std::move(o1Ptr));

    auto tPtr = makeFullTableBrush(reg, "wood_table", 4001);
    table = tPtr.get();
    reg.addBrush(std::move(tPtr));

    auto wPtr = std::make_unique<WallBrush>("stone_wall", 1000, reg);
    registerBasicWall(*wPtr, 1000);
    wall = wPtr.get();
    reg.addBrush(std::move(wPtr));

    selSettings.borderize_paste = true;
    selSettings.borderize_drag = true;
  }

  DrawContext carpetCtx() {
    auto &reg = bs.getRegistry();
    return {.brushSettings = &bs.getSettingsService(), .clientData = &cd,
            .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(carpet)};
  }

  DrawContext tableCtx() {
    auto &reg = bs.getRegistry();
    return {.brushSettings = &bs.getSettingsService(), .clientData = &cd,
            .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(table)};
  }

  void buildFlatBar(ChunkedMap &m, int32_t bx, int32_t by) {
    for (int32_t y = by - 1; y <= by + 2; ++y)
      for (int32_t x = bx - 1; x <= bx + 7; ++x)
        m.getOrCreateTile({x, y, 7})->emplaceGround(100, cd.getItemTypeByServerId(100));
    const auto ctx = carpetCtx();
    for (int32_t dx = 0; dx <= 6; ++dx)
      carpet->draw(m, m.getTile({bx + dx, by, 7}), ctx);
  }

  void buildLShape(ChunkedMap &m, int32_t bx, int32_t by) {
    buildFlatBar(m, bx, by);
    carpet->draw(m, m.getTile({bx, by + 1, 7}), carpetCtx());
  }
};

void requireRun(const ChunkedMap &m, int32_t bx, int32_t by, int32_t dx0,
                int32_t dx1, uint16_t expId, const char *msg) {
  for (int32_t dx = dx0; dx <= dx1; ++dx) {
    require(tileItemIds(m.getTile({bx + dx, by, 7})) ==
                std::vector<uint16_t>{expId},
            msg);
  }
}

void requireAffectedRun(const std::vector<Position> &affected, int32_t bx,
                        int32_t by, const char *msg) {
  for (int32_t dx = 2; dx <= 5; ++dx) {
    require(std::find(affected.begin(), affected.end(),
                      Position{bx + dx, by, 7}) != affected.end(),
            msg);
  }
}

void testDeleteCutMovePasteRealignmentLegacyMode(SelectionAlignedEnv &env) {
  env.bs.getSettingsService().setCarpetStackMode(false);
  auto &reg = env.bs.getRegistry();

  // 1. Delete rebuilds neighboring Carpet & Table tiles + undo/redo
  {
    auto mapPtr = std::make_unique<ChunkedMap>();
    mapPtr->createNew(64, 64, 1098);
    EditorSession session(std::make_unique<MapInstance>(std::move(mapPtr)), 1,
                          &env.cd);
    session.setBrushSystem(&env.bs);
    auto *m = session.getMap();
    auto &sel = session.getSelectionService();
    auto &hist = session.getHistoryManager();

    const auto cCtx = env.carpetCtx();
    env.carpet->draw(*m, m->getOrCreateTile({4, 5, 7}), cCtx);
    env.carpet->draw(*m, m->getOrCreateTile({5, 5, 7}), cCtx);
    env.carpet->draw(*m, m->getOrCreateTile({5, 6, 7}), cCtx);
    require(getFirstItemId(*m, {5, 5, 7}) == 3607, "Precondition carpet CSW");
    sel.addEntity(SelectionEntry::forItem({5, 6, 7}, 0u, getFirstItemId(*m, {5, 6, 7})));
    session.deleteSelection();
    require(m->getTile({5, 6, 7})->getItemCount() == 0 &&
                getFirstItemId(*m, {5, 5, 7}) == 3600,
            "deleteSelection must rebuild neighbor carpet to Center");
    require(!hist.undo(m, nullptr, &sel).empty() &&
                getFirstItemId(*m, {5, 5, 7}) == 3607 &&
                !hist.redo(m, nullptr, &sel).empty() &&
                getFirstItemId(*m, {5, 5, 7}) == 3600,
            "deleteSelection carpet undo/redo failed");

    const auto tCtx = env.tableCtx();
    for (int32_t x = 10; x <= 12; ++x)
      env.table->draw(*m, m->getOrCreateTile({x, 5, 7}), tCtx);
    sel.clear();
    sel.addEntity(SelectionEntry::forItem({11, 5, 7}, 0u, getFirstItemId(*m, {11, 5, 7})));
    session.deleteSelection();
    require(getFirstItemId(*m, {10, 5, 7}) == 4001 &&
                getFirstItemId(*m, {12, 5, 7}) == 4001 &&
                !hist.undo(m, nullptr, &sel).empty() &&
                getFirstItemId(*m, {10, 5, 7}) == 4005 &&
                getFirstItemId(*m, {11, 5, 7}) == 4006 &&
                getFirstItemId(*m, {12, 5, 7}) == 4004,
            "deleteSelection table rebuild and undo failed");
  }

  // 2. CutOptions using SelectionActions::makeBorderizeCallback + unowned Move/Paste tracking
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    SelectionService sel;
    HistoryManager hist;
    CopyBuffer buf;
    ClipboardService clip(buf);

    const auto tCtx = env.tableCtx();
    for (int32_t x = 10; x <= 12; ++x)
      env.table->draw(map, map.getOrCreateTile({x, 10, 7}), tCtx);
    sel.addEntity(SelectionEntry::forItem({11, 10, 7}, 0u, getFirstItemId(map, {11, 10, 7})));
    std::vector<Position> cutAffected;
    ClipboardService::CutOptions cutOpts;
    cutOpts.borderize_cut = true;
    cutOpts.brush_registry = &reg;
    cutOpts.on_borderize_tiles = SelectionActions::makeBorderizeCallback(
        map, env.bs, &hist, &cutAffected, false);
    require(clip.cut(&map, sel, &hist, &cutAffected, cutOpts) == 1 &&
                getFirstItemId(map, {10, 10, 7}) == 4001 &&
                getFirstItemId(map, {12, 10, 7}) == 4001 &&
                cutAffected.size() >= 9u,
            "CutOptions with makeBorderizeCallback must rebuild table neighbors");
    require(!hist.undo(&map, nullptr, &sel).empty() &&
                getFirstItemId(map, {11, 10, 7}) == 4006 &&
                !hist.redo(&map, nullptr, &sel).empty() &&
                getFirstItemId(map, {10, 10, 7}) == 4001,
            "CutOptions table undo/redo failed");

    // Unowned OTBM carpet, owned order-1 carpet, unowned OTBM table retain selection on Move & Paste
    map.getOrCreateTile({20, 11, 7})->addItem(makeTyped(env.cd, 3600));
    map.getOrCreateTile({19, 11, 7})->addItem(makeTyped(env.cd, 3600));
    map.getOrCreateTile({22, 11, 7})
        ->addItem(makeTyped(env.cd, 3501, reg.getBrushId(env.order1Carpet)));
    map.getOrCreateTile({21, 11, 7})
        ->addItem(makeTyped(env.cd, 3501, reg.getBrushId(env.order1Carpet)));
    map.getOrCreateTile({25, 10, 7})->addItem(makeTyped(env.cd, 4001));

    map.getOrCreateTile({15, 10, 7})->addItem(makeTyped(env.cd, 3600, InvalidBrushId));
    map.getOrCreateTile({17, 10, 7})
        ->addItem(makeTyped(env.cd, 3501, reg.getBrushId(env.order1Carpet)));
    map.getOrCreateTile({19, 10, 7})->addItem(makeTyped(env.cd, 4001, InvalidBrushId));
    sel.clear();
    sel.addEntity(SelectionEntry::forItem({15, 10, 7}, 0u, 3600u));
    sel.addEntity(SelectionEntry::forItem({17, 10, 7}, 0u, 3501u));
    sel.addEntity(SelectionEntry::forItem({19, 10, 7}, 0u, 4001u));

    MapEditingService editor;
    MapEditingService::MoveOptions mvOpts;
    mvOpts.borderize_drag = true;
    mvOpts.brush_registry = &reg;
    mvOpts.on_borderize_tiles = SelectionActions::makeBorderizeCallback(
        map, env.bs, &hist, nullptr, false);
    require(editor.moveItems(&map, sel, hist, 5, 0, 0, mvOpts) &&
                getFirstItemId(map, {20, 10, 7}) == 3607 &&
                sel.isItemSelected({20, 10, 7}, 0) &&
                getFirstItemId(map, {22, 10, 7}) == 3502 &&
                sel.isItemSelected({22, 10, 7}, 0) &&
                getFirstItemId(map, {24, 10, 7}) == 4005 &&
                sel.isItemSelected({24, 10, 7}, 0),
            "Move must retain selection on realigned OTBM Carpet, order-1 Carpet, and OTBM Table");
  }
}

void testStraightRunUndoRedoWithBorderizeHistory(SelectionAlignedEnv &env) {
  env.bs.getSettingsService().setCarpetStackMode(false);
  auto &reg = env.bs.getRegistry();

  // 1. Delete + Cut + Paste via EditorSession on straight run
  {
    auto mapPtr = std::make_unique<ChunkedMap>();
    mapPtr->createNew(64, 64, 1098);
    EditorSession session(std::make_unique<MapInstance>(std::move(mapPtr)), 10,
                          &env.cd);
    session.setBrushSystem(&env.bs);
    session.setSelectionSettings(&env.selSettings);
    std::vector<Position> notified;
    session.setOnTilesMutatedCallback(
        [&](std::span<const Position> pts) { notified.assign(pts.begin(), pts.end()); });
    auto *m = session.getMap();
    auto &sel = session.getSelectionService();

    env.buildLShape(*m, 6, 6);
    sel.addEntity(SelectionEntry::forItem({6, 7, 7}, 0u, getFirstItemId(*m, {6, 7, 7})));
    notified.clear();
    session.deleteSelection();
    requireRun(*m, 6, 6, 0, 5, 3600, "Delete must revert straight run to Center");
    requireAffectedRun(notified, 6, 6, "Delete affected_tiles missing straight run");
    require(!session.undo().empty(), "Undo delete straight run failed");
    requireRun(*m, 6, 6, 1, 5, 3603, "Undo delete must restore straight run S");
    require(!session.redo().empty(), "Redo delete straight run failed");
    requireRun(*m, 6, 6, 0, 5, 3600, "Redo delete must revert straight run");

    CopyBuffer buf;
    ClipboardService clipboard(buf);
    env.buildLShape(*m, 6, 16);
    sel.clear();
    sel.addEntity(SelectionEntry::forItem({6, 17, 7}, 0u, getFirstItemId(*m, {6, 17, 7})));
    std::vector<Position> cutAff;
    require(clipboard.cut(session, &cutAff) == 1, "Session cut L-shape failed");
    requireRun(*m, 6, 16, 0, 5, 3600, "Cut must revert straight run to Center");
    requireAffectedRun(cutAff, 6, 16, "Cut affected_tiles missing straight run");
    require(!session.undo().empty(), "Undo cut straight run failed");
    requireRun(*m, 6, 16, 1, 5, 3603, "Undo cut must restore straight run S");
    require(!session.redo().empty(), "Redo cut straight run failed");

    env.buildFlatBar(*m, 6, 26);
    notified.clear();
    session.startPaste(buf.getTiles(), false);
    session.confirmPaste({6, 27, 7}, false);
    requireRun(*m, 6, 26, 1, 5, 3603, "confirmPaste must propagate straight run S");
    requireAffectedRun(notified, 6, 26, "confirmPaste affected_tiles missing run");
    require(!session.undo().empty(), "Undo paste straight run failed");
    requireRun(*m, 6, 26, 0, 6, 3600, "Undo paste must restore flat bar Center");
    require(!session.redo().empty(), "Redo paste straight run failed");
    requireRun(*m, 6, 26, 1, 5, 3603, "Redo paste must reapply straight run S");
  }

  // 2. MapEditingService::moveItems with SelectionActions::borderizeTiles(..., &hist)
  //    AND makeBorderizeCallback (detaching source L-shape, attaching dest bar)
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    SelectionService sel;
    HistoryManager hist;
    MapEditingService editor;

    env.buildLShape(map, 6, 36);
    env.buildFlatBar(map, 20, 36);
    sel.addEntity(SelectionEntry::forItem({6, 37, 7}, 0u, getFirstItemId(map, {6, 37, 7})));

    std::vector<Position> moveAffected;
    MapEditingService::MoveOptions mvOpts;
    mvOpts.borderize_drag = true;
    mvOpts.brush_registry = &reg;
    mvOpts.out_affected_tiles = &moveAffected;
    mvOpts.on_borderize_tiles = SelectionActions::makeBorderizeCallback(
        map, env.bs, &hist, &moveAffected, false);

    require(editor.moveItems(&map, sel, hist, 14, 0, 0, mvOpts),
            "moveItems across straight runs failed");
    requireRun(map, 6, 36, 0, 5, 3600, "Move detach must revert source run");
    requireRun(map, 20, 36, 1, 5, 3603, "Move attach must update dest run");
    requireAffectedRun(moveAffected, 6, 36, "Move affected missing source run");
    requireAffectedRun(moveAffected, 20, 36, "Move affected missing dest run");

    require(!hist.undo(&map, &env.cd.getItemDefinitionStore(), &sel).empty(),
            "Undo moveItems straight run failed");
    requireRun(map, 6, 36, 1, 5, 3603, "Undo moveItems must restore source run S");
    requireRun(map, 20, 36, 0, 6, 3600, "Undo moveItems must restore dest Center");
    require(!hist.redo(&map, &env.cd.getItemDefinitionStore(), &sel).empty(),
            "Redo moveItems straight run failed");
    requireRun(map, 6, 36, 0, 5, 3600, "Redo moveItems must revert source run");
    requireRun(map, 20, 36, 1, 5, 3603, "Redo moveItems must update dest run");
  }
}

void testDefaultStackModePreservesStackedCarpetsAcrossEdits(
    SelectionAlignedEnv &env) {
  env.bs.getSettingsService().setCarpetStackMode(true);
  auto &reg = env.bs.getRegistry();
  const BrushId cId = reg.getBrushId(env.carpet);

  auto mapPtr = std::make_unique<ChunkedMap>();
  mapPtr->createNew(64, 64, 1098);
  EditorSession session(std::make_unique<MapInstance>(std::move(mapPtr)), 20,
                        &env.cd);
  session.setBrushSystem(&env.bs);
  session.setSelectionSettings(&env.selSettings);
  auto *m = session.getMap();
  auto &sel = session.getSelectionService();
  auto &hist = session.getHistoryManager();

  // Seed stacked carpets at (10,10): [CNW 3605, CSE 3608] and adjacent single carpet at (11,10): [3607].
  // Also place a 2-tile Table chain at (10,14)-(11,14) to confirm tables STILL realign!
  for (int32_t y = 8; y <= 16; ++y)
    for (int32_t x = 8; x <= 18; ++x)
      m->getOrCreateTile({x, y, 7})->emplaceGround(100, env.cd.getItemTypeByServerId(100));

  auto *stackedTile = m->getTile({10, 10, 7});
  stackedTile->addItemDirect(makeTyped(env.cd, 3605, cId));
  stackedTile->addItemDirect(makeTyped(env.cd, 3608, cId));
  m->getTile({11, 10, 7})->addItemDirect(makeTyped(env.cd, 3607, cId));
  const auto tCtx = env.tableCtx();
  env.table->draw(*m, m->getTile({10, 14, 7}), tCtx);
  env.table->draw(*m, m->getTile({11, 14, 7}), tCtx);
  require(getFirstItemId(*m, {10, 14, 7}) == 4005 &&
              getFirstItemId(*m, {11, 14, 7}) == 4004,
          "Table chain precondition");

  // 1. Delete adjacent carpet + table: stacked carpet preserved, table realigns!
  sel.addEntity(SelectionEntry::forItem({11, 10, 7}, 0u, 3607u));
  sel.addEntity(SelectionEntry::forItem({11, 14, 7}, 0u, 4004u));
  session.deleteSelection();
  require(tileItemIds(stackedTile) == std::vector<uint16_t>{3605, 3608},
          "Default stack mode Delete must NOT collapse stacked neighbor carpet");
  require(getFirstItemId(*m, {10, 14, 7}) == 4001,
          "Default stack mode Delete must still realign Table neighbors");
  require(!session.undo().empty() &&
              tileItemIds(stackedTile) == std::vector<uint16_t>{3605, 3608} &&
              getFirstItemId(*m, {10, 14, 7}) == 4005,
          "Undo stack-mode Delete failed");

  // 2. Cut adjacent carpet: stacked carpet preserved + undo
  CopyBuffer buf;
  ClipboardService clip(buf);
  sel.clear();
  sel.addEntity(SelectionEntry::forItem({11, 10, 7}, 0u, 3607u));
  require(clip.cut(session) == 1 &&
              tileItemIds(stackedTile) == std::vector<uint16_t>{3605, 3608},
          "Default stack mode Cut must preserve stacked neighbor carpet");

  // 3. Paste adjacent to stacked carpet: stacked carpet preserved + undo
  session.startPaste(buf.getTiles(), false);
  session.confirmPaste({11, 10, 7}, false);
  require(tileItemIds(stackedTile) == std::vector<uint16_t>{3605, 3608},
          "Default stack mode Paste must preserve stacked neighbor carpet");

  // 4. Move adjacent carpet using makeBorderizeCallback: stacked carpet preserved + undo
  sel.clear();
  sel.addEntity(SelectionEntry::forItem({11, 10, 7}, 0u, 3607u));
  MapEditingService editor;
  MapEditingService::MoveOptions mvOpts;
  mvOpts.borderize_drag = true;
  mvOpts.brush_registry = &reg;
  mvOpts.on_borderize_tiles = SelectionActions::makeBorderizeCallback(
      *m, env.bs, &hist, nullptr, false);
  require(editor.moveItems(m, sel, hist, 1, 0, 0, mvOpts) &&
              tileItemIds(stackedTile) == std::vector<uint16_t>{3605, 3608} &&
              tileItemIds(m->getTile({12, 10, 7})) == std::vector<uint16_t>{3607},
          "Default stack mode Move must preserve stacked carpets without collapsing");
  require(!hist.undo(m, &env.cd.getItemDefinitionStore(), &sel).empty() &&
              tileItemIds(stackedTile) == std::vector<uint16_t>{3605, 3608} &&
              tileItemIds(m->getTile({11, 10, 7})) == std::vector<uint16_t>{3607},
          "Undo stack-mode Move failed");
}

void testRawOwnedAlignedItemsRetainSelectionOnMoveAndPaste(
    SelectionAlignedEnv &env) {
  env.bs.getSettingsService().setCarpetStackMode(false);
  auto &reg = env.bs.getRegistry();

  auto *rawWall = dynamic_cast<RawBrush *>(reg.getOrCreateRAWBrush(1000));
  auto *rawCarpet = dynamic_cast<RawBrush *>(reg.getOrCreateRAWBrush(3600));
  auto *rawTable = dynamic_cast<RawBrush *>(reg.getOrCreateRAWBrush(4001));
  rawWall->setCachedType(env.cd.getItemTypeByServerId(1000));
  rawCarpet->setCachedType(env.cd.getItemTypeByServerId(3600));
  rawTable->setCachedType(env.cd.getItemTypeByServerId(4001));
  const BrushId rwId = reg.getBrushId(rawWall);
  const BrushId rcId = reg.getBrushId(rawCarpet);
  const BrushId rtId = reg.getBrushId(rawTable);

  auto mapPtr = std::make_unique<ChunkedMap>();
  mapPtr->createNew(64, 64, 1098);
  EditorSession session(std::make_unique<MapInstance>(std::move(mapPtr)), 30,
                        &env.cd);
  session.setBrushSystem(&env.bs);
  session.setSelectionSettings(&env.selSettings);
  auto &map = *session.getMap();
  auto &sel = session.getSelectionService();
  auto &hist = session.getHistoryManager();
  MapEditingService editor;

  // Move anchors: Walls at (19,10)+(21,10) make (20,10) realign 1000->1001 (Horiz);
  // Carpet at (23,11)+(22,11) makes (23,10) realign 3600->3607 (CSW);
  // Table at (27,20) makes (26,20) realign 4001->4005 (West).
  map.getOrCreateTile({19, 10, 7})->addItem(makeTyped(env.cd, 1000, rwId));
  map.getOrCreateTile({21, 10, 7})->addItem(makeTyped(env.cd, 1000, rwId));
  map.getOrCreateTile({23, 11, 7})->addItem(makeTyped(env.cd, 3600, rcId));
  map.getOrCreateTile({22, 11, 7})->addItem(makeTyped(env.cd, 3600, rcId));
  map.getOrCreateTile({27, 20, 7})->addItem(makeTyped(env.cd, 4001, rtId));

  map.getOrCreateTile({15, 10, 7})->addItem(makeTyped(env.cd, 1000, rwId));
  map.getOrCreateTile({18, 10, 7})->addItem(makeTyped(env.cd, 3600, rcId));
  map.getOrCreateTile({21, 20, 7})->addItem(makeTyped(env.cd, 4001, rtId));

  sel.addEntity(SelectionEntry::forItem({15, 10, 7}, 0u, 1000u));
  sel.addEntity(SelectionEntry::forItem({18, 10, 7}, 0u, 3600u));
  sel.addEntity(SelectionEntry::forItem({21, 20, 7}, 0u, 4001u));

  MapEditingService::MoveOptions mvOpts;
  mvOpts.borderize_drag = true;
  mvOpts.brush_registry = &reg;
  mvOpts.on_borderize_tiles = SelectionActions::makeBorderizeCallback(
      map, env.bs, &hist, nullptr, false);
  require(editor.moveItems(&map, sel, hist, 5, 0, 0, mvOpts),
          "Move of Raw-owned Wall/Carpet/Table failed");
  require(getFirstItemId(map, {20, 10, 7}) == 1001 &&
              sel.isItemSelected({20, 10, 7}, 0),
          "Raw-owned Wall must realign and retain selection after Move");
  require(getFirstItemId(map, {23, 10, 7}) == 3607 &&
              sel.isItemSelected({23, 10, 7}, 0),
          "Raw-owned Carpet must realign and retain selection after Move");
  require(getFirstItemId(map, {26, 20, 7}) == 4005 &&
              sel.isItemSelected({26, 20, 7}, 0),
          "Raw-owned Table must realign and retain selection after Move");

  // Paste anchors at (35,30) for Wall, (38,30) for Carpet, (41,30) for Table
  map.getOrCreateTile({34, 30, 7})->addItem(makeTyped(env.cd, 1000, rwId));
  map.getOrCreateTile({36, 30, 7})->addItem(makeTyped(env.cd, 1000, rwId));
  map.getOrCreateTile({38, 31, 7})->addItem(makeTyped(env.cd, 3600, rcId));
  map.getOrCreateTile({37, 31, 7})->addItem(makeTyped(env.cd, 3600, rcId));
  map.getOrCreateTile({42, 30, 7})->addItem(makeTyped(env.cd, 4001, rtId));

  map.getOrCreateTile({2, 30, 7})->addItem(makeTyped(env.cd, 1000, rwId));
  map.getOrCreateTile({5, 30, 7})->addItem(makeTyped(env.cd, 3600, rcId));
  map.getOrCreateTile({8, 30, 7})->addItem(makeTyped(env.cd, 4001, rtId));
  sel.clear();
  sel.addEntity(SelectionEntry::forItem({2, 30, 7}, 0u, 1000u));
  sel.addEntity(SelectionEntry::forItem({5, 30, 7}, 0u, 3600u));
  sel.addEntity(SelectionEntry::forItem({8, 30, 7}, 0u, 4001u));

  CopyBuffer copyBuf;
  ClipboardService clip(copyBuf);
  require(clip.copy(session) == 3, "Copy of 3 Raw-owned aligned items failed");
  require(clip.paste(session) == 3,
          "Start paste of 3 Raw-owned aligned items failed");
  session.confirmPaste({35, 30, 7}, false);
  require(getFirstItemId(map, {35, 30, 7}) == 1001 &&
              sel.isItemSelected({35, 30, 7}, 0),
          "Raw-owned Wall must realign and retain selection after Paste");
  require(getFirstItemId(map, {38, 30, 7}) == 3607 &&
              sel.isItemSelected({38, 30, 7}, 0),
          "Raw-owned Carpet must realign and retain selection after Paste");
  require(getFirstItemId(map, {41, 30, 7}) == 4005 &&
              sel.isItemSelected({41, 30, 7}, 0),
          "Raw-owned Table must realign and retain selection after Paste");
}

} // namespace

TME_TEST_MAIN(SelectionAlignedUndoTests) {
  try {
    SelectionAlignedEnv env;
    testDeleteCutMovePasteRealignmentLegacyMode(env);
    testStraightRunUndoRedoWithBorderizeHistory(env);
    testDefaultStackModePreservesStackedCarpetsAcrossEdits(env);
    testRawOwnedAlignedItemsRetainSelectionOnMoveAndPaste(env);
    std::cout << "SelectionAlignedUndoTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SelectionAlignedUndoTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
