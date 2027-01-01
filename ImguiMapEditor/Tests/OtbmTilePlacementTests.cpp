#include "Tests/TestEntry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/OpaqueTileData.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmTileItemPlacement.h"
#include "IO/Otbm/OtbmWriter.h"
#include "OtbmTilePlacementHelpers.h"
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using OtbmPlacementTest::TempDirGuard;
using OtbmPlacementTest::countSubsequence;
using OtbmPlacementTest::makePlacementStore;
using OtbmPlacementTest::readFileBytes;
using OtbmPlacementTest::require;
using OtbmPlacementTest::startTileArea;
using OtbmPlacementTest::writeMinimalFooter;
using OtbmPlacementTest::writeMinimalHeader;

// Port of all 15 checks from E:\Github\REDUX-WX\tests\test_otbm_tile_item_placement.cpp
void testPurePlacementTable() {
  // 5 TileAttribute checks
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::TileAttribute, .is_ground_tile = true}) == OtbmTileItemAction::PlaceAsGround, "TileAttr ground");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::TileAttribute, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101}) == OtbmTileItemAction::PlaceAsGround, "TileAttr equiv border w/ base");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::TileAttribute, .is_ground_tile = true, .is_border = true}) == OtbmTileItemAction::PlaceAsGround, "TileAttr ground border base=0");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::TileAttribute}) == OtbmTileItemAction::InsertIntoTileItems, "TileAttr non-ground on empty");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::TileAttribute, .tile_has_ground = true, .tile_ground_id = 101}) == OtbmTileItemAction::InsertIntoTileItems, "TileAttr non-ground on ground");

  // ChildNode checks (P1-04 & P2-06: first ground always placed in ground_ except void border;
  // 2nd ground NEVER inserted into tile.items_ — DropDuplicateGround on TFS complex/invalid/house/after-items,
  // ReplaceGround on Canary or TFS consecutive plain grounds).
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_id = 101, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101}) == OtbmTileItemAction::PlaceAsGround, "ChildNode heal 101+364");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_id = 357, .tile_ground_base_id = 101, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101}) == OtbmTileItemAction::PlaceAsGround, "ChildNode heal 357+359");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_is_complex = true, .tile_ground_id = 101, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101}) == OtbmTileItemAction::ReplaceGround, "ChildNode TFS consecutive ground replaces complex ground (P1-13)");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_is_complex = true, .tile_ground_id = 101, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101, .last_ground_wins_always = true}) == OtbmTileItemAction::ReplaceGround, "ChildNode Canary last-ground-wins on complex ground");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_is_complex = true, .tile_ground_id = 357, .tile_ground_base_id = 101, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101}) == OtbmTileItemAction::ReplaceGround, "ChildNode TFS consecutive ground replaces complex border ground (P1-13)");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_is_invalid = true, .tile_ground_id = 101, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101}) == OtbmTileItemAction::DropDuplicateGround, "ChildNode TFS protect invalid ground");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_id = 4526, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101}) == OtbmTileItemAction::ReplaceGround, "ChildNode TFS consecutive plain ground replaces");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_has_items = true, .tile_ground_id = 4526, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101}) == OtbmTileItemAction::DropDuplicateGround, "ChildNode TFS ground after items dropped");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_id = 4526, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101, .last_ground_wins_always = false, .is_house_tile = true}) == OtbmTileItemAction::DropDuplicateGround, "ChildNode TFS house duplicate ground dropped");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_id = 101, .is_ground_tile = true, .is_border = true}) == OtbmTileItemAction::ReplaceGround, "ChildNode consecutive ground never enters items_");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_id = 231, .is_ground_tile = false, .is_border = true, .border_base_ground_id = 231}) == OtbmTileItemAction::InsertIntoTileItems, "ChildNode non-ground overlay on ground");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .is_ground_tile = false, .is_border = true}) == OtbmTileItemAction::InsertIntoTileItems, "ChildNode non-ground overlay on empty");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .is_ground_tile = true, .is_border = true}) == OtbmTileItemAction::PlaceAsGround, "ChildNode standalone ground border placed as ground (P1-13)");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_items = true, .is_ground_tile = true, .is_border = true}) == OtbmTileItemAction::PlaceAsGround, "ChildNode standalone ground border w/ items placed as ground (P1-13)");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101}) == OtbmTileItemAction::PlaceAsGround, "ChildNode sole equiv border");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_items = true, .is_ground_tile = true, .is_border = true, .border_base_ground_id = 101}) == OtbmTileItemAction::PlaceAsGround, "ChildNode P2-06 first ground after item");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .is_ground_tile = true}) == OtbmTileItemAction::PlaceAsGround, "ChildNode complex ground on empty");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_ground_id = 101, .is_ground_tile = true}) == OtbmTileItemAction::ReplaceGround, "ChildNode consecutive ground replaces on plain tile");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_has_items = true, .tile_ground_id = 101, .is_ground_tile = true, .last_ground_wins_always = false, .is_house_tile = false}) == OtbmTileItemAction::DropDuplicateGround, "ChildNode TFS 2nd ground after item dropped");
  require(DecideOtbmTileItemPlacement({.slot = OtbmItemSlot::ChildNode, .tile_has_ground = true, .tile_has_items = true, .tile_ground_id = 101, .is_ground_tile = true, .last_ground_wins_always = true, .is_house_tile = true}) == OtbmTileItemAction::ReplaceGround, "ChildNode Canary 2nd ground always replaces");
}

