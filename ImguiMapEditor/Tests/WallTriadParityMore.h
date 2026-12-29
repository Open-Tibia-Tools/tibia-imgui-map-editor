#pragma once

#include <filesystem>
#include <fstream>

namespace WallTriadParity {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using MapEditor::Domain::History::HistoryManager;

inline void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

inline std::unique_ptr<Item> makeOwned(BrushRegistry &reg, const IBrush &b,
                                       uint16_t sid) {
  auto it = std::make_unique<Item>(sid);
  it->setOwnerBrushId(reg.getBrushId(&b));
  return it;
}

inline bool hasId(const Tile *t, uint16_t sid) {
  if (!t) return false;
  for (const auto &it : t->getItems()) {
    if (it && it->getServerId() == sid) return true;
  }
  return false;
}

inline DoorNode makeDoor(WallAlign align, DoorType type, uint32_t id, bool open,
                         bool locked = false) {
  DoorNode d;
  d.alignment = align;
  d.type = type;
  d.items.push_back(id);
  d.isOpen = open;
  d.isLocked = locked;
  return d;
}

inline std::unique_ptr<WallBrush> makeFullWall(std::string name, uint16_t base,
                                               BrushRegistry &reg) {
  auto wb = std::make_unique<WallBrush>(std::move(name), base, reg);
  for (size_t i = 0; i < WallBrush::kWallAlignCount; ++i) {
    const auto align = static_cast<WallAlign>(i);
    if (align == WallAlign::Untouchable) continue;
    wb->addWallItem(align, static_cast<uint16_t>(base + i), 10);
  }
  return wb;
}

inline void testMoveSelectionDeleteRebuildDecoPreviewHangablesAndXml() {
  BrushRegistry reg;
  auto wbPtr = makeFullWall("w_mv", 7000, reg);
  auto *wb = wbPtr.get();
  reg.addBrush(std::move(wbPtr));
  auto decoPtr = std::make_unique<WallDecorationBrush>("d_mv", 7100, reg);
  decoPtr->addWallItem(WallAlign::Horizontal, 7100, 10);
  auto *deco = decoPtr.get();
  reg.addBrush(std::move(decoPtr));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  const Position grassPos{3, 3, 7};
  map.getOrCreateTile(grassPos)->setGround(std::make_unique<Item>(100));
  Services::BrushSettingsService settings;
  settings.setAutoBorder(false);
  Services::Preview::AutoborderBrushPreviewProvider decoPrev(
      deco, &settings, &map, &reg, nullptr);
  decoPrev.updateCursorPosition(grassPos);
  decoPrev.prepare();
  const auto &dtiles = decoPrev.getTiles();
  require(!dtiles.empty() && !dtiles.front().items.empty() &&
              dtiles.front().items.front().itemId == deco->getPreviewItemId(),
          "P1-14: auto-border OFF WallDecoration preview on grass must show deco, not grass");

  // Dragging WallDecorationBrush across a wall row preserves base walls.
  settings.setAutoBorder(true);
  for (int x = 10; x <= 12; ++x) {
    map.getOrCreateTile({x, 5, 7})->addItemDirect(makeOwned(reg, *wb, 7006));
  }
  HistoryManager hist;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ::TestHarness::setTestBrush(ctrl, deco);
  ctrl.beginStroke(0, false);
  ctrl.continueStroke({10, 5, 7});
  ctrl.continueStroke({12, 5, 7});
  ctrl.endStroke();
  for (int x = 10; x <= 12; ++x) {
    const Tile *t = map.getTile({x, 5, 7});
    require(hasId(t, 7006) && hasId(t, 7100),
            "P1-14: dragging WallDecoration must preserve base wall and attach deco");
  }

  // Move-borderize keeps realigned wall selected + borderizeSelection keeps wall with deco.
  BrushSystem sys;
  auto mwPtr = makeFullWall("mw", 7500, sys.getRegistry());
  auto *mw = mwPtr.get();
  sys.getRegistry().addBrush(std::move(mwPtr));
  auto mdPtr = std::make_unique<WallDecorationBrush>("md", 7600, sys.getRegistry());
  mdPtr->addWallItem(WallAlign::Horizontal, 7600, 10);
  auto *md = mdPtr.get();
  sys.getRegistry().addBrush(std::move(mdPtr));

  auto rawMap = std::make_unique<ChunkedMap>();
  rawMap->createNew(32, 32, 1098);
  auto doc = std::make_unique<MapInstance>(std::move(rawMap));
  AppLogic::EditorSession session(std::move(doc), 1, nullptr);
  session.setBrushSystem(&sys);
  auto *smap = session.getMap();
  auto &sel = session.getSelectionService();

  // SelectionActions::borderizeSelection preserves base wall with WallDecorationBrush.
  const Position bp{4, 4, 7};
  auto *bt = smap->getOrCreateTile(bp);
  bt->setGround(std::make_unique<Item>(100));
  bt->addItemDirect(makeOwned(sys.getRegistry(), *mw, 7500));
  bt->addItemDirect(makeOwned(sys.getRegistry(), *md, 7600));
  sel.addEntity(Selection::SelectionEntry::forGround(bp, 100));
  sel.addEntity(Selection::SelectionEntry::forItem(bp, 0, 7500));
  sel.addEntity(Selection::SelectionEntry::forItem(bp, 1, 7600));
  Services::Selection::SelectionActions::borderizeSelection(session, &sys);
  require(hasId(bt, 7500) && hasId(bt, 7600),
          "SelectionActions::borderizeSelection must preserve base wall under decoration");
  sel.clear();

  smap->getOrCreateTile({10, 10, 7})->addItemDirect(makeOwned(sys.getRegistry(), *mw, 7500));
  smap->getOrCreateTile({12, 10, 7})->addItemDirect(makeOwned(sys.getRegistry(), *mw, 7500));
  sel.addEntity(Selection::SelectionEntry::forItem({10, 10, 7}, 0, 7500));
  Services::MapEditingService::MoveOptions opts;
  opts.borderize_drag = true;
  opts.on_borderize_tiles = [&](const std::vector<Position> &pos) {
    Services::Selection::SelectionActions::borderizeTiles(*smap, sys, pos);
  };
  Services::MapEditingService mover;
  mover.moveItems(smap, sel, session.getHistoryManager(), 1, 0, 0, opts);
  require(!sel.isEmpty() && sel.hasSelectionAt({11, 10, 7}),
          "P1-6: realigned moved wall must remain selected");

  // deleteSelection rebuilds neighbor wall.
  session.deleteSelection();
  require(hasId(smap->getTile({12, 10, 7}),
                static_cast<uint16_t>(7500 + static_cast<int>(WallAlign::Pole))),
          "P1-7: deleteSelection must rebuild neighbor wall to Pole");

  // Hangables PatternCalculator explicit DAT hook priority.
  ItemType hangType;
  hangType.flags = ItemFlag::IsHangable;
  hangType.pattern_x = 3;
  Domain::MapPatternContext pctx;
  require(Domain::calculateMapPattern(hangType, pctx).x == 0,
          "Hangable without DAT hooks must select unhooked pattern 0");
  pctx.hook_east = true;
  require(Domain::calculateMapPattern(hangType, pctx).x == 2,
          "Hangable with hook_east must select East pattern 2");
  pctx.hook_south = true;
  require(Domain::calculateMapPattern(hangType, pctx).x == 1,
          "Hangable hook_south must take priority over hook_east");

  // Unknown <wall type> skipped & bogus door hate="true" does not leak.
  BrushRegistry xmlReg;
  const std::filesystem::path tmpXml =
      std::filesystem::temp_directory_path() / "tme_wall_triad_parity_tmp.xml";
  {
    std::ofstream out(tmpXml);
    out << R"(
      <brushes>
        <brush name="bad_wall" type="wall" server_lookid="1">
          <wall type="bogus_align"><item id="8001" chance="10"/></wall>
          <wall type="horizontal">
            <door id="8002" type="bogus_door" open="false" hate="true"/>
          </wall>
        </brush>
      </brushes>
    )";
  }
  Brushes::Xml::BrushXmlReader reader({.brushRegistry = &xmlReg});
  const bool loaded = reader.loadFile(tmpXml);
  std::filesystem::remove(tmpXml);
  require(loaded, "XML loadFile failed");
  auto *bw = dynamic_cast<WallBrush *>(xmlReg.getBrush("bad_wall"));
  require(bw != nullptr, "bad_wall missing");
  require(bw->getWallItemForAlign(WallAlign::Pole) == 0,
          "P1-18: unknown <wall type> must be skipped, not added to Pole");
  require(!xmlReg.isWallHateMeItem(8002),
          "P1-18: bogus door hate=\"true\" must not leak into wall_hate_me_items_");
}

