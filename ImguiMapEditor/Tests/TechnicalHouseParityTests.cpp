#include "Application/EditorSession.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CopyBuffer.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/HouseMetrics.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/MapInstance.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "IO/HouseXmlReader.h"
#include "IO/HouseXmlWriter.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ClipboardService.h"
#include "Services/ConfigService.h"
#include "Services/Map/MapCleanupService.h"
#include "Services/Map/MapEditingService.h"
#include "Services/MapMergeService.h"
#include "Tests/FeedbackTestSupport.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/IPreviewProvider.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/TestEntry.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace MapEditor;
using namespace MapEditor::AppLogic;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using MapEditor::Domain::Selection::SelectionEntry;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Preview;
using namespace MapEditor::Services::Selection;
namespace fs = std::filesystem;

void require(bool cond, const char *msg) {
  if (!cond) throw std::runtime_error(msg);
}

struct Fixtures {
  ItemDefinitionStore store;
  const ItemType *ground = nullptr, *moveable = nullptr, *fixed = nullptr,
                 *door = nullptr;
  Fixtures() {
    ItemType g, m, f, d;
    g.server_id = g.client_id = 100; g.group = ItemGroup::Ground;
    m.server_id = m.client_id = 200; m.flags = ItemFlag::Moveable;
    f.server_id = f.client_id = 201; f.flags = ItemFlag::Unpassable;
    d.server_id = d.client_id = 300; d.item_type = ItemTypeEnum::Door;
    store.setItems({g, m, f, d});
    ground = store.getItemTypeByServerId(100);
    moveable = store.getItemTypeByServerId(200);
    fixed = store.getItemTypeByServerId(201);
    door = store.getItemTypeByServerId(300);
  }
};

Tile *putGround(ChunkedMap &map, const Fixtures &fx, const Position &pos) {
  Tile *t = map.getOrCreateTile(pos);
  auto g = std::make_unique<Item>(100);
  g->setType(fx.ground);
  t->setGround(std::move(g));
  return t;
}

Tile *putHouseTile(ChunkedMap &map, const Fixtures &fx, const Position &pos,
                   uint32_t houseId, TileFlag extra = TileFlag::None) {
  Tile *t = putGround(map, fx, pos);
  t->setHouseId(houseId);
  t->setFlags(TileFlag::ProtectionZone | extra);
  if (map.getHouse(houseId)) map.addHouseTile(houseId, pos);
  return t;
}

Item *addItem(Tile &tile, uint16_t sid, const ItemType *type) {
  auto item = std::make_unique<Item>(sid);
  item->setType(type);
  Item *raw = item.get();
  tile.addItemDirect(std::move(item));
  return raw;
}

bool hasPos(const std::vector<Position> &list, const Position &p) {
  return std::find(list.begin(), list.end(), p) != list.end();
}

std::string readText(const fs::path &path) {
  std::ifstream ifs(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(ifs)),
                     std::istreambuf_iterator<char>());
}

void recordHouseBefore(HistoryManager &hist, ChunkedMap &map, uint32_t id) {
  hist.recordHouseBefore(&map, id);
  for (const auto &pos : map.collectHouseTilePositions(id))
    hist.recordTileBefore(pos, map.getTile(pos));
}

struct TestEnv {
  ChunkedMap map;
  HistoryManager hist;
  BrushRegistry reg;
  BrushSettingsService settings;
  BrushController bc;
  TestEnv() {
    map.createNew(64, 64, 1098, 2, 3, 57);
    bc.setBrushRegistry(&reg);
    bc.setBrushSettingsService(&settings);
    bc.initialize(&map, &hist, nullptr);
    settings.setExactBrushSize(true);
    settings.setBrushSizeAxes(1, 1);
  }
};

std::unique_ptr<ChunkedMap> makeCanaryMap() {
  auto m = std::make_unique<ChunkedMap>();
  m->createNew(64, 64, 1525, 5, 0, 0);
  m->setZoneStore(std::make_unique<CanaryZoneStore>());
  return m;
}