void testGroundlessRailingsVoidAndHealing(const fs::path &dir,
                                           const ItemDefinitionStore &store) {
  require(store.getItemTypeByServerId(1571)->border_base_ground_id == 0,
          "setBorderBaseGroundId must ignore non-ground items");
  const fs::path p = dir / "placement_end2end.otbm";
  {
    NodeFileWriteHandle w(p, "OTBM");
    writeMinimalHeader(w, OtbmVersion::V2);
    startTileArea(w, 100, 100, 7);

    // (100,100) groundless 1571 railing, (101,100) groundless 1573 railing
    for (auto [dx, id] : {std::pair<uint8_t, uint16_t>{0, 1571}, {1, 1573}}) {
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(dx); w.writeU8(0);
      w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(id); w.endNode();
      w.endNode();
    }
    // (102,100) non-ground OTBM_ATTR_ITEM (2001) + ground ChildNode (101)
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(2); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(2001);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(101); w.endNode();
    w.endNode();
    // (103,100) standalone void border (3140, base=0) stays in items_
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(3); w.writeU8(0);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(3140); w.endNode();
    w.endNode();
    // (104,100) legacy base 101 + equiv border 364 -> heals to ground=364, items=[]
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(4); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(101);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(364); w.endNode();
    w.endNode();
    // (105,100) complex ground 101 (aid=123) + equiv border 364 -> protected!
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(5); w.writeU8(0);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item));
    w.writeU16(101);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId)); w.writeU16(123);
    w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(364); w.endNode();
    w.endNode();
    // (106,100) invalid inline ground 9999 + equiv border 364 -> protected!
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(6); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(9999);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(364); w.endNode();
    w.endNode();
    // (107,100) non-ground OTBM_ATTR_ITEM (2001) + void border (3140)
    // and (108,100) two unknown inline OTBM_ATTR_ITEMs (9991, 9992)
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(8); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(9991);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(9992);
    w.endNode();

    w.endNode(); // TileArea
    writeMinimalFooter(w);
  }

  const auto res = OtbmReader::read(p, &store);
  require(res.success && res.map, "Failed to read placement map: " + res.error);
  const auto *t1571 = res.map->getTile(Position{100, 100, 7});
  const auto *t1573 = res.map->getTile(Position{101, 100, 7});
  require(t1571 && !t1571->hasGround() && t1571->getItemCount() == 1 && t1571->getItem(0)->getServerId() == 1571, "1571 must stay in items_");
  require(t1573 && !t1573->hasGround() && t1573->getItemCount() == 1 && t1573->getItem(0)->getServerId() == 1573, "1573 must stay in items_");

  const auto *tSwap = res.map->getTile(Position{102, 100, 7});
  require(tSwap && tSwap->hasGround() && tSwap->getGround()->getServerId() == 101 &&
              tSwap->getItemCount() == 1 && tSwap->getItem(0)->getServerId() == 2001,
          "P2-06 placement contract: non-ground inline 2001 + ground child 101 places 101 as ground, items=[2001]");

  const auto *tVoid = res.map->getTile(Position{103, 100, 7});
  require(tVoid && tVoid->hasGround() && tVoid->getGround()->getServerId() == 3140 &&
              tVoid->getItemCount() == 0,
          "P1-13: Standalone ground-typed border 3140 must be placed in ground_ (matching all 6 servers)");

  const auto *tHeal = res.map->getTile(Position{104, 100, 7});
  require(tHeal && tHeal->hasGround() && tHeal->getGround()->getServerId() == 364 && tHeal->getItemCount() == 0,
          "Legacy 101+364 must heal to ground=364, items=[]");

  const auto *tCpx = res.map->getTile(Position{105, 100, 7});
  require(tCpx && tCpx->hasGround() && tCpx->getGround()->getServerId() == 364 &&
              tCpx->getItemCount() == 0,
          "P1-13: Consecutive 2nd ground replaces complex ground on plain TFS tile (matching all 4 TFS servers)");

  const auto *tInv = res.map->getTile(Position{106, 100, 7});
  require(tInv && tInv->hasGround() && tInv->getGround()->isInvalidOtbmItem() &&
              tInv->getGround()->getInvalidOtbmData()->kind == InvalidOtbmItemKind::MissingGround &&
              tInv->getItemCount() == 0,
          "P1-04: Invalid inline ground must be protected and duplicate ground 364 dropped (never in items_)");

  const auto *tTwoUnk = res.map->getTile(Position{108, 100, 7});
  require(tTwoUnk && tTwoUnk->hasGround() && tTwoUnk->getGround()->getServerId() == 9991 &&
              tTwoUnk->getItemCount() == 1 && tTwoUnk->getItem(0)->getServerId() == 9992,
          "2nd unknown OTBM_ATTR_ITEM must append to items_.end()");
}

