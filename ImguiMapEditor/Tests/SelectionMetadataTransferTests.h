#pragma once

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
  using MapEditor::Domain::TileFlag;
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
  sel.selectItem(&map, src, 0);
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
  sel.selectItem(&map, src, 0);
  require(clipboard.cut(&map, sel, &hist) == 1, "item-only cut failed");
  require(st->hasFlag(TileFlag::ProtectionZone) && zs->hasZoneId(src, 3),
          "item-only cut must preserve tile flags and zone_ids");
  sel.clear();
  sel.selectGround(&map, src);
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
  sel.selectGround(&map, src);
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
  sel.selectGround(&map, mvDst);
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

} // namespace