void testHouseBrushParity(const Fixtures &fx) {
  TestEnv env;
  auto &[map, hist, reg, settings, bc] = env;
  for (uint32_t id : {1u, 2u, 3u}) map.addHouse(std::make_unique<House>(id));
  // 1. HOUSE_BRUSH_REMOVE_ITEMS default=false vs true + ConfigService persistence
  require(!settings.getHouseBrushRemoveItems(), "remove_items default must be false");
  const Position pItems{10, 10, 7};
  Tile *tItems = putGround(map, fx, pItems);
  addItem(*tItems, 200, fx.moveable);
  addItem(*tItems, 201, fx.fixed);
  bc.getHouseBrush()->setHouseId(1);
  ::TestHarness::setTestBrush(bc, bc.getHouseBrush());
  require(bc.applyBrush(pItems) && tItems->hasGround() && tItems->getItemCount() == 2,
          "remove_items=false must preserve moveable and fixed items");
  settings.setHouseBrushRemoveItems(true);
  require(bc.applyBrush(pItems) && tItems->hasGround() && tItems->getItemCount() == 1 &&
              tItems->getItem(0)->getServerId() == 201,
          "remove_items=true must strip moveable non-ground items only");
  const fs::path cfgPath = fs::temp_directory_path() / "tme_house_cfg.toml";
  {
    ConfigService outCfg, inCfg;
    outCfg.setConfigPath(cfgPath);
    settings.saveToConfig(outCfg);
    require(outCfg.save(), "ConfigService save failed");
    inCfg.setConfigPath(cfgPath);
    BrushSettingsService reloaded;
    require(inCfg.load(), "ConfigService load failed");
    reloaded.loadFromConfig(inCfg);
    require(reloaded.getHouseBrushRemoveItems(), "remove_items did not persist");
  }
  fs::remove(cfgPath);
  settings.setHouseBrushRemoveItems(false);
  // 2. AUTO_ASSIGN_DOORID draw, cross-house repaint, 255-full fallback, undraw
  settings.setAutoAssignDoorId(true);
  const Position pD1{12, 10, 7}, pD2{13, 10, 7}, pFull{15, 10, 7};
  Tile *tD1 = putGround(map, fx, pD1), *tD2 = putGround(map, fx, pD2);
  addItem(*tD1, 300, fx.door);
  addItem(*tD2, 300, fx.door);
  bc.getHouseBrush()->setHouseId(1);
  require(bc.applyBrush(pD1) && bc.applyBrush(pD2) &&
              tD1->getItem(0)->getDoorId() == 1 && tD2->getItem(0)->getDoorId() == 2,
          "AUTO_ASSIGN_DOORID must assign sequential IDs 1 and 2");
  bc.getHouseBrush()->setHouseId(2);
  require(bc.applyBrush(pD1) && bc.applyBrush(pD2) &&
              tD1->getItem(0)->getDoorId() == 1 && tD2->getItem(0)->getDoorId() == 2,
          "Cross-house repaint must assign unique IDs in target house");
  Tile *tFull = putHouseTile(map, fx, pFull, 3);
  for (uint32_t did = 1; did <= 255; ++did) addItem(*tFull, 300, fx.door)->setDoorId(did);
  require(findEmptyHouseDoorId(map, *map.getHouse(3)) == 255, "Full 1..255 must return 255");
  // 3. Cross-house undraw clears door_id & preserves non-house PZ
  bc.getHouseBrush()->setHouseId(1);
  require(bc.eraseBrush(pD1) && tD1->getHouseId() == 0 &&
              !tD1->hasFlag(TileFlag::ProtectionZone) && tD1->getItem(0)->getDoorId() == 0,
          "Cross-house undraw must clear house, PZ, and door_id");
  const Position pPz{16, 10, 7};
  Tile *tPz = putGround(map, fx, pPz);
  tPz->addFlag(TileFlag::ProtectionZone);
  const uint32_t revPz = map.getRevision();
  require(!bc.eraseBrush(pPz) && tPz->hasFlag(TileFlag::ProtectionZone) &&
              map.getRevision() == revPz,
          "HouseBrush undraw must preserve non-house PZ without dirtying");
  // 4. houseId==0 no-op guard & preview is_invalid
  bc.getHouseBrush()->setHouseId(0);
  const uint32_t revZero = map.getRevision();
  require(!bc.applyBrush({18, 10, 7}) && map.getRevision() == revZero,
          "houseId==0 draw must no-op without dirtying map");
  BrushPreviewFactory factory;
  auto prev = factory.createProvider(bc.getHouseBrush(), &settings, &map, &reg, nullptr);
  require(prev != nullptr, "HouseBrush preview provider missing");
  prev->updateCursorPosition({18, 10, 7});
  prev->prepare();
  require(!prev->getTiles().empty() && prev->getTiles()[0].is_invalid,
          "HouseBrush preview must report is_invalid when houseId==0");
  // 5. Shift-drag 2x2 rect + repaint House 1 -> House 2 + undo/redo
  for (int y = 20; y <= 21; ++y)
    for (int x = 20; x <= 21; ++x) putGround(map, fx, {x, y, 7});
  auto dragRect = [&](uint32_t hid) {
    bc.getHouseBrush()->setHouseId(hid);
    bc.beginStroke(Modifiers::Shift, false);
    bc.continueStroke({20, 20, 7});
    bc.continueStroke({21, 21, 7});
    return bc.endStroke(false);
  };
  require(dragRect(1) && computeHouseFloorSummary(map, *map.getHouse(1), 7).tile_count >= 4,
          "Shift-drag rect House 1 failed");
  const size_t h1Sqm = computeHouseWalkableSize(map, *map.getHouse(1));
  const size_t h2Sqm = computeHouseWalkableSize(map, *map.getHouse(2));
  require(dragRect(2) && computeHouseWalkableSize(map, *map.getHouse(1)) == h1Sqm - 4 &&
              computeHouseWalkableSize(map, *map.getHouse(2)) == h2Sqm + 4,
          "Shift-drag repaint House 1 -> House 2 did not sync House::tiles/SQM");
  require(!hist.undo(&map, &fx.store).empty() &&
              computeHouseWalkableSize(map, *map.getHouse(1)) == h1Sqm &&
              computeHouseWalkableSize(map, *map.getHouse(2)) == h2Sqm &&
              !hist.redo(&map, &fx.store).empty() &&
              computeHouseWalkableSize(map, *map.getHouse(2)) == h2Sqm + 4,
          "Undo/redo rect repaint did not sync House::tiles/SQM");
  std::cout << "[PASS] HouseBrush settings, doors, undraw, preview, and rect\n";
}