void testInvalidInlineNoDoubleWriteAndUnknownChild(const fs::path &dir,
                                                   const ItemDefinitionStore &store) {
  const fs::path p = dir / "invalid_inline.otbm";
  {
    NodeFileWriteHandle w(p, "OTBM");
    writeMinimalHeader(w, OtbmVersion::V2);
    startTileArea(w, 10, 10, 7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(0x5678);
    // Unknown ChildNode item 0x4321 with nested child node inside
    w.startNode(static_cast<uint8_t>(OtbmNode::Item));
    w.writeU16(0x4321);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(2001); w.endNode();
    w.endNode();
    w.endNode();
    w.endNode();
    writeMinimalFooter(w);
  }

  const auto r1 = OtbmReader::read(p, &store);
  require(r1.success && r1.map, "Failed to read invalid_inline.otbm");
  const auto *t = r1.map->getTile(Position{10, 10, 7});
  require(t && t->hasGround() && t->getGround()->isInvalidOtbmItem(), "Missing invalid ground");
  const auto *gInv = t->getGround()->getInvalidOtbmData();
  require(gInv->kind == InvalidOtbmItemKind::MissingGround, "Expected MissingGround");
  require(gInv->rawInlineBytes == (std::vector<uint8_t>{0x78, 0x56}),
          "rawInlineBytes must NOT include leading 0x09 (OTBM_ATTR_ITEM)");

  require(t->getItemCount() == 1 && t->getItem(0)->isInvalidOtbmItem(), "Missing invalid child");
  const auto *cInv = t->getItem(0)->getInvalidOtbmData();
  require(cInv->kind == InvalidOtbmItemKind::MissingItem && cInv->hasRawNode() &&
              cInv->rawNode->children.size() == 1,
          "Unknown ChildNode must preserve recursive rawNode as MissingItem");

  const fs::path rt = dir / "invalid_inline_rt.otbm";
  require(OtbmWriter::write(rt, *r1.map, OtbmVersion::V2, &store).success, "RT write failed");
  const auto rawRt = readFileBytes(rt);
  require(countSubsequence(rawRt, {0x09, 0x09, 0x78, 0x56}) == 0,
          "Round-trip double-wrote leading 0x09 before rawInlineBytes!");
  require(countSubsequence(rawRt, {0x09, 0x78, 0x56}) == 1,
          "Round-trip must contain exactly one 0x09 0x78 0x56 sequence");

  const auto r2 = OtbmReader::read(rt, &store);
  require(r2.success && r2.map, "Failed to re-read round-tripped invalid_inline");
  const auto *t2 = r2.map->getTile(Position{10, 10, 7});
  require(t2 && t2->getGround()->getServerId() == 0x5678 &&
              t2->getGround()->getInvalidOtbmData()->rawInlineBytes ==
                  (std::vector<uint8_t>{0x78, 0x56}) &&
              t2->getItemCount() == 1 && t2->getItem(0)->getServerId() == 0x4321 &&
              t2->getItem(0)->getInvalidOtbmData()->rawNode->children.size() == 1,
          "Round-trip corrupted invalid inline/child payloads");
}

void testHouseCoordsAndUnknownItemsV1V2(const fs::path &dir,
                                        const ItemDefinitionStore &store) {
  // HouseTile house_id==0 rejected, truncated house_id fallback + warning,
  // coordinate overflow >= 65536 and z > 15 rejected.
  const fs::path p = dir / "house_and_bounds.otbm";
  {
    NodeFileWriteHandle w(p, "OTBM");
    writeMinimalHeader(w, OtbmVersion::V2);
    startTileArea(w, 100, 100, 7);
    w.startNode(static_cast<uint8_t>(OtbmNode::HouseTile));
    w.writeU8(0); w.writeU8(0); w.writeU32(0); // house_id == 0
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(101);
    w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::HouseTile));
    w.writeU8(1); w.writeU8(0); w.writeU8(0xAA); // truncated u32 house_id
    w.endNode();
    w.endNode(); // TileArea
    // x overflow: base_x=65535 + off=1 = 65536
    startTileArea(w, 65535, 100, 7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(1); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(101);
    w.endNode();
    w.endNode();
    // z > 15
    startTileArea(w, 100, 100, 16);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(2); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(101);
    w.endNode();
    w.endNode();
    writeMinimalFooter(w);
  }
  const auto res = OtbmReader::read(p, &store);
  require(res.success && res.map, "house_and_bounds read failed");
  require(res.map->getHouse(0) == nullptr, "House(0) must never be created");
  require(res.map->getTile(Position{100, 100, 7}) &&
              res.map->getTile(Position{100, 100, 7})->getHouseId() == 0,
          "house_id=0 tile must become non-house");
  require(res.map->getTile(Position{101, 100, 7}) &&
              res.map->getTile(Position{101, 100, 7})->getHouseId() == 0 &&
              !res.warnings.empty(),
          "Truncated house_id must fallback to 0 with warning");
  require(res.map->getTile(Position{0, 100, 7}) == nullptr,
          "Coordinate overflow must not wrap mod 65536");
  require(res.map->getTile(Position{102, 100, 16}) == nullptr, "z > 15 must be rejected");

  // Duplicate HouseTile dedup & stale house cleanup on overwrite
  ChunkedMap hmap;
  hmap.createNew(64, 64, 1098);
  const Position hpos{10, 10, 7};
  auto *ht = hmap.getOrCreateTile(hpos);
  ht->setHouseId(1);
  require(hmap.addHouseTile(1, hpos) && !hmap.addHouseTile(1, hpos), "Duplicate addHouseTile must dedup");
  require(hmap.getHouse(1)->tiles.size() == 1, "House 1 should have 1 tile");
  require(hmap.addHouseTile(2, hpos), "Overwrite addHouseTile to house 2 failed");
  require(hmap.getHouse(1)->tiles.empty() && hmap.getHouse(2)->tiles.size() == 1,
          "Stale house 1 reference must be cleaned on overwrite to house 2");
  require(!hmap.addHouseTile(0, hpos), "addHouseTile(0) must return false");

  // V1 compact ground (stackable/splash/fluid count=1 emits child OTBM_ITEM) & V1 unknown item
  ChunkedMap v1map;
  v1map.createNew(64, 64, 760, static_cast<uint32_t>(OtbmVersion::V1), 1, 1);
  auto *tv1 = v1map.getOrCreateTile(Position{5, 5, 7});
  auto gCoin = std::make_unique<Item>(2148, 1);
  gCoin->setType(store.getItemTypeByServerId(2148));
  tv1->setGround(std::move(gCoin));
  auto unkV1 = std::make_unique<Item>(9876, 1);
  unkV1->setActionId(333);
  tv1->addItem(std::move(unkV1));
  const fs::path v1p = dir / "v1_rules.otbm";
  require(OtbmWriter::write(v1p, v1map, OtbmVersion::V1, &store).success, "V1 write failed");
  const auto v1Bytes = readFileBytes(v1p);
  // Unknown item 9876 (0x94, 0x26) must be immediately followed by ActionId (0x04), NOT bogus 0x01!
  require(countSubsequence(v1Bytes, {0x94, 0x26, 0x04}) == 1 &&
              countSubsequence(v1Bytes, {0x94, 0x26, 0x01}) == 0,
          "V1 unknown item must NOT emit bogus 0x01 inline count");
  // Stackable 2148 (0x64, 0x08) must emit as ChildNode OTBM_ITEM (0x06, 0x64, 0x08, 0x01)
  require(countSubsequence(v1Bytes, {0xFE, 0x06, 0x64, 0x08, 0x01, 0xFF}) == 1,
          "V1 compact stackable ground must emit child OTBM_ITEM with count");

  const auto v1Read = OtbmReader::read(v1p, &store);
  require(v1Read.success && v1Read.map, "V1 read failed");
  const auto *v1t = v1Read.map->getTile(Position{5, 5, 7});
  require(v1t && v1t->getItemCount() == 2, "V1 items missing");
  bool sawUnkAid = false;
  for (const auto &it : v1t->getItems()) {
    if (it->getServerId() == 9876 && it->getActionId() == 333) sawUnkAid = true;
  }
  require(sawUnkAid, "V1 unknown item read must not eat ActionId 333");

  // V2+ compact ground count == 0 round-trips as 0
  ChunkedMap v2c;
  v2c.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V2), 3, 57);
  auto *tv2 = v2c.getOrCreateTile(Position{6, 6, 7});
  auto gZero = std::make_unique<Item>(101, 0);
  gZero->setType(store.getItemTypeByServerId(101));
  tv2->setGround(std::move(gZero));
  const fs::path v2p = dir / "v2_count0.otbm";
  require(OtbmWriter::write(v2p, v2c, OtbmVersion::V2, &store).success, "V2 count=0 write failed");
  const auto v2r = OtbmReader::read(v2p, &store);
  require(v2r.success && v2r.map && v2r.map->getTile(Position{6, 6, 7})->getGround()->getCount() == 0,
          "V2+ compact ground count=0 must round-trip as 0");
}

