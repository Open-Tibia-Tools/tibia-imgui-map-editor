#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Domain/History/HistoryManager.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Search/MissingGroundRules.h"
#include "Domain/Search/SearchSessionState.h"
#include "Domain/Search/SearchTypes.h"
#include "Services/Map/ItemPropertyClearService.h"
#include "Services/Search/ItemCatalogService.h"
#include "Services/Search/MapSearchScanner.h"
#include "Services/Search/MissingGroundClassifier.h"
#include "Services/ViewSettings.h"
#include "Tests/SearchTestFixtures.h"

namespace {

using namespace SearchTests;
using MapEditor::Domain::History::HistoryManager;
using MapEditor::Domain::Search::FindItemQuery;
using MapEditor::Domain::Search::MissingGroundReason;
using MapEditor::Domain::Search::SearchCategory;
using MapEditor::Domain::Search::SearchQuery;
using MapEditor::Domain::Search::SearchScope;
using MapEditor::Services::ViewSettings;
using MapEditor::Services::Map::clearBatchItemProperties;
using MapEditor::Services::Map::clearSingleItemProperties;
using MapEditor::Services::Map::hasClearableItemProperties;
using MapEditor::Services::Search::ItemCatalogService;
using MapEditor::Services::Search::MissingGroundClassifier;

[[nodiscard]] ScanOutput runScanWithBudget(MapSearchScanner &scanner,
                                           const MapSearchJobContext &ctx,
                                           std::chrono::microseconds budget,
                                           size_t *out_steps = nullptr) {
  scanner.start(ctx);
  size_t steps = 0;
  while (!scanner.step(budget)) ++steps;
  ++steps;
  if (out_steps) *out_steps = steps;
  require(scanner.isFinished() && !scanner.getProgress().active,
          "scanner must finish cleanly");
  ScanOutput out;
  scanner.takeResults(out.groups, out.total_matches);
  return out;
}

void requireScanOutputsBitIdentical(const ScanOutput &a, const ScanOutput &b,
                                    std::string_view label) {
  const std::string p = std::string(label) + ": ";
  require(a.total_matches == b.total_matches, p + "total_matches mismatch");
  require(a.groups.size() == b.groups.size(), p + "group count mismatch");
  for (size_t gi = 0; gi < a.groups.size(); ++gi) {
    const auto &ga = a.groups[gi];
    const auto &gb = b.groups[gi];
    require(ga.key_kind == gb.key_kind && ga.item_id == gb.item_id &&
                ga.client_id == gb.client_id && ga.subtype == gb.subtype &&
                ga.title == gb.title && ga.creature_name == gb.creature_name &&
                ga.is_npc == gb.is_npc && ga.expanded == gb.expanded,
            p + "group metadata mismatch");
    require(ga.entries.size() == gb.entries.size(),
            p + "group entry count mismatch");
    for (size_t ei = 0; ei < ga.entries.size(); ++ei) {
      const auto &ea = ga.entries[ei];
      const auto &eb = gb.entries[ei];
      require(ea.position == eb.position && ea.kind == eb.kind &&
                  ea.item_id == eb.item_id && ea.subtype == eb.subtype &&
                  ea.entity_instance_id == eb.entity_instance_id &&
                  ea.unique_id == eb.unique_id && ea.action_id == eb.action_id &&
                  ea.text == eb.text && ea.subtitle == eb.subtitle &&
                  ea.parent_container_name == eb.parent_container_name &&
                  ea.is_in_container == eb.is_in_container &&
                  ea.is_npc == eb.is_npc &&
                  ea.creature_name == eb.creature_name &&
                  ea.teleport_destination == eb.teleport_destination &&
                  ea.missing_ground_reason == eb.missing_ground_reason &&
                  ea.container_items.size() == eb.container_items.size(),
              p + "entry payload mismatch");
      for (size_t ci = 0; ci < ea.container_items.size(); ++ci) {
        const auto &ca = ea.container_items[ci];
        const auto &cb = eb.container_items[ci];
        require(ca.item_id == cb.item_id && ca.count == cb.count &&
                    ca.is_stackable == cb.is_stackable &&
                    ca.is_chargeable == cb.is_chargeable &&
                    ca.subtype == cb.subtype,
                p + "contained item summary mismatch");
      }
    }
  }
}

void populateMultiChunkDeterminismMap(ChunkedMap &map,
                                      const ClientDataService &data) {
  map.createNew(256, 256, 1098);
  // 30 populated chunks (6x5 across z=7 & z=6) -> exercises fork-join batches.
  uint16_t uid_seq = 1000;
  uint16_t aid_seq = 2000;
  for (int cy = 0; cy < 5; ++cy) {
    for (int cx = 0; cx < 6; ++cx) {
      const int16_t z = ((cx + cy) % 3 == 0) ? int16_t{6} : int16_t{7};
      const int32_t bx = cx * 32;
      const int32_t by = cy * 32;

      const Position p_item{bx + 2, by + 2, z};
      setTileGround(map, data, p_item);
      addTileItem(map, data, p_item, kPlainItemId)->setUniqueId(uid_seq++);
      addTileItem(map, data, p_item, kPickupItemId)->setActionId(aid_seq++);
      addTileItem(map, data, p_item, kWriteableId)
          ->setText("Note " + std::to_string(cx) + "," + std::to_string(cy));

      const Position p_cont{bx + 5, by + 4, z};
      setTileGround(map, data, p_cont);
      Item *bp = addTileItem(map, data, p_cont, kBackpackId);
      bp->setActionId(aid_seq++);
      bp->addContainerItem(makeTypedItem(data, kStackCoinId, 25));
      auto inner_bag = makeTypedItem(data, kBagId);
      auto inner_note = makeTypedItem(data, kWriteableId);
      inner_note->setText("Inner " + std::to_string(cx));
      inner_note->setUniqueId(uid_seq++);
      inner_bag->addContainerItem(std::move(inner_note));
      auto rune = makeTypedItem(data, kChargeRuneId, 1);
      rune->setCharges(8);
      inner_bag->addContainerItem(std::move(rune));
      bp->addContainerItem(std::move(inner_bag));

      const Position p_tp{bx + 8, by + 6, z};
      setTileGround(map, data, p_tp);
      addTileItem(map, data, p_tp, kTeleportId)
          ->setTeleportDestination({bx + 1, by + 1, z});

      const Position p_cr{bx + 10, by + 8, z};
      setTileGround(map, data, p_cr);
      if ((cx + cy) % 2 == 0) {
        setTileCreature(map, p_cr, "Demon", false, 60, 2);
      } else {
        setTileCreature(map, p_cr, "The Oracle", true, 30, 1);
      }

      setTileGround(map, data, {bx + 15, by + 14, z});
      setTileGround(map, data, {bx + 15, by + 16, z});
      addTileItem(map, data, {bx + 15, by + 15, z}, kWallId);

      setTileGround(map, data, {bx + 20, by + 14, z});
      setTileGround(map, data, {bx + 20, by + 16, z});
      setTileSpawn(map, {bx + 20, by + 15, z}, 2);

      // Cross-chunk upstream void: empty (bx-1, by+25) occluded by wall at bx.
      if (z == 7 && cx > 0 && ((cx - 1 + cy) % 3 != 0)) {
        setTileGround(map, data, {bx - 1, by + 24, 7});
        setTileGround(map, data, {bx - 1, by + 26, 7});
        setTileGround(map, data, {bx, by + 25, 7});
        addTileItem(map, data, {bx, by + 25, 7}, kWallId);
      }
    }
  }
}

void testParallelForkJoinDeterminism() {
  ClientDataService data;
  BrushRegistry brushes;
  populateMapTestClientData(data, &brushes);

  ChunkedMap map;
  populateMultiChunkDeterminismMap(map, data);
  size_t chunk_count = 0;
  map.forEachChunk([&](const auto *, int16_t) { ++chunk_count; });
  require(chunk_count >= 24, "determinism map must have >= 24 chunks");

  MapSearchScanner parallel_scanner;
  MapSearchScanner serial_scanner;
  const auto checkQuery = [&](const SearchQuery &query, std::string_view name) {
    const MapSearchJobContext ctx{
        .map = &map, .client_data = &data, .brush_registry = &brushes, .query = query};
    size_t serial_steps = 0;
    const ScanOutput par =
        runScanWithBudget(parallel_scanner, ctx, std::chrono::milliseconds(50));
    const ScanOutput ser = runScanWithBudget(
        serial_scanner, ctx, std::chrono::microseconds(0), &serial_steps);
    require(serial_steps >= 24 && par.total_matches > 0,
            std::string(name) + ": expected >=24 steps and matches");
    requireScanOutputsBitIdentical(par, ser, name);
  };

  checkQuery({.scope = SearchScope::Map, .categories = SearchCategory::Everything}, "Everything");
  checkQuery({.scope = SearchScope::Map, .categories = SearchCategory::Creature}, "Creature");
  checkQuery({.scope = SearchScope::Map, .categories = SearchCategory::MissingGround}, "MissingGround");
  checkQuery({.scope = SearchScope::Map, .categories = SearchCategory::Pickupable}, "Pickupable");
  checkQuery({.scope = SearchScope::Map,
              .categories = SearchCategory::ItemId,
              .target_item_ids = {kBackpackId, kPickupItemId, kTeleportId}},
             "MultiItemId");
  checkQuery({.scope = SearchScope::Map, .categories = SearchCategory::Everything}, "WarmPoolReuse");
}

void testMissingGroundChunkMaskAndCrossChunkVoids() {
  ClientDataService data;
  BrushRegistry brushes;
  populateMapTestClientData(data, &brushes);
  ChunkedMap map;
  map.createNew(128, 128, 1098);

  // Cross-chunk boundary voids (all 3 remain nullptr in chunk (0,0)):
  // E/W: x=31 occluded by x=32; N/S: y=31 by y=32; SE: (31,31) by (32,32).
  const Position void_ew{31, 10, 7}, void_ns{10, 31, 7}, void_se{31, 31, 7};
  for (const Position &p :
       {Position{31, 9, 7}, {31, 11, 7}, {30, 10, 7}, {32, 10, 7}, {9, 31, 7},
        {11, 31, 7}, {10, 32, 7}, {31, 30, 7}, {30, 31, 7}, {32, 31, 7},
        {31, 32, 7}, {32, 32, 7}, {15, 14, 7}, {15, 16, 7}, {20, 14, 7},
        {20, 16, 7}, {25, 14, 7}, {25, 16, 7}, {5, 14, 7}, {5, 16, 7},
        {5, 21, 7}, {4, 22, 7}, {32, 5, 6}}) {
    setTileGround(map, data, p);
  }
  addTileItem(map, data, {32, 10, 7}, kWallId);
  addTileItem(map, data, {10, 32, 7}, kWallId);
  addTileItem(map, data, {32, 32, 7}, kWallId);
  addTileItem(map, data, {15, 15, 7}, kWallId);      // interior wall
  addTileItem(map, data, {20, 15, 7}, kCarpetId);    // carpet w/o ground
  setTileSpawn(map, {25, 15, 7}, 2);                 // spawn w/o ground
  addTileItem(map, data, {5, 15, 7}, kBorderItemId); // border suppression
  addTileItem(map, data, {5, 22, 7}, kTrimCorniceId);// trim suppression
  addTileItem(map, data, {32, 5, 6}, kWallId);       // empty chunk (0,0,6) test

  require(map.getTile(void_ew) == nullptr && map.getTile(void_ns) == nullptr &&
              map.getTile(void_se) == nullptr,
          "cross-chunk void positions must stay unallocated (nullptr)");

  MissingGroundClassifier classifier(map, &data.getItemDefinitionStore(),
                                     &brushes);
  require(classifier.isPreparedFor(&data.getItemDefinitionStore(), &brushes),
          "classifier must report prepared for matching store & registry");

  const auto verifyChunkMask = [&](int32_t cx, int32_t cy, int16_t z) {
    std::array<uint64_t, 16> mask{};
    const bool any = classifier.evaluateChunkMask(map, cx, cy, z, mask);
    size_t hits = 0;
    for (int32_t ty = 0; ty < 32; ++ty) {
      for (int32_t tx = 0; tx < 32; ++tx) {
        const Position pos{cx * 32 + tx, cy * 32 + ty, z};
        const bool expected =
            classifier.evaluateTile(map, pos, map.getTile(pos)) !=
            MissingGroundReason::None;
        const uint32_t bit = static_cast<uint32_t>((ty << 5) | tx);
        const bool actual = ((mask[bit >> 6] >> (bit & 63u)) & 1ULL) != 0ULL;
        require(actual == expected, "evaluateChunkMask bit != evaluateTile");
        if (expected) ++hits;
      }
    }
    require(any == (hits > 0), "evaluateChunkMask return != non-zero mask");
    return mask;
  };

  const auto mask_00 = verifyChunkMask(0, 0, 7);
  (void)verifyChunkMask(1, 0, 7);
  (void)verifyChunkMask(0, 1, 7);
  (void)verifyChunkMask(1, 1, 7);
  (void)verifyChunkMask(0, 0, 6);

  const auto bitSet = [](const std::array<uint64_t, 16> &m, int32_t tx,
                         int32_t ty) noexcept {
    const uint32_t bit = static_cast<uint32_t>((ty << 5) | tx);
    return ((m[bit >> 6] >> (bit & 63u)) & 1ULL) != 0ULL;
  };
  require(bitSet(mask_00, 31, 10) && bitSet(mask_00, 10, 31) &&
              bitSet(mask_00, 31, 31),
          "cross-chunk occluded voids at x=31, y=31, and (31,31) must be set");
  require(bitSet(mask_00, 15, 15) && bitSet(mask_00, 20, 15) &&
              bitSet(mask_00, 25, 15) && !bitSet(mask_00, 5, 15) &&
              !bitSet(mask_00, 5, 22),
          "intra-chunk missing-ground flags and suppressions mismatch");

  std::vector<MissingGroundClassifier::MissingGroundHit> hits_cross;
  classifier.evaluateChunkHits(map, 1, 0, 7, hits_cross, true);
  require(std::ranges::any_of(hits_cross, [&](const auto &h) {
            return h.position == void_ew &&
                   h.reason == MissingGroundReason::OccludedBehindBarrier;
          }),
          "evaluateChunkHits(1,0,7) must probe upstream x=31 void across chunk border");

  std::vector<MissingGroundClassifier::MissingGroundHit> hits_local;
  classifier.evaluateChunkHits(map, 1, 0, 7, hits_local, false);
  require(std::ranges::none_of(hits_local,
                               [&](const auto &h) { return h.position == void_ew; }),
          "include_cross_chunk_voids=false must skip x=31 upstream void");
}

void testSingleAndNestedItemPropertyClear() {
  ClientDataService data;
  populateMapTestClientData(data);
  ChunkedMap map;
  map.createNew(128, 128, 1098);
  HistoryManager history;

  // 1. Single item with all clearable + preserved properties + Undo/Redo
  const Position p1{10, 10, 7};
  setTileGround(map, data, p1);
  Item *rich = addTileItem(map, data, p1, kBackpackId, 7);
  rich->setActionId(1234);
  rich->setUniqueId(5678);
  rich->setCharges(9);
  rich->setText("Secret note");
  rich->setDescription("Custom desc");
  rich->setTeleportDestination({333, 444, 7});
  rich->setGenericAttribute("aid", int64_t{1234});
  rich->setGenericAttribute("uid", int64_t{5678});
  rich->setGenericAttribute("text", std::string("gen text"));
  rich->setGenericAttribute("desc", std::string("gen desc"));
  rich->setGenericAttribute("custom_keep", std::string("keep_me"));
  {
    auto child = makeTypedItem(data, kPickupItemId);
    child->setActionId(77);
    child->setText("inner");
    rich->addContainerItem(std::move(child));
  }
  const uint64_t rich_id = rich->getInstanceId();
  require(hasClearableItemProperties(*rich),
          "rich item must report clearable properties");

  const auto r1 = clearSingleItemProperties(map, &history, p1, rich_id);
  require(r1.items_cleared == 1 && r1.mutated_positions.size() == 1 &&
              r1.mutated_positions[0] == p1 && history.canUndo() &&
              history.entryCount() == 1,
          "single clear must clear 1 item and push 1 history entry");

  const auto verifyClearedRich = [](const Item *item) {
    require(item != nullptr && item->getActionId() == 0 &&
                item->getUniqueId() == 0 && item->getText().empty() &&
                item->getDescription().empty() &&
                item->getContainerItems().empty() &&
                !item->hasGenericAttribute("aid") &&
                !item->hasGenericAttribute("uid") &&
                !item->hasGenericAttribute("text") &&
                !item->hasGenericAttribute("desc") &&
                !hasClearableItemProperties(*item),
            "clearable fields and 4 OTBM v4 generic attrs must be cleared");
    require(item->getServerId() == kBackpackId && item->getCount() == 7 &&
                item->getCharges() == 9 &&
                item->getTeleportDestination() != nullptr &&
                *item->getTeleportDestination() == Position{333, 444, 7} &&
                item->hasGenericAttribute("custom_keep"),
            "server_id/count/charges/teleport/custom_keep must be preserved");
  };
  require(rich->getInstanceId() == rich_id, "instance_id must be preserved");
  verifyClearedRich(rich);

  require(!history.undo(&map, &data.getItemDefinitionStore()).empty(),
          "undo single clear must succeed");
  {
    const Item *restored = map.getTile(p1)->getItem(0);
    require(restored != nullptr && restored->getServerId() == kBackpackId &&
                restored->getActionId() == 1234 &&
                restored->getUniqueId() == 5678 && restored->getCount() == 7 &&
                restored->getCharges() == 9 &&
                restored->getText() == "Secret note" &&
                restored->getDescription() == "Custom desc" &&
                restored->getTeleportDestination() != nullptr &&
                *restored->getTeleportDestination() == Position{333, 444, 7} &&
                restored->hasGenericAttribute("aid") &&
                restored->hasGenericAttribute("uid") &&
                restored->hasGenericAttribute("text") &&
                restored->hasGenericAttribute("desc") &&
                restored->hasGenericAttribute("custom_keep") &&
                restored->getContainerItems().size() == 1 &&
                restored->getContainerItems()[0]->getServerId() == kPickupItemId &&
                restored->getContainerItems()[0]->getActionId() == 77 &&
                restored->getContainerItems()[0]->getText() == "inner",
            "undo must restore properties, nested container items, and generic attrs");
  }
  require(!history.redo(&map, &data.getItemDefinitionStore()).empty(),
          "redo single clear must succeed");
  verifyClearedRich(map.getTile(p1)->getItem(0));

  // 2. Nested container item clear via entity_instance_id + Undo/Redo
  const Position p2{12, 10, 7};
  setTileGround(map, data, p2);
  auto outer_bp = makeTypedItem(data, kBackpackId);
  outer_bp->setActionId(400);
  auto inner_bag = makeTypedItem(data, kBagId);
  inner_bag->setActionId(500);
  auto nested_key = makeTypedItem(data, kPickupItemId);
  nested_key->setUniqueId(9001);
  nested_key->setActionId(9002);
  nested_key->setText("key note");
  nested_key->setDescription("key desc");
  nested_key->setGenericAttribute("uid", int64_t{9001});
  inner_bag->addContainerItem(std::move(nested_key));
  outer_bp->addContainerItem(std::move(inner_bag));
  map.getOrCreateTile(p2)->addItemDirect(std::move(outer_bp));
  auto nestedKeyAt = [&]() -> const Item * {
    return map.getTile(p2)->getItem(0)->getContainerItems()[0]->getContainerItems()[0].get();
  };
  const uint64_t nested_key_id = nestedKeyAt()->getInstanceId();
  require(nested_key_id != 0, "stamped nested item must have non-zero instance_id");

  const auto r2 = clearSingleItemProperties(map, &history, p2, nested_key_id);
  require(r2.items_cleared == 1, "nested container item clear must succeed");
  require(map.getTile(p2)->getItem(0)->getActionId() == 400 &&
              map.getTile(p2)->getItem(0)->getContainerItems()[0]->getActionId() == 500 &&
              nestedKeyAt()->getUniqueId() == 0 && nestedKeyAt()->getActionId() == 0 &&
              nestedKeyAt()->getText().empty() &&
              nestedKeyAt()->getDescription().empty() &&
              !nestedKeyAt()->hasGenericAttribute("uid"),
          "nested item cleared while ancestors stay intact");

  require(!history.undo(&map, &data.getItemDefinitionStore()).empty(),
          "undo nested clear must succeed");
  require(nestedKeyAt()->getUniqueId() == 9001 &&
              nestedKeyAt()->getActionId() == 9002 &&
              nestedKeyAt()->getText() == "key note" &&
              nestedKeyAt()->getDescription() == "key desc" &&
              nestedKeyAt()->hasGenericAttribute("uid"),
          "undo must restore nested item properties");

  require(!history.redo(&map, &data.getItemDefinitionStore()).empty(),
          "redo nested clear must succeed");
  require(nestedKeyAt()->getUniqueId() == 0 && nestedKeyAt()->getActionId() == 0 &&
              nestedKeyAt()->getText().empty() &&
              !nestedKeyAt()->hasGenericAttribute("uid"),
          "redo must re-clear nested item properties");
}

void testBatchAndNoOpItemPropertyClear() {
  ClientDataService data;
  populateMapTestClientData(data);
  ChunkedMap map;
  map.createNew(128, 128, 1098);
  HistoryManager history;

  // 1. Batch clear: parent + nested child + sibling on p3 + item on p4
  const Position p3{14, 10, 7};
  const Position p4{16, 10, 7};
  setTileGround(map, data, p3);
  auto parent_bp_uptr = makeTypedItem(data, kBackpackId);
  parent_bp_uptr->setActionId(111);
  auto child_bag = makeTypedItem(data, kBagId);
  child_bag->setActionId(222);
  child_bag->setText("child bag");
  parent_bp_uptr->addContainerItem(std::move(child_bag));
  map.getOrCreateTile(p3)->addItemDirect(std::move(parent_bp_uptr));
  const Item *parent_bp = map.getTile(p3)->getItem(0);
  const uint64_t parent_bp_id = parent_bp->getInstanceId();
  const uint64_t child_bag_id = parent_bp->getContainerItems()[0]->getInstanceId();
  require(parent_bp_id != 0 && child_bag_id != 0,
          "stamped container parent and child must have non-zero instance_ids");
  Item *sibling = addTileItem(map, data, p3, kPlainItemId);
  sibling->setUniqueId(333);
  const uint64_t sibling_id = sibling->getInstanceId();

  setTileGround(map, data, p4);
  Item *item4 = addTileItem(map, data, p4, kWriteableId);
  item4->setText("tile 4");
  item4->setDescription("desc 4");
  const uint64_t item4_id = item4->getInstanceId();

  const std::vector<std::pair<Position, uint64_t>> batch_targets = {
      {p3, parent_bp_id},
      {p3, child_bag_id},  // freed by parent clear -> dynamic re-lookup avoids UAF
      {p3, parent_bp_id},  // duplicate target
      {p3, sibling_id},
      {p4, item4_id},
      {p4, 99999999ULL},   // stale ID
  };
  const auto r3 = clearBatchItemProperties(map, &history, batch_targets);
  require(r3.items_cleared == 3 && r3.mutated_positions.size() == 2 &&
              history.entryCount() == 1,
          "batch clear must clear parent+sibling+p4 in 1 atomic history op");
  require(map.getTile(p3)->getItem(0)->getActionId() == 0 &&
              map.getTile(p3)->getItem(0)->getContainerItems().empty() &&
              map.getTile(p3)->getItem(1)->getUniqueId() == 0 &&
              map.getTile(p4)->getItem(0)->getText().empty() &&
              map.getTile(p4)->getItem(0)->getDescription().empty(),
          "batch clear must clear all targeted tiles");

  require(!history.undo(&map, &data.getItemDefinitionStore()).empty(),
          "single undo must revert entire batch clear");
  {
    const Item *bp3 = map.getTile(p3)->getItem(0);
    const Item *sib3 = map.getTile(p3)->getItem(1);
    const Item *it4 = map.getTile(p4)->getItem(0);
    require(bp3->getActionId() == 111 && bp3->getContainerItems().size() == 1 &&
                bp3->getContainerItems()[0]->getActionId() == 222 &&
                bp3->getContainerItems()[0]->getText() == "child bag" &&
                sib3->getUniqueId() == 333 && it4->getText() == "tile 4" &&
                it4->getDescription() == "desc 4",
            "single undo must restore parent, nested child, sibling, and p4");
  }
  require(!history.redo(&map, &data.getItemDefinitionStore()).empty(),
          "single redo must re-apply entire batch clear");
  require(map.getTile(p3)->getItem(0)->getActionId() == 0 &&
              map.getTile(p3)->getItem(0)->getContainerItems().empty() &&
              map.getTile(p3)->getItem(1)->getUniqueId() == 0 &&
              map.getTile(p4)->getItem(0)->getText().empty(),
          "single redo must clear all batch tiles again");

  // 2. No-op (clean item) & stale/missing entity_instance_id guards
  const Position p5{18, 10, 7};
  setTileGround(map, data, p5);
  Item *clean = addTileItem(map, data, p5, kPlainItemId, 3);
  clean->setCharges(2);
  const uint64_t clean_id = clean->getInstanceId();
  const size_t entries_before = history.entryCount();

  const auto n1 = clearSingleItemProperties(map, &history, p5, clean_id);
  const auto n2 = clearSingleItemProperties(map, &history, p5, 0);
  const auto n3 = clearSingleItemProperties(map, &history, p5, 0xDEADBEEFULL);
  const auto n4 = clearSingleItemProperties(map, &history, {99, 99, 7}, clean_id);
  const std::vector<std::pair<Position, uint64_t>> noop_targets = {
      {p5, clean_id}, {p5, 0xDEADBEEFULL}, {{99, 99, 7}, clean_id}};
  const auto n5 = clearBatchItemProperties(map, &history, noop_targets);

  require(n1.items_cleared == 0 && n1.mutated_positions.empty() &&
              n2.items_cleared == 0 && n3.items_cleared == 0 &&
              n4.items_cleared == 0 && n5.items_cleared == 0 &&
              n5.mutated_positions.empty() &&
              history.entryCount() == entries_before &&
              !history.isOperationActive(),
          "clean and stale/missing clears must create zero bogus undo entries");
}

void testItemCatalogFlatTokenArenaAndDualCache() {
  ClientDataService data;
  populateCatalogFixture(data);
  ItemCatalogService catalog;

  std::vector<size_t> idx;
  auto collectKeys = [&](const FindItemQuery &q) {
    catalog.query(data, q, idx);
    std::vector<std::pair<bool, std::string>> keys;
    keys.reserve(idx.size());
    for (size_t i : idx) {
      const auto &e = catalog.entries()[i];
      keys.emplace_back(e.is_creature,
                        e.is_creature ? e.lower_name : std::to_string(e.server_id));
    }
    return keys;
  };

  const auto all_on_1 = collectKeys({.include_creatures = true});
  require(catalog.isCacheValid(), "catalog cache must be valid after query");
  const uint64_t epoch0 = catalog.cachedEpoch();
  const size_t cached_count = catalog.entries().size();

  const auto items_only = collectKeys({.include_creatures = false});
  require(catalog.isCacheValid() && catalog.cachedEpoch() == epoch0 &&
              catalog.entries().size() == cached_count,
          "toggling include_creatures=false must reuse unified cache");
  require(std::ranges::none_of(items_only, [](const auto &k) { return k.first; }) &&
              all_on_1.size() == items_only.size() + 2,
          "include_creatures toggle must filter creatures without altering items");
  require(all_on_1 == collectKeys({.include_creatures = true}),
          "toggling include_creatures true->false->true must preserve order");

  const auto sword_on = collectKeys({.text = "sword", .include_creatures = true});
  const auto sword_off = collectKeys({.text = "sword", .include_creatures = false});
  require(sword_on == sword_off &&
              sword_on == collectKeys({.text = "sword", .include_creatures = true}) &&
              !sword_on.empty() && sword_on[0].second == "2200",
          "sword token scoring must be identical across include_creatures toggles");

  const auto id_on = collectKeys({.text = "2160", .include_creatures = true});
  const auto id_off = collectKeys({.text = "2160", .include_creatures = false});
  require(id_on == id_off && id_on.size() == 2,
          "exact numeric SID/CID query must be identical across toggles");

  const auto dr_on = collectKeys({.text = "dragon", .include_creatures = true});
  const auto dr_off = collectKeys({.text = "dragon", .include_creatures = false});
  require(dr_on.size() == 1 && dr_on[0].first && dr_on[0].second == "dragon" &&
              dr_off.empty() &&
              dr_on == collectKeys({.text = "dragon", .include_creatures = true}),
          "creature text query must toggle cleanly via unified dual cache");

  const auto mpa = std::ranges::find_if(
      catalog.entries(),
      [](const auto &e) { return !e.is_creature && e.server_id == 212; });
  require(mpa != catalog.entries().end() && mpa->token_count == 3 &&
              catalog.tokenView(mpa->token_begin + 0) == "magic" &&
              catalog.tokenView(mpa->token_begin + 1) == "plate" &&
              catalog.tokenView(mpa->token_begin + 2) == "armor" &&
              catalog.tokenView(999999).empty(),
          "flat token arena spans must match lowercase tokens and guard OOB");
}

void testViewSettingsDefaults() {
  const ViewSettings vs;
  require(!vs.show_missing_ground,
          "ViewSettings::show_missing_ground must default to false");
}

} // namespace

int main() {
  try {
    testParallelForkJoinDeterminism();
    testMissingGroundChunkMaskAndCrossChunkVoids();
    testSingleAndNestedItemPropertyClear();
    testBatchAndNoOpItemPropertyClear();
    testItemCatalogFlatTokenArenaAndDualCache();
    testViewSettingsDefaults();
    std::cout << "SearchEnhancementsTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SearchEnhancementsTests FAILED: " << ex.what() << '\n';
    return 1;
  }
}