void testHouseExitParity(const Fixtures &fx) {
  TestEnv env;
  auto &[map, hist, reg, settings, bc] = env;
  (void)reg; (void)settings;
  std::vector<Position> lastMutated;
  bc.setTilesMutatedCallback([&](const std::vector<Position> &p) { lastMutated = p; });
  for (uint32_t id : {1u, 2u}) map.addHouse(std::make_unique<House>(id));
  const Position p1{10, 10, 7}, p2{11, 10, 7}, pOther{12, 10, 7};
  for (const auto &p : {p1, p2, pOther}) putGround(map, fx, p);
  auto *eb = bc.getHouseExitBrush();
  require(!eb->canSmear(), "HouseExitBrush::canSmear must be false");
  eb->setHouseId(999);
  require(eb->diagnoseDraw(map, p1) == HouseExitRejectReason::HouseNotFound,
          "diagnoseDraw must return HouseNotFound for missing house");

  // First exit undo restores {0,0,0} and clears tile exit ID
  eb->setHouseId(1);
  ::TestHarness::setTestBrush(bc, bc.getHouseExitBrush());
  require(bc.applyBrush(p1) && !hist.undo(&map, &fx.store).empty() &&
              map.getHouse(1)->entry_position == Position{} &&
              !map.getTile(p1)->hasHouseExit(1),
          "Undo first exit must restore {0,0,0} and clear tile exit ID");
  // Relocation notifies both oldPos & newPos + HistoryEntry::getAffectedPositions
  require(bc.applyBrush(p1), "Re-place exit p1 failed");
  lastMutated.clear();
  require(bc.applyBrush(p2) && hasPos(lastMutated, p1) && hasPos(lastMutated, p2),
          "Exit relocation must notify both oldPos and newPos");
  std::vector<Position> undoAffected;
  require(!hist.undo(&map, &fx.store, nullptr, &undoAffected).empty() &&
              hasPos(undoAffected, p1) && hasPos(undoAffected, p2),
          "Undo exit relocation affectedPositions must include oldPos and newPos");
  // Shared multi-house exit XML round-trip, changeHouseId, cleanAndRemoveHouse
  eb->setHouseId(2);
  require(bc.applyBrush(p1) && map.getTile(p1)->hasHouseExit(1) &&
              map.getTile(p1)->hasHouseExit(2),
          "Shared exit must hold both house IDs");
  const fs::path xmlPath = fs::temp_directory_path() / "tme_shared_exits.xml";
  require(IO::HouseXmlWriter::write(xmlPath, map,
                                    IO::HouseWriteOptions{.omit_zero_tile_houses = false})
              .success,
          "HouseXmlWriter failed");
  ChunkedMap xmlMap;
  xmlMap.createNew(64, 64, 1098, 2, 3, 57);
  putGround(xmlMap, fx, p1);
  require(IO::HouseXmlReader::read(xmlPath, xmlMap).success, "HouseXmlReader failed");
  fs::remove(xmlPath);
  require(xmlMap.getTile(p1)->hasHouseExit(1) && xmlMap.getTile(p1)->hasHouseExit(2),
          "Shared exits did not round-trip through XML");
  hist.beginOperation("Change shared house id", ActionType::Properties);
  recordHouseBefore(hist, map, 1);
  hist.recordHouseBefore(&map, 10);
  require(map.changeHouseId(1, 10), "changeHouseId failed");
  hist.endOperation(&map);
  require(map.getTile(p1)->hasHouseExit(10) && map.getTile(p1)->hasHouseExit(2) &&
              !map.getTile(p1)->hasHouseExit(1) && !hist.undo(&map, &fx.store).empty() &&
              map.getTile(p1)->hasHouseExit(1) && map.getTile(p1)->hasHouseExit(2),
          "changeHouseId + undo failed on shared exit");
  hist.beginOperation("Delete shared house", ActionType::Delete);
  recordHouseBefore(hist, map, 1);
  require(map.cleanAndRemoveHouse(1), "cleanAndRemoveHouse failed");
  hist.endOperation(&map);
  require(!map.getTile(p1)->hasHouseExit(1) && map.getTile(p1)->hasHouseExit(2) &&
              !hist.undo(&map, &fx.store).empty() &&
              map.getTile(p1)->hasHouseExit(1) && map.getTile(p1)->hasHouseExit(2),
          "cleanAndRemoveHouse + undo failed on shared exit");
  // Stale exit cleanup via undraw + no-op undraw guard
  map.getTile(pOther)->addHouseExitId(777);
  map.getTile(pOther)->addHouseExitId(1);
  eb->setHouseId(777);
  require(bc.eraseBrush(pOther) && !map.getTile(pOther)->hasHouseExit(777),
          "undraw must clean missing-house exit ID");
  eb->setHouseId(1);
  require(bc.eraseBrush(pOther) && !map.getTile(pOther)->hasHouseExit(1) &&
              map.getHouse(1)->entry_position == p1,
          "undraw stale exit must not clear real house exit");
  const uint32_t revNoop = map.getRevision();
  require(!bc.eraseBrush(pOther) && map.getRevision() == revNoop,
          "No-op exit undraw must return false without bumping revision");
  std::cout << "[PASS] HouseExitBrush diagnostics, shared exits, undraw, and undo\n";
}