void testZonesFlagsEmptyTileAndNonV4Ground(const fs::path &dir,
                                           const ItemDefinitionStore &store) {
  // OTBM_TILE_ZONE V1-V4 preserved recursively as opaque
  const fs::path zOpaque = dir / "zone_v4_opaque.otbm";
  {
    NodeFileWriteHandle w(zOpaque, "OTBM");
    writeMinimalHeader(w, OtbmVersion::V4);
    startTileArea(w, 20, 20, 7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::TileFlags)); w.writeU32(0x01u | (1u << 12));
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::TileFlags)); w.writeU32(0x04u | (1u << 13));
    w.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
    w.writeU16(1); w.writeU16(7);
    w.startNode(25); w.writeU8(0x5A); w.endNode();
    w.endNode();
    w.endNode();
    w.endNode();
    writeMinimalFooter(w);
  }
  const auto zr4 = OtbmReader::read(zOpaque, &store);
  require(zr4.success && zr4.map, "V4 zone opaque read failed");
  const auto *zt4 = zr4.map->getTile(Position{20, 20, 7});
  require(zt4 && zr4.map->getCanaryZoneStore() == nullptr &&
              (!zt4->getOpaqueData() || zt4->getOpaqueData()->opaqueChildNodes.empty()) &&
              !zr4.warnings.empty(),
          "P1-12: Malformed TileZone with subchild must be dropped with warning (never preserved as opaque)");
  require(zt4->hasFlag(TileFlag::ProtectionZone) && !zt4->hasFlag(TileFlag::NoPvp) &&
              zt4->getOpaqueData() &&
              zt4->getOpaqueData()->unknownMapFlags == ((1u << 12) | (1u << 13)),
          "Duplicate OTBM_ATTR_TILE_FLAGS must enforce PZ > NoPvp exclusion while OR-ing unknown bits");

  // hasSameState distinguishes opaque_data
  Tile a(Position{1, 1, 7}), b(Position{1, 1, 7});
  a.orUnknownMapFlags(1u << 10);
  require(!a.hasSameState(&b), "hasSameState must distinguish opaque_data");

  // V5 TileZone sorted/deduped, rejects zoneId == 0, warns saving Canary zones to TFS target (P1-12)
  const fs::path zV5 = dir / "zone_v5.otbm";
  {
    NodeFileWriteHandle w(zV5, "OTBM");
    writeMinimalHeader(w, OtbmVersion::V5);
    startTileArea(w, 20, 20, 7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
    w.writeU16(4); w.writeU16(42); w.writeU16(0); w.writeU16(7); w.writeU16(42);
    w.endNode();
    w.endNode();
    w.endNode();
    writeMinimalFooter(w);
  }
  const auto zr5 = OtbmReader::read(zV5, &store);
  require(zr5.success && zr5.map, "V5 zone read failed");
  const auto *zs5 = zr5.map->getCanaryZoneStore();
  require(zs5 && zs5->getZoneIds(Position{20, 20, 7}) == (std::vector<uint16_t>{7, 42}),
          "V5 zones must be sorted, deduped, reject 0");
  OtbmWriteOptions tfsWriteOpts;
  tfsWriteOpts.rules = resolveFormatRules(MapFormatProfile{.server_family = ServerFamily::Tfs});
  const auto wZonedTfs = OtbmWriter::write(dir / "zoned_tfs.otbm", *zr5.map, OtbmVersion::V2,
                                           &store, OtbmConversionMode::None,
                                           OtbmWriteTarget::Otbm, nullptr, tfsWriteOpts);
  require(wZonedTfs.success && !wZonedTfs.warnings.empty() &&
              wZonedTfs.diagnostics.omitted_disallowed_zone_tiles == 1u,
          "P1-12: Saving Canary zoned map to TFS target must drop TileZone and emit family-based warning");

  // Bare empty allocated tiles skipped on save; non-V4 ground_id > 0xFFFF emits warning
  ChunkedMap emptyAndExt;
  emptyAndExt.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V2), 3, 57);
  (void)emptyAndExt.getOrCreateTile(Position{1, 1, 7});
  auto *extT = emptyAndExt.getOrCreateTile(Position{2, 2, 7});
  auto eg = std::make_unique<Item>(70000);
  eg->setType(store.getItemTypeByServerId(70000));
  extT->setGround(std::move(eg));
  const auto wExt = OtbmWriter::write(dir / "empty_and_ext.otbm", emptyAndExt, OtbmVersion::V2, &store);
  require(wExt.success && wExt.tiles_written == 1 && !wExt.warnings.empty(),
          "Empty tile must be skipped and non-V4 ground_id > 0xFFFF must emit warning");
}