inline void testAll8DoorTypesMultiWallUndrawAndReal1098Data() {
  // 1) All 8 DoorType variants draw/preview/undraw cleanly.
  BrushRegistry reg;
  auto wbPtr = makeFullWall("all_doors", 9000, reg);
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Normal, 9101, false));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Normal, 9102, true));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::NormalAlt, 9103, false));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::NormalAlt, 9104, true));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Locked, 9105, false, true));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Locked, 9106, true, true));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Quest, 9107, false));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Quest, 9108, true));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Magic, 9109, false));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Magic, 9110, true));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Archway, 9111, false));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::Window, 9112, true));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::HatchWindow, 9113, false));
  wbPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::HatchWindow, 9114, true));
  wbPtr->addWallHateMeItem(9105);
  auto *wb = wbPtr.get();
  reg.addBrush(std::move(wbPtr));

  auto otherWallPtr = makeFullWall("hatch_only", 9200, reg);
  otherWallPtr->addDoorItem(WallAlign::Horizontal, makeDoor(WallAlign::Horizontal, DoorType::HatchWindow, 9250, false));
  auto *otherWall = otherWallPtr.get();
  reg.addBrush(std::move(otherWallPtr));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  HistoryManager hist;
  Services::BrushSettingsService settings;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);

  const Position p{10, 10, 7};
  auto *tile = map.getOrCreateTile(p);
  struct DoorCase {
    DoorBrush *(BrushController::*getter)();
    uint16_t expected;
  };
  const DoorCase cases[] = {
      {&BrushController::getNormalDoorBrush, 9101},
      {&BrushController::getNormalAltDoorBrush, 9103},
      {&BrushController::getLockedDoorBrush, 9105},
      {&BrushController::getQuestDoorBrush, 9107},
      {&BrushController::getMagicDoorBrush, 9109},
      {&BrushController::getArchwayBrush, 9111},
      {&BrushController::getWindowBrush, 9112},
      {&BrushController::getHatchWindowBrush, 9113},
  };
  for (const auto &dc : cases) {
    tile->removeItemsIf([](const Item *) { return true; });
    tile->addItemDirect(makeOwned(reg, *wb, 9006));
    ::TestHarness::setTestBrush(ctrl, (ctrl.*dc.getter)());
    require(ctrl.applyBrush(p) && hasId(tile, dc.expected),
            "DoorType draw failed for expected item " + std::to_string(dc.expected));
    Services::Preview::DoorBrushPreviewProvider prev(
        dynamic_cast<const DoorBrush *>(ctrl.getCurrentBrush()), &settings, &map);
    prev.updateCursorPosition(p);
    prev.prepare();
    require(!prev.getTiles().empty() && !prev.getTiles().front().is_invalid,
            "DoorBrushPreviewProvider must show valid preview on door tile");
    const uint16_t expectedRestored =
        (dc.expected == 9105)
            ? static_cast<uint16_t>(9000 + static_cast<uint16_t>(WallAlign::Pole))
            : static_cast<uint16_t>(9000 + static_cast<uint16_t>(WallAlign::Horizontal));
    require(ctrl.eraseBrush(p) && hasId(tile, expectedRestored),
            "DoorType undraw failed to restore base wall");
  }

  // Multi-wall DoorBrush::canUndraw/undraw + WallHateMe neighbor rebuild.
  tile->removeItemsIf([](const Item *) { return true; });
  tile->addItemDirect(makeOwned(reg, *wb, 9105)); // hate=true locked door on wb
  tile->addItemDirect(makeOwned(reg, *otherWall, 9206));
  const Position nb{11, 10, 7};
  map.getOrCreateTile(nb)->addItemDirect(makeOwned(reg, *wb, 9006));
  wb->rebuildTile(map, nb);
  require(hasId(map.getTile(nb), 9000 + static_cast<uint16_t>(WallAlign::Pole)),
          "Hate door on tile must isolate neighbor wall nb to Pole");
  ::TestHarness::setTestBrush(ctrl, ctrl.getHatchWindowBrush());
  require(ctrl.getHatchWindowBrush()->canUndraw(map, p),
          "P1-12: canUndraw must locate owning wall brush of existing door on multi-wall tile");
  ctrl.getHatchWindowBrush()->undraw(map, tile);
  require(hasId(tile, 9000 + static_cast<uint16_t>(WallAlign::WestEnd)),
          "P1-12: undraw must restore wb base wall aligned to East neighbor (WestEnd)");
  require(hasId(map.getTile(nb), 9000 + static_cast<uint16_t>(WallAlign::EastEnd)),
          "P1-12: undraw of WallHateMe door must rebuild neighbors so nb reconnects (EastEnd)");

  // 2) Real data/1098/brushes/brushes.xml checks.
  const std::filesystem::path xml1098 =
      std::filesystem::path(WALL_TRIAD_SOURCE_DIR).parent_path() /
      "data" / "1098" / "brushes" / "brushes.xml";
  BrushRegistry r1098;
  Brushes::Xml::BrushXmlReader rd1098({.brushRegistry = &r1098});
  require(rd1098.loadFile(xml1098), "Failed to load data/1098/brushes/brushes.xml");

  auto *stone = dynamic_cast<WallBrush *>(r1098.getBrush("stone wall"));
  require(stone != nullptr, "1098 stone wall missing");
  const auto stUnlocked = stone->getDoorItemForAlign(
      WallAlign::Horizontal, DoorType::Normal, false, false);
  const auto stLocked = stone->getDoorItemForAlign(
      WallAlign::Horizontal, DoorType::Normal, false, true);
  require(stUnlocked && stUnlocked->getItem() == 6253,
          "1098 stone wall unlocked normal door must be 6253");
  require(stLocked && stLocked->getItem() == 6252,
          "1098 stone wall locked normal door must be 6252");

  auto *brick = dynamic_cast<WallBrush *>(r1098.getBrush("brick wall"));
  require(brick != nullptr, "1098 brick wall missing");
  Services::ClientDataService cds;
  brick->forEachDoorTogglePair([&](uint16_t a, uint16_t b) {
    cds.registerDoorToggleMapping(a, b);
  });
  require(cds.resolveToggledDoorId(5100) == 5099,
          "1098 brick wall 5100 must toggle to unlocked 5099");
  require(cds.resolveToggledDoorId(5099) == 5100,
          "1098 brick wall 5099 must toggle to 5100");
  require(cds.resolveToggledDoorId(5098) == 5100,
          "1098 brick wall 5098 must toggle to 5100");
  require(cds.resolveToggledDoorId(1207) == 0 && cds.resolveToggledDoorId(1208) == 0,
          "1098 brick wall closed archways 1207/1208 must not toggle");
}

} // namespace WallTriadParity
