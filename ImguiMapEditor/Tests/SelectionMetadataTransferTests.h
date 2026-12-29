#pragma once

#include "Application/Coordination/MapBrushFeedbackCoordinator.h"
#include "Controllers/MapInputController.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Zones/CanaryZoneStore.h"

namespace {

void testTileFlagsAndZoneIdsTransfer() {
  using namespace MapEditor::AppLogic;
  using MapEditor::Domain::CanaryZoneStore;
  using MapEditor::Domain::ChunkedMap;
  using MapEditor::Domain::CopyBuffer;
  using MapEditor::Domain::History::HistoryManager;
  using MapEditor::Domain::Item;
  using MapEditor::Domain::Position;
  using MapEditor::Domain::Selection::SelectionEntry;
  using MapEditor::Domain::TileFlag;
  using MapEditor::Services::ClipboardService;
  using MapEditor::Services::MapEditingService;
  using MapEditor::Services::Selection::SelectionService;

  ChunkedMap map;
  map.createNew(64, 64, 1525);
  map.setZoneStore(std::make_unique<CanaryZoneStore>());
  auto *zs = map.getCanaryZoneStore();
  SelectionService sel;
  HistoryManager hist;
  CopyBuffer buf;
  ClipboardService clipboard(buf);

  const Position src{10, 10, 7};
  auto *st = map.getOrCreateTile(src);
  st->setGround(std::make_unique<Item>(100));
  st->addItemDirect(std::make_unique<Item>(201));
  st->setFlags(TileFlag::ProtectionZone | TileFlag::NoLogout);
  zs->addZoneId(src, 3);
  zs->addZoneId(src, 11);

  // 1. Copy/paste with ground in standard mode
  sel.selectTile(&map, src);
  require(clipboard.copy(&map, sel) == 1, "metadata copy failed");

  const Position dst{14, 10, 7};
  auto *dt = map.getOrCreateTile(dst);
  dt->setGround(std::make_unique<Item>(150));
  dt->setFlags(TileFlag::PvpZone);
  zs->addZoneId(dst, 99);
  ClipboardService::PasteOptions stdOpts;
  stdOpts.merge_paste = false;
  stdOpts.replace_mode = false;
  stdOpts.zone_payload = buf.getZonePayload();
  ClipboardService::commitTiles(buf.getTiles(), &map, &sel, &hist, dst, stdOpts);
  require(dt->hasFlag(TileFlag::ProtectionZone) &&
              dt->hasFlag(TileFlag::NoLogout) && !dt->hasFlag(TileFlag::PvpZone),
          "standard ground paste must replace tile flags");
  require(zs->hasZoneId(dst, 3) && zs->hasZoneId(dst, 11) && !zs->hasZoneId(dst, 99),
          "standard ground paste must replace zone_ids");

  // 2. merge_paste=true over existing ground preserves dst ground & metadata
  const Position dstMerge{18, 10, 7};
  auto *mt = map.getOrCreateTile(dstMerge);
  mt->setGround(std::make_unique<Item>(160));
  mt->setFlags(TileFlag::NoPvp);
  zs->addZoneId(dstMerge, 7);
  ClipboardService::PasteOptions mergeOpts;
  mergeOpts.merge_paste = true;
  mergeOpts.zone_payload = buf.getZonePayload();
  ClipboardService::commitTiles(buf.getTiles(), &map, &sel, &hist, dstMerge, mergeOpts);
  require(mt->getGround()->getServerId() == 160 && mt->hasFlag(TileFlag::NoPvp) &&
              !mt->hasFlag(TileFlag::ProtectionZone) && zs->hasZoneId(dstMerge, 7) &&
              !zs->hasZoneId(dstMerge, 3),
          "merge_paste=true must preserve existing dst ground metadata");

  // 3. replace_mode=true with item-only clipboard clears old dst flags/zones
  sel.clear();
  sel.addEntity(SelectionEntry::forItem(src, 0u, 201u));
  require(clipboard.copy(&map, sel) == 1, "item-only copy failed");
  const Position dstRep{22, 10, 7};
  auto *rt = map.getOrCreateTile(dstRep);
  rt->setGround(std::make_unique<Item>(170));
  rt->setFlags(TileFlag::NoLogout);
  zs->addZoneId(dstRep, 55);
  ClipboardService::PasteOptions repOpts;
  repOpts.replace_mode = true;
  repOpts.zone_payload = buf.getZonePayload();
  ClipboardService::commitTiles(buf.getTiles(), &map, &sel, &hist, dstRep, repOpts);
  require(!rt->hasFlag(TileFlag::NoLogout) && !zs->hasDataAt(dstRep),
          "replace_mode=true must clear old dst flags and zones even without ground");

  // 4. Item-only cut preserves source metadata; ground cut clears it
  sel.clear();
  sel.addEntity(SelectionEntry::forItem(src, 0u, 201u));
  require(clipboard.cut(&map, sel, &hist) == 1, "item-only cut failed");
  require(st->hasFlag(TileFlag::ProtectionZone) && zs->hasZoneId(src, 3),
          "item-only cut must preserve tile flags and zone_ids");
  sel.clear();
  sel.addEntity(SelectionEntry::forGround(src, 100u));
  require(clipboard.cut(&map, sel, &hist) == 1, "ground cut failed");
  require(st->getFlags() == TileFlag::None && !zs->hasDataAt(src),
          "ground cut must clear tile flags and zone_ids");
  require(!hist.undo(&map, nullptr, &sel).empty(), "undo ground cut failed");
  require(st->hasFlag(TileFlag::ProtectionZone) &&
              st->hasFlag(TileFlag::NoLogout) && zs->hasZoneId(src, 3) &&
              zs->hasZoneId(src, 11),
          "undo ground cut must restore flags and zone_ids");

  // 5. moveItems with ground moves metadata; merge_move preserves both; undo/redo
  MapEditingService editor;
  const Position mvDst{26, 10, 7};
  sel.clear();
  sel.addEntity(SelectionEntry::forGround(src, 100u));
  MapEditingService::MoveOptions mvOpts;
  require(editor.moveItems(&map, sel, hist, 16, 0, 0, mvOpts),
          "ground move failed");
  const auto *movedTile = map.getTile(mvDst);
  require(st->getFlags() == TileFlag::None && !zs->hasDataAt(src),
          "ground move must clear source flags and zone_ids");
  require(movedTile && movedTile->hasFlag(TileFlag::ProtectionZone) &&
              movedTile->hasFlag(TileFlag::NoLogout) &&
              zs->hasZoneId(mvDst, 3) && zs->hasZoneId(mvDst, 11),
          "ground move must transfer flags and zone_ids to destination");

  // merge_move over existing dst ground preserves both sides
  const Position blkDst{30, 10, 7};
  auto *bt = map.getOrCreateTile(blkDst);
  bt->setGround(std::make_unique<Item>(180));
  bt->setFlags(TileFlag::PvpZone);
  zs->addZoneId(blkDst, 42);
  sel.clear();
  sel.addEntity(SelectionEntry::forGround(mvDst, 100u));
  MapEditingService::MoveOptions mergeMvOpts;
  mergeMvOpts.merge_move = true;
  require(!editor.moveItems(&map, sel, hist, 4, 0, 0, mergeMvOpts),
          "blocked merge_move must return false");
  require(movedTile->hasFlag(TileFlag::ProtectionZone) &&
              zs->hasZoneId(mvDst, 3) && bt->hasFlag(TileFlag::PvpZone) &&
              zs->hasZoneId(blkDst, 42),
          "blocked merge_move must preserve both tiles' metadata");

  // Undo & redo ground move
  require(!hist.undo(&map, nullptr, &sel).empty(), "undo ground move failed");
  require(st->hasFlag(TileFlag::ProtectionZone) && zs->hasZoneId(src, 11) &&
              !zs->hasDataAt(mvDst),
          "undo ground move must restore exact flags and zone_ids");
  require(!hist.redo(&map, nullptr, &sel).empty(), "redo ground move failed");
  require(st->getFlags() == TileFlag::None && !zs->hasDataAt(src) &&
              map.getTile(mvDst)->hasFlag(TileFlag::ProtectionZone) &&
              zs->hasZoneId(mvDst, 11),
          "redo ground move must re-apply metadata transfer");
}

void testBorderSelectionIsolationAndDragParity() {
  using namespace MapEditor::AppLogic;
  using MapEditor::Brushes::BrushSystem;
  using MapEditor::Brushes::EdgeType;
  using MapEditor::Brushes::GroundBrush;
  using MapEditor::Domain::ChunkedMap;
  using MapEditor::Domain::Item;
  using MapEditor::Domain::ItemDefinition;
  using MapEditor::Domain::ItemFlag;
  using MapEditor::Domain::ItemGroup;
  using MapEditor::Domain::MapInstance;
  using MapEditor::Domain::Position;
  using MapEditor::Domain::Selection::SelectionEntry;
  using MapEditor::Domain::SelectionSettings;
  using MapEditor::Services::ClientDataService;
  using MapEditor::Services::ClipboardService;

  ClientDataService cd;
  ItemDefinition groundDef;
  groundDef.server_id = 100; groundDef.client_id = 1100; groundDef.group = ItemGroup::Ground;
  ItemDefinition borderDef;
  borderDef.server_id = 200; borderDef.client_id = 1200;
  borderDef.flags = ItemFlag::AlwaysOnBottom; borderDef.always_on_top_order = 1;
  ItemDefinition borderInnerDef;
  borderInnerDef.server_id = 205; borderInnerDef.client_id = 1205;
  borderInnerDef.flags = ItemFlag::AlwaysOnBottom; borderInnerDef.always_on_top_order = 1;
  ItemDefinition commonDef;
  commonDef.server_id = 300; commonDef.client_id = 1300;
  cd.getMutableItemDefinitionStore().setItems({groundDef, borderDef, borderInnerDef, commonDef});

  auto makeTyped = [&cd](uint16_t sid) {
    auto it = std::make_unique<Item>(sid);
    if (const auto *t = cd.getItemTypeByServerId(sid)) {
      it->setType(t);
      it->setClientId(t->client_id);
    }
    return it;
  };

  BrushSystem bs;
  bs.getRegistry().setClientDataService(&cd);
  bs.getSettingsService().setAutoBorder(true);
  auto gb = std::make_unique<GroundBrush>("Grass", 100, bs.getRegistry());
  gb->addGroundItem(100, 10);
  GroundBrush::BorderRule rule; rule.targetNone = true; rule.outer = true;
  for (EdgeType e : {EdgeType::N, EdgeType::E, EdgeType::S, EdgeType::W}) rule.block.addItem(e, 200, 10);
  gb->addBorderRule(rule);
  GroundBrush::BorderRule innerRule; innerRule.targetNone = true; innerRule.outer = false;
  for (EdgeType e : {EdgeType::N, EdgeType::E, EdgeType::S, EdgeType::W}) innerRule.block.addItem(e, 205, 10);
  gb->addBorderRule(innerRule);
  bs.getRegistry().addBrush(std::move(gb));

  auto mapPtr = std::make_unique<ChunkedMap>();
  mapPtr->createNew(32, 32, 1098);
  EditorSession session(std::make_unique<MapInstance>(std::move(mapPtr)), 1, &cd);
  session.setBrushSystem(&bs);
  auto *map = session.getMap();
  auto &sel = session.getSelectionService();

  const Position srcPos{10, 10, 7};
  auto *srcTile = map->getOrCreateTile(srcPos);
  srcTile->setGround(makeTyped(100));
  srcTile->addItemDirect(makeTyped(200));

  const Position barePos{12, 10, 7};
  map->getOrCreateTile(barePos)->setGround(makeTyped(100));

  // Destination tile surrounded by same grass so ground autoborder WOULD strip border 200 if triggered.
  const Position dstPos{18, 10, 7};
  for (int32_t dy = -1; dy <= 1; ++dy)
    for (int32_t dx = -1; dx <= 1; ++dx)
      map->getOrCreateTile({dstPos.x + dx, dstPos.y + dy, 7})->setGround(makeTyped(100));

  SelectionSettings settings;
  settings.borderize_drag = true;
  settings.borderize_paste = true;
  session.setSelectionSettings(&settings);
  MapEditor::Controllers::MapInputController input(
      settings, &cd,
      std::make_unique<MapEditor::AppLogic::MapBrushFeedbackCoordinator>());
  input.setBrushSystem(&bs);

  // 1a. Standard selection + border_is_ground=true: clicking border tile selects ground + border;
  //     clicking bare ground tile selects ONLY ground.
  settings.use_pixel_perfect = false;
  settings.border_is_ground = true;
  input.onLeftClick(srcPos, 0, {16.0f, 16.0f}, &session);
  require(sel.isGroundSelected(srcPos) && sel.isItemSelected(srcPos, 0),
          "Standard + border_is_ground=true must select ground and border together");
  sel.clear();
  input.onLeftClick(barePos, 0, {16.0f, 16.0f}, &session);
  require(sel.isGroundSelected(barePos) && sel.size() == 1,
          "clicking bare ground must select ground only");

  // 1b. Standard selection + border_is_ground=false: clicking tile selects ONLY border.
  sel.clear();
  settings.border_is_ground = false;
  input.onLeftClick(srcPos, 0, {16.0f, 16.0f}, &session);
  require(sel.isItemSelected(srcPos, 0) && !sel.isGroundSelected(srcPos) &&
              sel.size() == 1,
          "Standard + border_is_ground=false must select border only");

  // 1c. Pixel Perfect selection EVEN WITH border_is_ground=true selects ONLY border (never ground).
  sel.clear();
  settings.use_pixel_perfect = true;
  settings.border_is_ground = true;
  input.onLeftClick(srcPos, 0, {16.0f, 16.0f}, &session);
  require(sel.isItemSelected(srcPos, 0) && !sel.isGroundSelected(srcPos) &&
              sel.size() == 1,
          "Pixel Perfect must select exact border sprite only even when border_is_ground=true");

  // 2. Drag-moving ONLY the selected border item with AutoBorder ON + borderize_drag=true
  //    must NOT wipe the moved border on destination tile.
  input.onLeftDragStart(srcPos, 0, &session);
  input.onLeftDragEnd(dstPos, &session);
  const auto *movedDst = map->getTile(dstPos);
  require(movedDst && movedDst->getItemCount() == 1 && movedDst->getItem(0)->getServerId() == 200 &&
              srcTile->hasGround() && srcTile->getItemCount() == 0,
          "border-only drag with AutoBorder ON must preserve moved border without ground re-borderize");
  require(!session.getHistoryManager().undo(map, nullptr, &sel).empty(), "border-only drag undo failed");
  require(map->getTile(srcPos) && map->getTile(srcPos)->getItemCount() == 1 &&
              map->getTile(srcPos)->getItem(0)->getServerId() == 200 &&
              map->getTile(dstPos)->getItemCount() == 0,
          "border-only drag undo must restore border to source");
  require(!session.getHistoryManager().redo(map, nullptr, &sel).empty(), "border-only drag redo failed");
  require(map->getTile(dstPos) && map->getTile(dstPos)->getItemCount() == 1 &&
              map->getTile(dstPos)->getItem(0)->getServerId() == 200 &&
              map->getTile(srcPos)->getItemCount() == 0,
          "border-only drag redo must reapply border move");

  // 3. Pasting a single copied border item with AutoBorder ON must also survive without wipe.
  CopyBuffer copyBuf;
  ClipboardService clipboard(copyBuf);
  sel.clear();
  sel.addEntity(SelectionEntry::forItem(dstPos, 0u, 200u));
  require(clipboard.copy(map, sel) == 1, "border-only copy failed");
  const Position pastePos{18, 9, 7}; // inside grass block
  session.startPaste(copyBuf.getTiles(), false);
  session.confirmPaste(pastePos, false);
  const auto *pastedTile = map->getTile(pastePos);
  require(pastedTile && pastedTile->getItemCount() == 1 &&
              pastedTile->getItem(0)->getServerId() == 200,
          "border-only paste with AutoBorder ON must preserve pasted border without ground re-borderize");
  require(!session.getHistoryManager().undo(map, nullptr, &sel).empty() &&
              map->getTile(pastePos)->getItemCount() == 0,
          "border-only paste undo must remove pasted border");
  require(!session.getHistoryManager().redo(map, nullptr, &sel).empty() &&
              map->getTile(pastePos)->getItemCount() == 1 &&
              map->getTile(pastePos)->getItem(0)->getServerId() == 200,
          "border-only paste redo must restore pasted border");

  auto hasItemId = [](const MapEditor::Domain::Tile *t, uint32_t sid) {
    if (!t) return false;
    for (const auto &it : t->getItems())
      if (it && it->getServerId() == sid) return true;
    return false;
  };

  // 4. Finding #1: PASTE_REPLACE with a groundless clipboard over existing ground
  //    must punch ground and re-borderize the punched hole + surrounding ground neighbors.
  const Position repNeighbor{18, 14, 7};
  const Position repPos{18, 15, 7};
  for (int32_t dy = -1; dy <= 1; ++dy)
    for (int32_t dx = -1; dx <= 1; ++dx)
      map->getOrCreateTile({repNeighbor.x + dx, repNeighbor.y + dy, 7})->setGround(makeTyped(100));
  const Position commonSrc{4, 4, 7};
  map->getOrCreateTile(commonSrc)->addItemDirect(makeTyped(300));
  CopyBuffer commonBuf;
  ClipboardService commonClip(commonBuf);
  sel.clear();
  sel.addEntity(SelectionEntry::forItem(commonSrc, 0u, 300u));
  require(commonClip.copy(map, sel) == 1, "groundless common item copy failed");
  session.startPaste(commonBuf.getTiles(), true);
  session.confirmPaste(repPos, true);
  const auto *repTile = map->getTile(repPos);
  require(repTile && !repTile->hasGround() && hasItemId(repTile, 300) &&
              hasItemId(repTile, 200) && hasItemId(map->getTile(repNeighbor), 205),
          "PASTE_REPLACE with groundless clipboard must punch ground and re-borderize neighbors");
  require(!session.getHistoryManager().undo(map, nullptr, &sel).empty() &&
              map->getTile(repPos) && map->getTile(repPos)->hasGround() &&
              !hasItemId(map->getTile(repPos), 300) &&
              !hasItemId(map->getTile(repNeighbor), 205),
          "PASTE_REPLACE undo must restore ground and clear borders");
  require(!session.getHistoryManager().redo(map, nullptr, &sel).empty() &&
              map->getTile(repPos) && !map->getTile(repPos)->hasGround() &&
              hasItemId(map->getTile(repPos), 300) &&
              hasItemId(map->getTile(repNeighbor), 205),
          "PASTE_REPLACE redo must reapply punch and borders");

  // 5. Finding #2: untyped border item (item->getType() == nullptr) resolves via ClientDataService.
  const Position untypedPos{10, 14, 7};
  auto *untypedTile = map->getOrCreateTile(untypedPos);
  untypedTile->setGround(makeTyped(100));
  untypedTile->addItemDirect(std::make_unique<Item>(200));
  require(untypedTile->getItem(0)->getType() == nullptr, "test setup requires untyped border item");
  sel.clear();
  settings.use_pixel_perfect = false;
  settings.border_is_ground = true;
  input.onLeftClick(untypedPos, 0, {16.0f, 16.0f}, &session);
  require(sel.isGroundSelected(untypedPos) && sel.isItemSelected(untypedPos, 0) &&
              sel.size() == 2,
          "Standard + border_is_ground=true must group untyped border item with ground via ClientDataService");
  sel.clear();
  settings.border_is_ground = false;
  input.onLeftClick(untypedPos, 0, {16.0f, 16.0f}, &session);
  require(!sel.isGroundSelected(untypedPos) && sel.isItemSelected(untypedPos, 0) &&
              sel.size() == 1,
          "Standard + border_is_ground=false must select untyped border only");
  sel.clear();
  settings.use_pixel_perfect = true;
  settings.border_is_ground = true;
  input.onLeftClick(untypedPos, 0, {16.0f, 16.0f}, &session);
  require(!sel.isGroundSelected(untypedPos) && sel.isItemSelected(untypedPos, 0) &&
              sel.size() == 1,
          "Pixel Perfect must select untyped border only even when border_is_ground=true");

  // 6. Pixel Perfect onRightClick and onDoubleClick with border_is_ground=true select border only.
  const Position ppPos{10, 16, 7};
  auto *ppTile = map->getOrCreateTile(ppPos);
  ppTile->setGround(makeTyped(100));
  ppTile->addItemDirect(makeTyped(200));
  settings.use_pixel_perfect = true;
  settings.border_is_ground = true;
  sel.clear();
  input.onRightClick(ppPos, 0, {16.0f, 16.0f}, &session);
  require(sel.isItemSelected(ppPos, 0) && !sel.isGroundSelected(ppPos) && sel.size() == 1,
          "Pixel Perfect onRightClick must select border only even when border_is_ground=true");
  sel.clear();
  input.onDoubleClick(ppPos, {16.0f, 16.0f}, &session);
  require(sel.isItemSelected(ppPos, 0) && !sel.isGroundSelected(ppPos) && sel.size() == 1,
          "Pixel Perfect onDoubleClick must select border only even when border_is_ground=true");
}

} // namespace