void testOtbmLoadTopOrderSortAndGroundChildSafety(const fs::path &dir) {
  ItemDefinitionStore store;
  auto mk = [](uint32_t sid, ItemGroup grp, ItemFlag flags = ItemFlag::None,
               int8_t order = 0, uint16_t base = 0) {
    ItemType it;
    it.server_id = sid;
    it.client_id = sid;
    it.group = grp;
    it.flags = flags;
    it.always_on_top_order = order;
    it.border_base_ground_id = base;
    return it;
  };
  store.setItems({
      mk(101, ItemGroup::Ground, ItemFlag::FullTile, 0, 0),
      mk(364, ItemGroup::Ground, ItemFlag::FullTile | ItemFlag::AlwaysOnBottom, 1, 101),
      mk(3140, ItemGroup::Ground, ItemFlag::FullTile | ItemFlag::AlwaysOnBottom, 1, 0),
      mk(4793, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1, 0),
      mk(4464, ItemGroup::None, ItemFlag::AlwaysOnBottom, 2, 0),
      mk(2001, ItemGroup::None, ItemFlag::None, 0, 0),
      mk(3001, ItemGroup::None, ItemFlag::OnTop, 3, 0),
  });

  const fs::path p = dir / "load_toporder_sort.otbm";
  {
    NodeFileWriteHandle w(p, "OTBM");
    writeMinimalHeader(w, OtbmVersion::V2);
    startTileArea(w, 50, 50, 7);

    // (50,50): inverted [4464(ord=2), 4793(ord=1)] heals to [4793, 4464]
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(101);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(4464); w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(4793); w.endNode();
    w.endNode();

    // (51,50): mixed [common 2001, OnTop 3001, ord=2 4464, ord=1 4793] -> [4793, 4464, 2001, 3001]
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(1); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(101);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(2001); w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(3001); w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(4464); w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(4793); w.endNode();
    w.endNode();

    // (52,50): complex ground 101 + ord=2 4464 + ground-typed equiv border 364(ord=1)
    // must NOT overwrite complex ground AND must sort 364 before 4464 in items_.
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(2); w.writeU8(0);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item));
    w.writeU16(101);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId)); w.writeU16(77);
    w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(4464); w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(364); w.endNode();
    w.endNode();

    // (53,50): non-ground inline 2001 + ground child 101 keeps !hasGround(), items=[2001, 101]
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(3); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(2001);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(101); w.endNode();
    w.endNode();

    // (54,50): standalone void ground-typed border 3140 stays in items_, !hasGround()
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(4); w.writeU8(0);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(3140); w.endNode();
    w.endNode();

    w.endNode(); // TileArea
    writeMinimalFooter(w);
  }

  const auto res = OtbmReader::read(p, &store);
  require(res.success && res.map, "load_toporder_sort read failed: " + res.error);

  const auto *t0 = res.map->getTile(Position{50, 50, 7});
  require(t0 && t0->getItemCount() == 2 &&
              t0->getItem(0)->getServerId() == 4793 &&
              t0->getItem(1)->getServerId() == 4464,
          "OTBM load must heal inverted [4464(ord=2), 4793(ord=1)] to [4793, 4464]");

  const auto *t1 = res.map->getTile(Position{51, 50, 7});
  require(t1 && t1->getItemCount() == 4 &&
              t1->getItem(0)->getServerId() == 4793 &&
              t1->getItem(1)->getServerId() == 4464 &&
              t1->getItem(2)->getServerId() == 2001 &&
              t1->getItem(3)->getServerId() == 3001,
          "OTBM load must sort ord=1 < ord=2 before common and OnTop items");

  const auto *t2 = res.map->getTile(Position{52, 50, 7});
  require(t2 && t2->hasGround() && t2->getGround()->getServerId() == 101 &&
              t2->getGround()->getActionId() == 77 && t2->getItemCount() == 1 &&
              t2->getItem(0)->getServerId() == 4464,
          "P1-04: OTBM load must drop 2nd ground 364 on complex ground while keeping 4464");

  const auto *t3 = res.map->getTile(Position{53, 50, 7});
  require(t3 && t3->hasGround() && t3->getGround()->getServerId() == 101 &&
              t3->getItemCount() == 1 && t3->getItem(0)->getServerId() == 2001,
          "P2-06: OTBM load must place ground child 101 in ground_ even after inline 2001");

  const auto *t4 = res.map->getTile(Position{54, 50, 7});
  require(t4 && t4->hasGround() && t4->getGround()->getServerId() == 3140 &&
              t4->getItemCount() == 0,
          "P1-13: OTBM load must place standalone ground-typed border 3140 in ground_");
}

} // namespace

#include "OtbmRealData760BorderTests.h"

TME_TEST_MAIN(OtbmTilePlacementTests) {
  try {
    TempDirGuard tmp("tme-otbm-tile-placement-tests");
    const ItemDefinitionStore store = makePlacementStore();
    testPurePlacementTable();
    testGroundlessRailingsVoidAndHealing(tmp.path, store);
    testInvalidInlineNoDoubleWriteAndUnknownChild(tmp.path, store);
    testHouseCoordsAndUnknownItemsV1V2(tmp.path, store);
    testZonesFlagsEmptyTileAndNonV4Ground(tmp.path, store);
    testOtbmLoadTopOrderSortAndGroundChildSafety(tmp.path);
    testRealData760GroundBordersOptionA(tmp.path);
    std::cout << "OtbmTilePlacementTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "OtbmTilePlacementTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