void testHouseMetadataCleanupAndBeds(const Fixtures &fx) {
  // 1. EditorSession::deleteSelection clears flags, house, House::tiles, and zones
  {
    auto owned = makeCanaryMap();
    auto *map = owned.get();
    auto *zs = map->getCanaryZoneStore();
    const uint16_t zid = zs->createZone("Arena");
    map->addHouse(std::make_unique<House>(1));
    const Position p{10, 10, 7};
    Tile *t = putHouseTile(*map, fx, p, 1, TileFlag::NoLogout);
    zs->addZoneId(p, zid);
    EditorSession session(std::make_unique<MapInstance>(std::move(owned)), 1);
    session.getSelectionService().selectTile(map, p);
    session.deleteSelection();
    require(!t->hasGround() && t->getFlags() == TileFlag::None && t->getHouseId() == 0 &&
                map->getHouse(1)->tiles.empty() && !zs->hasDataAt(p),
            "deleteSelection must clear flags, house, House::tiles, and zones");
    require(!session.undo().empty() && t->hasGround() && t->getHouseId() == 1 &&
                t->hasFlag(TileFlag::NoLogout) && hasPos(map->getHouse(1)->tiles, p) &&
                zs->hasZoneId(p, zid) && !session.redo().empty() &&
                t->getHouseId() == 0 && map->getHouse(1)->tiles.empty() && !zs->hasDataAt(p),
            "Undo/redo deleteSelection did not sync flags, house, and zones");
  }
  // 2. ClipboardService copy/cut/paste/replace + cross-tab paste + moveItems
  {
    auto mapPtr = makeCanaryMap();
    EditorSession session(std::make_unique<MapInstance>(std::move(mapPtr)), 2);
    auto &map = *session.getMap();
    auto *zs = map.getCanaryZoneStore();
    const uint16_t zid = zs->createZone("Keep");
    map.addHouse(std::make_unique<House>(1));
    const Position pSrc{10, 10, 7}, pDst{14, 10, 7};
    Tile *st = putHouseTile(map, fx, pSrc, 1);
    addItem(*st, 200, fx.moveable);
    auto &sel = session.getSelectionService();
    auto &hist = session.getHistoryManager();
    CopyBuffer buf;
    ClipboardService clip(buf);
    sel.selectTile(&map, pSrc);
    require(clip.copy(session) == 1 && clip.paste(session) == 1,
            "Same-map copy/paste start failed");
    session.confirmPaste(pDst, false);
    require(map.getTile(pDst) != nullptr &&
                map.getTile(pDst)->getHouseId() == 1 &&
                hasPos(map.getHouse(1)->tiles, pDst),
            "Same-map copy/paste must preserve house_id and sync House::tiles");
    auto otherMapPtr = std::make_unique<ChunkedMap>();
    otherMapPtr->createNew(64, 64, 1098, 2, 3, 57);
    EditorSession otherSession(
        std::make_unique<MapInstance>(std::move(otherMapPtr)), 3);
    require(clip.paste(otherSession) == 1, "Cross-tab paste start failed");
    otherSession.confirmPaste({5, 5, 7}, false);
    require(otherSession.getMap()->getTile({5, 5, 7}) != nullptr &&
                otherSession.getMap()->getTile({5, 5, 7})->getHouseId() == 0,
            "Cross-tab paste must not leak orphan house_id");
    sel.clear();
    sel.addEntity(SelectionEntry::forItem(pSrc, 0u, 200u));
    require(clip.copy(session) == 1 && clip.paste(session) == 1,
            "Replace copy/paste start failed");
    session.confirmPaste(pDst, true);
    require(map.getTile(pDst) != nullptr &&
                map.getTile(pDst)->getHouseId() == 0 &&
                !hasPos(map.getHouse(1)->tiles, pDst),
            "Replace paste must detach destination from House::tiles");
    sel.clear(); sel.addEntity(SelectionEntry::forGround(pSrc, 100u));
    require(clip.cut(&map, sel, &hist) == 1 && st->getHouseId() == 0 &&
                !hasPos(map.getHouse(1)->tiles, pSrc) &&
                !hist.undo(&map, &fx.store, &sel).empty() && st->getHouseId() == 1 &&
                hasPos(map.getHouse(1)->tiles, pSrc),
            "Ground cut + undo did not sync House::tiles");
    MapEditingService editor;
    sel.clear(); sel.addEntity(SelectionEntry::forGround(pSrc, 100u));
    require(editor.moveItems(&map, sel, hist, 2, 0, 0) && st->getHouseId() == 0 &&
                !hasPos(map.getHouse(1)->tiles, pSrc) &&
                map.getTile({12, 10, 7})->getHouseId() == 1 &&
                hasPos(map.getHouse(1)->tiles, {12, 10, 7}),
            "moveItems did not sync House::tiles");
    const Position pS{20, 10, 7}, pD{22, 10, 7};
    Tile *sTile = map.getOrCreateTile(pS);
    addItem(*sTile, 100, fx.ground);
    sTile->setHouseId(1); sTile->addFlag(TileFlag::ProtectionZone);
    map.addHouseTile(1, pS); zs->addZoneId(pS, zid);
    sel.clear(); sel.addEntity(SelectionEntry::forItem(pS, 0u, 100u));
    require(editor.moveItems(&map, sel, hist, 2, 0, 0) &&
                map.getTile(pD)->getHouseId() == 1 && hasPos(map.getHouse(1)->tiles, pD) &&
                !hasPos(map.getHouse(1)->tiles, pS) &&
                zs->hasZoneId(pD, zid) && !zs->hasDataAt(pS),
            "Stacked ground item move must transfer house and zone metadata");
    // Moving stacked ground item while source keeps unselected ground_ preserves source metadata
    const Position pKeep{24, 10, 7}, pKeepDst{26, 10, 7};
    Tile *keepTile = putHouseTile(map, fx, pKeep, 1, TileFlag::NoLogout);
    addItem(*keepTile, 100, fx.ground);
    zs->addZoneId(pKeep, zid);
    sel.clear(); sel.addEntity(SelectionEntry::forItem(pKeep, 0u, 100u));
    require(editor.moveItems(&map, sel, hist, 2, 0, 0) &&
                keepTile->hasGround() && keepTile->getHouseId() == 1 &&
                keepTile->hasFlag(TileFlag::ProtectionZone) &&
                keepTile->hasFlag(TileFlag::NoLogout) &&
                hasPos(map.getHouse(1)->tiles, pKeep) && zs->hasZoneId(pKeep, zid) &&
                map.getTile(pKeepDst)->getHouseId() == 0 &&
                map.getTile(pKeepDst)->getFlags() == TileFlag::None &&
                !zs->hasDataAt(pKeepDst),
            "Stacked ground move must preserve source metadata when ground_ stays");
  }
  // 3. MapMergeService::merge strips orphan house/exits & detaches overwritten target
  {
    auto dstOwned = std::make_unique<ChunkedMap>();
    dstOwned->createNew(64, 64, 1098, 2, 3, 57);
    auto *dstMap = dstOwned.get();
    auto h1 = std::make_unique<House>(1);
    h1->entry_position = Position{21, 20, 7};
    dstMap->addHouse(std::move(h1));
    putHouseTile(*dstMap, fx, {20, 20, 7}, 1);
    putGround(*dstMap, fx, {21, 20, 7})->addHouseExitId(1);
    ChunkedMap srcMap;
    srcMap.createNew(16, 16, 1098, 2, 3, 57);
    putGround(srcMap, fx, {0, 0, 7})->setHouseId(5);
    putGround(srcMap, fx, {1, 0, 7})->addHouseExitId(5);
    EditorSession session(std::make_unique<MapInstance>(std::move(dstOwned)), 2);
    const auto res = TestSupport::runMergeForTest(session, srcMap, {{20, 20, 0}, true});
    require(res.success && res.tiles_merged == 2 &&
                dstMap->getTile({20, 20, 7})->getHouseId() == 0 &&
                !dstMap->getTile({21, 20, 7})->isHouseExit() &&
                dstMap->getHouse(1)->tiles.empty() &&
                dstMap->getHouse(1)->entry_position == Position{},
            "MapMergeService must strip orphan houses/exits & detach overwritten target");
  }
  // 4. MapCleanupService::createCleanupTask(InvalidHouses) (Decision #2 Option A + P0-09 0-tile houses)
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098, 2, 3, 57);
    auto h0 = std::make_unique<House>(1);
    h0->town_id = 0;
    h0->addTile({31, 30, 7});
    map.addHouse(std::move(h0));
    auto hEmpty = std::make_unique<House>(2);
    hEmpty->entry_position = Position{33, 30, 7};
    map.addHouse(std::move(hEmpty));
    auto hAllStale = std::make_unique<House>(3);
    hAllStale->addTile({34, 30, 7});
    map.addHouse(std::move(hAllStale));
    Tile *tv = putHouseTile(map, fx, {30, 30, 7}, 1);
    Tile *to = putHouseTile(map, fx, {32, 30, 7}, 888);
    to->addHouseExitId(888);
    Tile *tExit = putGround(map, fx, {33, 30, 7});
    tExit->addHouseExitId(2);
    auto cres_ptr = std::make_shared<CleanupResult>();
    auto task = MapCleanupService::createCleanupTask({
        .kind = MapCleanupKind::InvalidHouses,
        .map = &map,
        .result = cres_ptr,
    });
    require(Core::Jobs::runTaskSynchronously(*task) ==
                Core::Jobs::TaskStepStatus::Completed,
            "MapCleanupKind::InvalidHouses task failed to complete");
    const auto &cres = *cres_ptr;
    require(cres.items_removed == 5 && map.getHouse(1) != nullptr &&
                map.getHouse(1)->town_id == 0 && map.getHouse(1)->tiles.size() == 1 &&
                map.getHouse(2) == nullptr && map.getHouse(3) == nullptr &&
                !tExit->isHouseExit() &&
                tv->getHouseId() == 1 && to->getHouseId() == 0 &&
                !to->hasFlag(TileFlag::ProtectionZone) && !to->isHouseExit(),
            "MapCleanupKind::InvalidHouses failed Decision #2 Option A + P0-09 0-tile house removal");
  }
  // 4b. FlagBrush mutual exclusion, HouseBrush Refresh clearing (P1-11, P2-07),
  //     and MapCleanupService deprecated/house predicates & Refresh cleanup (P0-14, P0-15)
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098, 2, 3, 57);
    ClientDataService cd;
    ItemType g{}, mv{}, fix{}, bed{}, trash{}, dep{}, bag{};
    g.server_id = g.client_id = 100; g.group = ItemGroup::Ground;
    mv.server_id = mv.client_id = 200; mv.flags = ItemFlag::Moveable;
    fix.server_id = fix.client_id = 201; fix.flags = ItemFlag::Unpassable;
    bed.server_id = bed.client_id = 202; bed.item_type = ItemTypeEnum::Bed;
    trash.server_id = trash.client_id = 203; trash.item_type = ItemTypeEnum::TrashHolder;
    dep.server_id = dep.client_id = 204; dep.group = ItemGroup::Deprecated;
    bag.server_id = bag.client_id = 205; bag.group = ItemGroup::Container; bag.item_type = ItemTypeEnum::Container;
    cd.getMutableItemDefinitionStore().setItems({g, mv, fix, bed, trash, dep, bag});

    const auto *gT = cd.getItemTypeByServerId(100);
    const auto *mvT = cd.getItemTypeByServerId(200);
    const auto *fixT = cd.getItemTypeByServerId(201);
    const auto *bedT = cd.getItemTypeByServerId(202);
    const auto *trashT = cd.getItemTypeByServerId(203);
    const auto *depT = cd.getItemTypeByServerId(204);
    const auto *bagT = cd.getItemTypeByServerId(205);

    // Pure predicates shared with Wave 3 MapParityValidator
    require(MapCleanupService::isItemDeprecated(depT) &&
                !MapCleanupService::isItemDeprecated(fixT) &&
                MapCleanupService::isInvalidOrDeprecatedItem(nullptr, false) &&
                MapCleanupService::isInvalidOrDeprecatedItem(depT, true) &&
                !MapCleanupService::isInvalidOrDeprecatedItem(depT, false),
            "MapCleanupService deprecated predicates mismatch");
    const HouseTilePolicy tfsPol = HouseTilePolicy::DropMovables;
    const HouseTilePolicy canPol =
        HouseTilePolicy::DropMovables | HouseTilePolicy::DropBedsAndTrashHolders;
    require(MapCleanupService::isItemDroppedOnHouseTile(mvT, tfsPol) &&
                !MapCleanupService::isItemDroppedOnHouseTile(bedT, tfsPol) &&
                !MapCleanupService::isItemDroppedOnHouseTile(trashT, tfsPol) &&
                !MapCleanupService::isItemDroppedOnHouseTile(fixT, tfsPol) &&
                MapCleanupService::isItemDroppedOnHouseTile(mvT, canPol) &&
                MapCleanupService::isItemDroppedOnHouseTile(bedT, canPol) &&
                MapCleanupService::isItemDroppedOnHouseTile(trashT, canPol) &&
                !MapCleanupService::isItemDroppedOnHouseTile(fixT, canPol),
            "isItemDroppedOnHouseTile policy mismatch");

    // FlagBrush mutual exclusion & zone brush ID cleanup + HouseBrush Refresh clear
    Tile *tFlag = map.getOrCreateTile({5, 5, 7});
    auto gItem = std::make_unique<Item>(100); gItem->setType(gT);
    tFlag->setGround(std::move(gItem));
    FlagBrush pzBrush(TileFlag::ProtectionZone, "PZ");
    FlagBrush noPvpBrush(TileFlag::NoPvp, "NoPvP");
    FlagBrush noLogBrush(TileFlag::NoLogout, "NoLogout");
    require(noLogBrush.draw(map, tFlag, {.ownerBrushId = 10u}) &&
                pzBrush.draw(map, tFlag, {.ownerBrushId = 11u}) &&
                noPvpBrush.draw(map, tFlag, {.ownerBrushId = 12u}) &&
                tFlag->hasFlag(TileFlag::NoPvp) &&
                !tFlag->hasFlag(TileFlag::ProtectionZone) &&
                tFlag->hasFlag(TileFlag::NoLogout) &&
                tFlag->getZoneBrushId(TileFlag::ProtectionZone) == InvalidBrushId &&
                tFlag->getZoneBrushId(TileFlag::NoPvp) == 12u &&
                tFlag->getZoneBrushId(TileFlag::NoLogout) == 10u,
            "FlagBrush must enforce PvP mutual exclusion and clear replaced brush IDs");

    tFlag->addFlag(TileFlag::Refresh);
    tFlag->setZoneBrushId(TileFlag::Refresh, 13u);
    HouseBrush hb;
    hb.setHouseId(7);
    require(hb.draw(map, tFlag, {.ownerBrushId = 14u}) &&
                tFlag->hasFlag(TileFlag::ProtectionZone) &&
                !tFlag->hasFlag(TileFlag::NoPvp) &&
                !tFlag->hasFlag(TileFlag::Refresh) &&
                tFlag->getZoneBrushId(TileFlag::NoPvp) == InvalidBrushId &&
                tFlag->getZoneBrushId(TileFlag::Refresh) == InvalidBrushId,
            "HouseBrush must clear Refresh and conflicting PvP flags/brush IDs");

    // cleanInvalidZones clears Refresh on groundless tile + isFlagOnlyTile
    Tile *tGroundless = map.getOrCreateTile({6, 5, 7});
    tGroundless->addFlag(TileFlag::Refresh);
    tGroundless->setZoneBrushId(TileFlag::Refresh, 99u);
    require(MapCleanupService::isFlagOnlyTile(*tGroundless) &&
                !MapCleanupService::isFlagOnlyTile(*tFlag),
            "isFlagOnlyTile predicate mismatch");
    const auto zRes = MapCleanupService::cleanInvalidZones(map);
    require(zRes.items_removed == 1u &&
                !tGroundless->hasFlag(TileFlag::Refresh) &&
                tGroundless->getZoneBrushId(TileFlag::Refresh) == InvalidBrushId,
            "cleanInvalidZones must strip Refresh on groundless tiles");

    // cleanInvalidItems (deprecated + unknown, including nested container) + cleanHouseItems Canary
    addItem(*tFlag, 200, mvT);
    addItem(*tFlag, 201, fixT);
    addItem(*tFlag, 202, bedT);
    addItem(*tFlag, 203, trashT);
    addItem(*tFlag, 204, depT);
    Item *cItem = addItem(*tFlag, 205, bagT);
    auto nestedDep = std::make_unique<Item>(204); nestedDep->setType(depT);
    cItem->addContainerItem(std::move(nestedDep));
    addItem(*tFlag, 9999, nullptr); // unknown ID

    const auto invRes = MapCleanupService::cleanInvalidItems(map, cd);
    require(invRes.items_removed == 3u && cItem->getContainerItems().empty(),
            "cleanInvalidItems must remove top-level and nested deprecated items plus unknown item");

    map.setFormatProfile(MapFormatProfile{.server_family = ServerFamily::Canary});
    const auto houseRes = MapCleanupService::cleanHouseItems(map, cd);
    require(houseRes.items_removed == 3u && tFlag->getItemCount() == 2u,
            "Canary cleanHouseItems must drop movable, bed, and trashholder while keeping fixed+bag");
  }
  // 5. House::beds -1 sentinel vs explicit beds="0" XML + HistoryManager round-trip
  {
    ChunkedMap map, loaded;
    map.createNew(64, 64, 1098, 2, 3, 57);
    loaded.createNew(64, 64, 1098, 2, 3, 57);
    auto hUnset = std::make_unique<House>(1), hZero = std::make_unique<House>(2);
    require(hUnset->beds == -1, "House::beds must default to -1");
    hZero->beds = 0;
    map.addHouse(std::move(hUnset));
    map.addHouse(std::move(hZero));
    const fs::path xmlPath = fs::temp_directory_path() / "tme_house_beds.xml";
    require(IO::HouseXmlWriter::write(xmlPath, map,
                                      IO::HouseWriteOptions{.omit_zero_tile_houses = false})
                .success,
            "HouseXmlWriter beds failed");
    const std::string xmlText = readText(xmlPath);
    require(xmlText.find("beds=\"0\"") != std::string::npos &&
                xmlText.find("beds=") == xmlText.rfind("beds="),
            "XML must write beds=\"0\" and omit beds when -1");
    require(IO::HouseXmlReader::read(xmlPath, loaded).success, "HouseXmlReader failed");
    fs::remove(xmlPath);
    require(loaded.getHouse(1)->beds == -1 && loaded.getHouse(2)->beds == 0,
            "House::beds -1 and 0 did not round-trip in XML");
    HistoryManager hist;
    hist.beginOperation("Set beds", ActionType::Properties);
    hist.recordHouseBefore(&loaded, 1);
    loaded.getMutableHouse(1)->beds = 0;
    hist.endOperation(&loaded);
    require(!hist.undo(&loaded, &fx.store).empty() && loaded.getHouse(1)->beds == -1 &&
                !hist.redo(&loaded, &fx.store).empty() && loaded.getHouse(1)->beds == 0,
            "House::beds HistoryManager undo/redo failed");
  }
  std::cout << "[PASS] House metadata, cleanup, merge, and beds round-trip\n";
}

void testMapMergeZeroTilesLeavesDocumentClean(const Fixtures &fx) {
  auto dstOwned = std::make_unique<ChunkedMap>();
  dstOwned->createNew(64, 64, 1098, 2, 3, 57);
  auto *dstMap = dstOwned.get();
  putGround(*dstMap, fx, {10, 10, 7});
  const uint32_t dstRevBefore = dstMap->getRevision();

  EditorSession session(std::make_unique<MapInstance>(std::move(dstOwned)), 3);
  require(!session.isModified() && dstMap->getRevision() == dstRevBefore,
          "Fresh EditorSession must start unmodified");

  // 1. Empty source map (both merge and overwrite modes) must leave document clean.
  ChunkedMap emptySrc;
  emptySrc.createNew(16, 16, 1098, 2, 3, 57);
  for (bool overwrite : {false, true}) {
    const auto res = TestSupport::runMergeForTest(session, emptySrc, {{0, 0, 0}, overwrite});
    require(res.success && res.tiles_merged == 0 && res.tiles_skipped == 0 &&
                !session.isModified() && dstMap->getRevision() == dstRevBefore,
            "Zero-tile empty-source merge must not mark target modified");
  }

  // 2. Non-empty source map where every tile is out of target bounds (XY and Z).
  ChunkedMap populatedSrc;
  populatedSrc.createNew(16, 16, 1098, 2, 3, 57);
  putGround(populatedSrc, fx, {1, 2, 7});
  putGround(populatedSrc, fx, {3, 4, 7});

  const auto oobXy = TestSupport::runMergeForTest(session, populatedSrc, {{100, 100, 0}, true});
  require(oobXy.success && oobXy.tiles_merged == 0 && oobXy.tiles_skipped == 2 &&
              !session.isModified() && dstMap->getRevision() == dstRevBefore,
          "Out-of-bounds XY merge skipping all tiles must not mark target modified");

  const auto oobZ = TestSupport::runMergeForTest(session, populatedSrc, {{0, 0, 10}, false});
  require(oobZ.success && oobZ.tiles_merged == 0 && oobZ.tiles_skipped == 2 &&
              !session.isModified() && dstMap->getRevision() == dstRevBefore,
          "Out-of-bounds Z merge skipping all tiles must not mark target modified");

  // 3. Positive control: an in-bounds merge DOES merge tiles and mark modified.
  const auto inBounds = TestSupport::runMergeForTest(session, populatedSrc, {{20, 20, 0}, false});
  require(inBounds.success && inBounds.tiles_merged == 2 &&
              inBounds.tiles_skipped == 0 && session.isModified() &&
              dstMap->getRevision() != dstRevBefore &&
              dstMap->getTile({21, 22, 7}) != nullptr &&
              dstMap->getTile({23, 24, 7}) != nullptr,
          "In-bounds merge must merge tiles and mark target modified");

  std::cout << "[PASS] MapMergeService zero-tile merge guard\n";
}
} // namespace

TME_TEST_MAIN(TechnicalHouseParityTests) {
  try {
    Fixtures fx;
    testHouseBrushParity(fx);
    testHouseExitParity(fx);
    testHouseMetadataCleanupAndBeds(fx);
    testMapMergeZeroTilesLeavesDocumentClean(fx);
    std::cout << "ALL TechnicalHouseParityTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] " << ex.what() << '\n';
    return 1;
  }
}
