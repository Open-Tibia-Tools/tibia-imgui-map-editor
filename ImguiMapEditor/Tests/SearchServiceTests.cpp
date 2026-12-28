#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Controllers/SearchController.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Search/MissingGroundRules.h"
#include "Domain/Search/SearchSessionState.h"
#include "Domain/Search/SearchTypes.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Search/ItemCatalogService.h"
#include "Services/Search/MapSearchScanner.h"
#include "Services/Search/SearchResultProjector.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/SearchTestFixtures.h"
#include "UI/Widgets/Search/SearchSlotBadges.h"

namespace {

using namespace SearchTests;
using MapEditor::Controllers::SearchController;
using MapEditor::Domain::HotkeyBinding;
using MapEditor::Domain::HotkeyBindingMap;
using MapEditor::Domain::Search::FindItemPropertyFilter;
using MapEditor::Domain::Search::FindItemQuery;
using MapEditor::Domain::Search::FindItemSortDir;
using MapEditor::Domain::Search::FindItemSortKey;
using MapEditor::Domain::Search::FindItemTypeFilter;
using MapEditor::Domain::Search::MissingGroundReason;
using MapEditor::Domain::Search::SearchCategory;
using MapEditor::Domain::Search::SearchQuery;
using MapEditor::Domain::Search::SearchResultKind;
using MapEditor::Domain::Search::SearchScope;
using MapEditor::Services::HotkeyRegistry;
using MapEditor::Services::Search::ItemCatalogService;
using MapEditor::Services::Search::ProjectedRowKind;
using MapEditor::Services::Search::RowHeights;
using MapEditor::Services::Search::SearchResultProjector;
using MapEditor::Domain::Selection::SelectionEntry;
using MapEditor::Services::Selection::SelectionService;
using MapEditor::UI::Widgets::Search::computeContainerStripLayout;
using MapEditor::UI::Widgets::Search::ContainerStripLayout;

void testFindItemUniqueActionAndContainers() {
  ClientDataService data;
  populateMapTestClientData(data);

  ChunkedMap map;
  map.createNew(16000, 1000, 1098);

  const Position p_ground{5, 5, 7}, p_stack{6, 5, 7}, p_nested{7, 5, 7};
  const Position p_empty_bp{8, 5, 7}, p_dummy_tp{9, 5, 7};
  const Position p_empty_uid{10, 5, 7}, p_empty_aid{11, 5, 7}, p_depot{12, 5, 7};
  const Position p_counts{13, 5, 7}, p_dual{14, 5, 7};
  const Position p_high_x{12345, 500, 7}, p_low_alias{12345 & 4095, 500, 7};

  setTileGround(map, data, p_ground, kPickupGroundId)->setUniqueId(1001);
  setTileGround(map, data, p_stack);
  addTileItem(map, data, p_stack, kPickupItemId)->setActionId(2001);

  setTileGround(map, data, p_nested);
  Item *outer_bp = addTileItem(map, data, p_nested, kBackpackId);
  auto inner_bag = makeTypedItem(data, kBagId);
  auto nested_key = makeTypedItem(data, kPickupItemId);
  nested_key->setUniqueId(1002);
  nested_key->setActionId(2002);
  inner_bag->addContainerItem(std::move(nested_key));
  outer_bp->addContainerItem(std::move(inner_bag));

  setTileGround(map, data, p_empty_bp);
  addTileItem(map, data, p_empty_bp, kBackpackId);

  setTileGround(map, data, p_dummy_tp);
  addTileItem(map, data, p_dummy_tp, kTeleportId)->setTeleportDestination({0, 0, 0});

  setTileGround(map, data, p_empty_uid);
  addTileItem(map, data, p_empty_uid, kBagId)->setUniqueId(3001);
  setTileGround(map, data, p_empty_aid);
  addTileItem(map, data, p_empty_aid, kBagId)->setActionId(3002);

  setTileGround(map, data, p_depot);
  Item *depot = addTileItem(map, data, p_depot, kDepotId);
  depot->setUniqueId(3003);
  depot->addContainerItem(makeTypedItem(data, kStackCoinId, 10));

  setTileGround(map, data, p_counts);
  Item *counts_bp = addTileItem(map, data, p_counts, kBackpackId);
  counts_bp->addContainerItem(makeTypedItem(data, kStackCoinId, 75));
  auto rune = makeTypedItem(data, kChargeRuneId, 1);
  rune->setCharges(12);
  counts_bp->addContainerItem(std::move(rune));
  counts_bp->addContainerItem(makeTypedItem(data, kExtraChargeId, 5));
  counts_bp->addContainerItem(makeTypedItem(data, kPlainItemId, 4));

  setTileGround(map, data, p_dual);
  addTileItem(map, data, p_dual, kBackpackId)->addContainerItem(makeTypedItem(data, kPickupItemId));
  addTileItem(map, data, p_dual, kBackpackId)->addContainerItem(makeTypedItem(data, kStackCoinId, 3));

  setTileGround(map, data, p_high_x);
  addTileItem(map, data, p_high_x, kBackpackId)->addContainerItem(makeTypedItem(data, kPickupItemId));
  setTileGround(map, data, p_low_alias);
  addTileItem(map, data, p_low_alias, kBackpackId)->addContainerItem(makeTypedItem(data, kPickupItemId));

  // Find Item: ground, stack, nested container, empty container, dummy (0,0,0) teleport
  const auto i_g = scanItem(map, data, kPickupGroundId);
  require(i_g.total_matches == 1 && findEntryAt(i_g, p_ground, kPickupGroundId) != nullptr,
          "Find Item must match ground item");

  const auto i_k = scanItem(map, data, kPickupItemId);
  const auto *nested_e = findEntryAt(i_k, p_nested, kPickupItemId);
  require(findEntryAt(i_k, p_stack, kPickupItemId) != nullptr && nested_e != nullptr &&
              nested_e->is_in_container && nested_e->parent_container_name == "leather bag",
          "Find Item must match stack + nested container with immediate parent name");

  const auto i_bp = scanItem(map, data, kBackpackId);
  const auto *empty_bp_e = findEntryAt(i_bp, p_empty_bp, kBackpackId);
  require(empty_bp_e != nullptr && empty_bp_e->kind == SearchResultKind::Container &&
              empty_bp_e->container_items.empty(),
          "Find Item must match empty container with uid==0 && aid==0");

  const auto i_tp = scanItem(map, data, kTeleportId);
  const auto *tp_e = findEntryAt(i_tp, p_dummy_tp, kTeleportId);
  require(tp_e != nullptr && tp_e->kind == SearchResultKind::Teleport,
          "Find Item must match (0,0,0) teleport");

  // Find Unique & Find Action (incl. nested containers)
  const auto u_out = scanCat(map, data, SearchCategory::UniqueId);
  require(findEntryAt(u_out, p_ground, kPickupGroundId) != nullptr &&
              findEntryAt(u_out, p_nested, kPickupItemId) != nullptr &&
              findEntryAt(u_out, p_empty_uid, kBagId) != nullptr,
          "Find Unique must match ground, stack, and nested container items");

  const auto a_out = scanCat(map, data, SearchCategory::ActionId);
  require(findEntryAt(a_out, p_stack, kPickupItemId) != nullptr &&
              findEntryAt(a_out, p_nested, kPickupItemId) != nullptr &&
              findEntryAt(a_out, p_empty_aid, kBagId) != nullptr,
          "Find Action must match stack and nested container items");

  // Find Container: empty skip/match, Depot exclusion, counts, BFS, dual tile, x=12345
  const auto c_out = scanCat(map, data, SearchCategory::Container);
  require(findEntryAt(c_out, p_empty_bp) == nullptr &&
              findEntryAt(c_out, p_empty_uid, kBagId) != nullptr &&
              findEntryAt(c_out, p_empty_aid, kBagId) != nullptr &&
              findEntryAt(c_out, p_depot, kDepotId) == nullptr,
          "Find Container empty/uid/aid/Depot contract mismatch");
  const auto *nested_bag = findEntryAt(c_out, p_nested, kBagId);
  require(nested_bag != nullptr && nested_bag->is_in_container &&
              nested_bag->parent_container_name == "red backpack",
          "Find Container must emit nested container via BFS");
  require(countEntriesAt(c_out, p_dual) == 2 &&
              findEntryAt(c_out, p_high_x, kBackpackId) != nullptr &&
              findEntryAt(c_out, p_low_alias, kBackpackId) != nullptr,
          "Find Container must keep 2 identical containers on 1 tile and high coord x=12345");

  const auto *ce = findEntryAt(c_out, p_counts, kBackpackId);
  require(ce != nullptr && ce->container_items.size() == 4 &&
              ce->container_items[0].count == 75 && ce->container_items[0].is_stackable &&
              ce->container_items[1].count == 12 && ce->container_items[1].is_chargeable &&
              ce->container_items[2].count == 5 && ce->container_items[2].is_chargeable &&
              ce->container_items[3].count == 1 && !ce->container_items[3].is_stackable,
          "ContainedItemSummary counts mismatch (stackable/charges/fallback/normal)");
}

void testWriteableTeleportsCreaturesPickupableAndEverything() {
  ClientDataService data;
  populateMapTestClientData(data);

  ChunkedMap map;
  map.createNew(256, 256, 1098);
  const Position p_empty_w{1, 1, 7}, p_text_w{2, 1, 7}, p_nested_w{3, 1, 7};
  const Position p_tp0{4, 1, 7}, p_tp_uid{5, 1, 7}, p_tp_ok{6, 1, 7};
  const Position p_pick_g{7, 1, 7}, p_pick_s{8, 1, 7};
  const Position p_mon{40, 1, 7}, p_npc{41, 1, 7}, p_sp{42, 1, 7};

  for (const auto &p : {p_empty_w, p_text_w, p_nested_w, p_tp0, p_tp_uid,
                        p_tp_ok, p_pick_s, p_mon, p_npc, p_sp}) {
    setTileGround(map, data, p);
  }
  setTileGround(map, data, p_pick_g, kPickupGroundId);
  addTileItem(map, data, p_pick_s, kPickupItemId);
  addTileItem(map, data, p_pick_s, kPlainItemId);

  addTileItem(map, data, p_empty_w, kWriteableId); // empty text -> must not match
  addTileItem(map, data, p_text_w, kWriteableId)->setText("Signpost");
  auto nested_note = makeTypedItem(data, kWriteableId);
  nested_note->setText("Hidden scroll");
  addTileItem(map, data, p_nested_w, kBackpackId)->addContainerItem(std::move(nested_note));

  addTileItem(map, data, p_tp0, kTeleportId)->setTeleportDestination({0, 0, 0});
  Item *tp_u = addTileItem(map, data, p_tp_uid, kTeleportId);
  tp_u->setTeleportDestination({0, 0, 0});
  tp_u->setUniqueId(4001);
  addTileItem(map, data, p_tp_ok, kTeleportId)->setTeleportDestination({100, 200, 7});

  setTileCreature(map, p_mon, "Demon", false, 45, 1);
  setTileCreature(map, p_npc, "The Oracle", true, 90, 0);
  setTileSpawn(map, p_sp, 3);
  require(map.getChunk(0, 0, 7)->getCreatureCount() == 0 &&
              map.getChunk(1, 0, 7)->getCreatureCount() == 2,
          "Creature-only chunk fast-skip precondition failed");

  const auto w_out = scanCat(map, data, SearchCategory::Writeable);
  require(w_out.total_matches == 2 && findEntryAt(w_out, p_empty_w) == nullptr &&
              findEntryAt(w_out, p_text_w) != nullptr && findEntryAt(w_out, p_nested_w) != nullptr,
          "Find Writeable must match non-empty text only");

  const auto t_out = scanCat(map, data, SearchCategory::Teleport);
  require(t_out.total_matches == 2 && findEntryAt(t_out, p_tp0) == nullptr &&
              findEntryAt(t_out, p_tp_uid) != nullptr &&
              findEntryAt(t_out, p_tp_ok)->teleport_destination == Position{100, 200, 7},
          "Find Teleports (0,0,0)/uid/destination contract mismatch");

  const auto cr_out = scanCat(map, data, SearchCategory::Creature);
  const auto *me = findEntryAt(cr_out, p_mon), *ne = findEntryAt(cr_out, p_npc);
  require(cr_out.total_matches == 2 && findEntryAt(cr_out, p_sp) == nullptr &&
              me != nullptr && !me->is_npc && me->creature_outfit.lookType == 35 &&
              me->subtitle == "Monster | Spawn: 45s | Dir: East" &&
              ne != nullptr && ne->is_npc && ne->creature_outfit.lookType == 1448 &&
              ne->subtitle == "NPC | Spawn: 90s | Dir: North",
          "Find Creatures Monster/NPC/Spawn contract mismatch");

  const auto p_out = scanCat(map, data, SearchCategory::Pickupable);
  require(findEntryAt(p_out, p_pick_g, kPickupGroundId) != nullptr &&
              findEntryAt(p_out, p_pick_s, kPickupItemId) != nullptr &&
              findEntryAt(p_out, p_nested_w, kWriteableId) != nullptr &&
              findEntryAt(p_out, p_pick_s, kPlainItemId) == nullptr,
          "Find Pickupable must match ground, stack, and nested container items");

  // Find Everything: exact bitmask & strict priority Container > Teleport > Unique > Action > Writeable
  require(SearchCategory::Everything ==
              (SearchCategory::UniqueId | SearchCategory::ActionId |
               SearchCategory::Container | SearchCategory::Writeable |
               SearchCategory::Teleport),
          "SearchCategory::Everything bitmask mismatch");

  ChunkedMap emap;
  emap.createNew(64, 64, 1098);
  const Position pc{1, 1, 7}, pt{2, 1, 7}, pu{3, 1, 7}, pa{4, 1, 7}, pw{5, 1, 7}, px{6, 1, 7};
  for (const auto &p : {pc, pt, pu, pa, pw}) setTileGround(emap, data, p);

  Item *ic = addTileItem(emap, data, pc, kBackpackId);
  ic->setUniqueId(5001); ic->setActionId(6001); ic->setText("bag");
  ic->addContainerItem(makeTypedItem(data, kPlainItemId));

  Item *it = addTileItem(emap, data, pt, kTeleportId);
  it->setTeleportDestination({10, 20, 7});
  it->setUniqueId(5002); it->setActionId(6002); it->setText("tp");

  Item *iu = addTileItem(emap, data, pu, kPlainItemId);
  iu->setUniqueId(5003); iu->setActionId(6003); iu->setText("uid");

  Item *ia = addTileItem(emap, data, pa, kPlainItemId);
  ia->setActionId(6004); ia->setText("aid");

  addTileItem(emap, data, pw, kWriteableId)->setText("txt");
  setTileCreature(emap, px, "Demon", false);
  addTileItem(emap, data, px, kPickupItemId); // Ungrounded + creature + pickupable -> excluded

  const auto e_out = scanCat(emap, data, SearchCategory::Everything);
  const auto *ec = findEntryAt(e_out, pc), *et = findEntryAt(e_out, pt);
  const auto *eu = findEntryAt(e_out, pu), *ea = findEntryAt(e_out, pa);
  const auto *ew = findEntryAt(e_out, pw);
  require(e_out.total_matches == 5 && countEntriesAt(e_out, px) == 0 &&
              ec->kind == SearchResultKind::Container && ec->unique_id == 5001 &&
              ec->action_id == 6001 && ec->text == "bag" && ec->container_items.size() == 1 &&
              et->kind == SearchResultKind::Teleport && et->unique_id == 5002 &&
              et->action_id == 6002 && et->text == "tp" &&
              eu->kind == SearchResultKind::UniqueId && eu->action_id == 6003 && eu->text == "uid" &&
              ea->kind == SearchResultKind::ActionId && ea->text == "aid" &&
              ew->kind == SearchResultKind::Writeable && ew->text == "txt",
          "Find Everything priority/attribute preservation mismatch");
}

void testMissingGroundAndSelectionScope() {
  ClientDataService data;
  BrushRegistry brushes;
  populateMapTestClientData(data, &brushes);
  auto f = buildMissingGroundFixture(data);
  require(f.map.getTile(f.p_void) == nullptr, "Upstream void tile must stay unallocated");

  const auto out = scanCat(f.map, data, SearchCategory::MissingGround, nullptr, &brushes);
  auto checkReason = [&](const Position &pos, MissingGroundReason r, const char *m) {
    const auto *e = findEntryAt(out, pos);
    require(e != nullptr && e->missing_ground_reason == r, m);
  };
  checkReason(f.p_func_spawn, MissingGroundReason::Functional, "Missing Functional (spawn)");
  checkReason(f.p_func_creature, MissingGroundReason::Functional, "Missing Functional (creature)");
  checkReason(f.p_func_temple, MissingGroundReason::Functional, "Missing Functional (temple)");
  checkReason(f.p_carpet, MissingGroundReason::MaskedByCarpetOrContent, "Missing MaskedByCarpet");
  checkReason(f.p_bclip, MissingGroundReason::MaskedByCarpetOrContent, "Missing IsBottomClip");
  checkReason(f.p_void, MissingGroundReason::OccludedBehindBarrier, "Missing OccludedBehindBarrier");
  checkReason(f.p_int_wall, MissingGroundReason::InteriorWall, "Missing InteriorWall");
  checkReason(f.p_pocket, MissingGroundReason::SealedPocket, "Missing SealedPocket");
  checkReason(f.p_surr, MissingGroundReason::SurroundedInterior, "Missing SurroundedInterior");

  require(out.total_matches == 9 && countEntriesAt(out, f.p_void) == 1 &&
              countEntriesAt(out, f.p_ext_trim) == 0 &&
              countEntriesAt(out, f.p_ext_seam) == 0 &&
              countEntriesAt(out, f.p_border) == 0 &&
              countEntriesAt(out, f.p_oob) == 0 &&
              countEntriesAt(out, {-1, 0, 7}) == 0 && countEntriesAt(out, {0, -1, 7}) == 0,
          "MissingGround deduplication or false-positive suppression failed");

  require(findGroupByItemId(out, kWallId) != nullptr &&
              findGroupByTitle(out, "Demon")->key_kind == GroupKeyKind::CreatureName &&
              findGroupByTitle(out, "Spawns")->key_kind == GroupKeyKind::MissingGroundSpawns &&
              findGroupByTitle(out, "Empty Tiles")->key_kind == GroupKeyKind::MissingGroundEmpty,
          "MissingGround grouping representation mismatch");

  // Selection scope: skips probeUpstreamVoids() & filters Item/Category/Filtered queries
  SelectionService sel;
  for (const Position &b : {Position{41, 10, 7}, Position{40, 11, 7}, Position{41, 11, 7}}) {
    sel.addEntity(SelectionEntry::forGround(b, kGroundId));
  }
  sel.addEntity(SelectionEntry::forItem(f.p_int_wall, 0, kWallId));

  const auto sel_mg = scanCat(f.map, data, SearchCategory::MissingGround, &sel, &brushes);
  require(sel_mg.total_matches == 1 && findEntryAt(sel_mg, f.p_int_wall) != nullptr &&
              findEntryAt(sel_mg, f.p_void) == nullptr,
          "Selection MissingGround must skip probeUpstreamVoids()");

  addTileItem(f.map, data, {41, 10, 7}, kPickupItemId)->setUniqueId(777);
  addTileItem(f.map, data, {50, 50, 7}, kPickupItemId)->setUniqueId(778);
  setTileGround(f.map, data, {42, 10, 7});
  setTileCreature(f.map, {42, 10, 7}, "The Oracle", true);
  sel.addEntity(SelectionEntry::forCreature({42, 10, 7}));

  const auto sel_item = scanItem(f.map, data, kPickupItemId, &sel);
  const auto sel_cat = scanCat(f.map, data, SearchCategory::UniqueId, &sel);
  const auto sel_filt = runFullScan({
      .map = &f.map, .client_data = &data, .selection = &sel,
      .query = {.scope = SearchScope::Selection, .target_item_ids = {kPickupItemId},
                .target_creature_names = {"the oracle"}},
  });
  require(sel_item.total_matches == 1 && sel_cat.total_matches == 1 &&
              sel_filt.total_matches == 2 &&
              findEntryAt(sel_filt, {41, 10, 7}) != nullptr &&
              findEntryAt(sel_filt, {42, 10, 7}) != nullptr,
          "Selection scope item/category/filtered mismatch");
}

void testTimeSlicingCancellationChunkRemovalAndGrouping() {
  ClientDataService data;
  populateMapTestClientData(data);
  auto &types = data.getItemTypes();
  types.push_back(makeItemType({.server_id = 4001, .name = "charlie"}));
  types.push_back(makeItemType({.server_id = 4002, .name = "Beta"}));
  types.push_back(makeItemType({.server_id = 4003, .name = "alpha"}));
  data.rebuildItemIndexes();

  ChunkedMap map;
  map.createNew(512, 512, 1098);
  const std::vector<Position> cpos{{1, 1, 7}, {33, 1, 7}, {65, 1, 7}, {97, 1, 7}};
  for (size_t i = 0; i < cpos.size(); ++i) {
    setTileGround(map, data, cpos[i]);
    addTileItem(map, data, cpos[i], kPlainItemId)->setUniqueId(static_cast<uint16_t>(10 + i));
  }
  addTileItem(map, data, {1, 2, 7}, 4001)->setUniqueId(20);
  addTileItem(map, data, {33, 2, 7}, 4002)->setUniqueId(21);
  addTileItem(map, data, {65, 2, 7}, 4003)->setUniqueId(22);

  const SearchQuery q{.scope = SearchScope::Map, .categories = SearchCategory::UniqueId};
  const auto full = runFullScan({.map = &map, .client_data = &data, .query = q});

  MapSearchScanner sliced;
  sliced.start({.map = &map, .client_data = &data, .query = q});
  size_t steps = 0, prev_u = 0;
  while (!sliced.step(std::chrono::microseconds(0))) {
    ++steps;
    const auto p = sliced.getProgress();
    require(p.active && p.units_processed > prev_u && p.units_processed < p.total_units,
            "Time-sliced scan must advance SearchProgress monotonically");
    prev_u = p.units_processed;
  }
  require(++steps == 4, "Expected 4 steps for 4 chunks at 0us budget");
  ScanOutput sout;
  sliced.takeResults(sout.groups, sout.total_matches);
  require(sout.total_matches == full.total_matches && sout.groups.size() == 4 &&
              full.groups[0].item_id == kPlainItemId &&
              full.groups[1].title == "alpha" && full.groups[2].title == "Beta" &&
              full.groups[3].title == "charlie" && !full.groups[0].expanded,
          "Sliced parity, count-desc sort, ASCII tie-break, or collapsed default failed");

  const auto single = scanItem(map, data, kPlainItemId);
  require(single.groups.size() == 1 && single.groups[0].expanded,
          "Single-group result must auto-expand");

  MapSearchScanner cancel_scan;
  cancel_scan.start({.map = &map, .client_data = &data, .query = q});
  require(!cancel_scan.step(std::chrono::microseconds(0)) && cancel_scan.isActive(),
          "Scanner must stay active after first step");
  cancel_scan.cancel();
  require(!cancel_scan.isActive() && !cancel_scan.isFinished() &&
              !cancel_scan.step(std::chrono::seconds(1)),
          "Cancelled scanner must stop cleanly");

  MapSearchScanner rem_scan;
  rem_scan.start({.map = &map, .client_data = &data, .query = q});
  require(!rem_scan.step(std::chrono::microseconds(0)), "Expected more chunks");
  map.removeTile({97, 1, 7});
  while (!rem_scan.step(std::chrono::microseconds(0))) {
  }
  ScanOutput rout;
  rem_scan.takeResults(rout.groups, rout.total_matches);
  require(rout.total_matches == 6 && findEntryAt(rout, {97, 1, 7}) == nullptr,
          "Mid-scan chunk removal must be survived cleanly");
}

void testItemCatalogFilters() {
  ClientDataService data;
  populateCatalogFixture(data);
  ItemCatalogService catalog;
  std::vector<size_t> idx;

  const auto all = queryCatalogIds(catalog, data, FindItemQuery{.include_creatures = true}, idx);
  require(!containsId(all, 99) && !containsId(all, 100) && containsId(all, 101),
          "Catalog must exclude server_id<100 and Deprecated, and include ItemGroup::Charges");

  using TF = FindItemTypeFilter::Flag;
  const std::vector<std::tuple<TF, uint32_t, uint32_t>> or_cases{
      {TF::Depot, 200, 203},     {TF::Mailbox, 201, 200},    {TF::TrashHolder, 202, 200},
      {TF::Container, 203, 201}, {TF::Door, 204, 200},       {TF::MagicField, 205, 200},
      {TF::Teleport, 206, 200},  {TF::Bed, 207, 200},        {TF::Key, 208, 200},
      {TF::Podium, 209, 200},    {TF::Weapon, 210, 211},     {TF::Ammo, 211, 300},
      {TF::Armor, 212, 211},     {TF::Armor, 300, 211},      {TF::Rune, 213, 212},
  };
  for (const auto &[flag, yes_id, no_id] : or_cases) {
    FindItemQuery q;
    q.type_filter.set(flag);
    const auto ids = queryCatalogIds(catalog, data, q, idx);
    require(containsId(ids, yes_id) && !containsId(ids, no_id), "OR type filter mismatch");
  }

  FindItemQuery qc;
  qc.type_filter.set(TF::Creature);
  catalog.query(data, qc, idx);
  require(idx.size() == 2 && catalog.entries()[idx[0]].is_creature, "Creature OR filter mismatch");
  qc.include_creatures = false;
  catalog.query(data, qc, idx);
  require(idx.empty(), "include_creatures=false must exclude creatures");
  qc.include_creatures = true;
  qc.prop_filter.set(FindItemPropertyFilter::Flag::Unmovable);
  catalog.query(data, qc, idx);
  require(idx.empty(), "Any active AND flag must exclude creatures");

  using PF = FindItemPropertyFilter::Flag;
  const std::vector<std::tuple<PF, uint32_t, uint32_t>> and_cases{
      {PF::Unpassable, 200, 203},     {PF::Unmovable, 200, 203},
      {PF::BlockMissiles, 204, 200},  {PF::BlockPathfinder, 205, 200},
      {PF::HasElevation, 207, 200},   {PF::HasElevation, 300, 200},
      {PF::FloorChange, 301, 200},    {PF::FullTile, 301, 200},
      {PF::Readable, 301, 200},       {PF::Writeable, 301, 200},
      {PF::Pickupable, 203, 200},     {PF::ForceUse, 210, 200},
      {PF::ForceUse, 208, 200},       {PF::DistRead, 301, 200},
      {PF::Rotatable, 209, 200},      {PF::Hangable, 301, 200},
      {PF::HasLight, 205, 200},       {PF::Animation, 206, 200},
      {PF::AlwaysTop, 301, 200},      {PF::IgnoreLook, 300, 200},
      {PF::HasCharges, 300, 200},     {PF::HasCharges, 301, 200},
      {PF::HasCharges, 101, 200},
      {PF::ClientCharges, 213, 300},  {PF::Decays, 212, 200},
      {PF::HasSpeed, 301, 200},
  };
  for (const auto &[flag, yes_id, no_id] : and_cases) {
    FindItemQuery q;
    q.prop_filter.set(flag);
    const auto ids = queryCatalogIds(catalog, data, q, idx);
    require(containsId(ids, yes_id) && !containsId(ids, no_id), "AND property filter mismatch");
  }
}

void testItemCatalogScoringSortAndEpochCache() {
  ClientDataService data;
  populateCatalogFixture(data);
  ItemCatalogService catalog;
  std::vector<size_t> idx;

  const auto num_exact = queryCatalogIds(catalog, data, FindItemQuery{.text = "2160"}, idx);
  require(containsId(num_exact, 2160) && containsId(num_exact, 2200) &&
              !containsId(num_exact, 21600),
          "Exact numeric '2160' must match SID/CID 2160 only, NOT 21600");

  const auto num_pref = queryCatalogIds(catalog, data, FindItemQuery{.text = "2160*"}, idx);
  require(num_pref.size() == 3 && num_pref[0] == 2200 && num_pref[1] == 2160 &&
              num_pref[2] == 21600,
          "'2160*' must rank exact SID/CID 2160 matches before prefix 21600");

  const auto two_h = queryCatalogIds(catalog, data, FindItemQuery{.text = "2handed"}, idx);
  require(two_h.size() == 1 && two_h[0] == 210, "'2handed' must not match numeric SID");

  const auto suf = queryCatalogIds(catalog, data, FindItemQuery{.text = "*sword"}, idx);
  const auto pre = queryCatalogIds(catalog, data, FindItemQuery{.text = "sword*"}, idx);
  const auto txt = queryCatalogIds(catalog, data, FindItemQuery{.text = "sword"}, idx);
  const auto sub = queryCatalogIds(catalog, data, FindItemQuery{.text = "*sword*"}, idx);
  require(containsId(suf, 2200) && containsId(suf, 2202) && !containsId(suf, 2201) && suf[0] == 2200 &&
              containsId(pre, 2200) && containsId(pre, 2201) && !containsId(pre, 2202) && pre[0] == 2200 &&
              txt.size() == 4 && txt[0] == 2200 && txt[1] == 210 && txt[2] == 2204 && txt[3] == 2201 &&
              sub.size() == 6 && sub[0] == 2200 && sub[1] == 210 && sub[2] == 2204 &&
              sub[3] == 2201 && sub[4] == 2202 && sub[5] == 2203,
          "Wildcard and relevance ranking order mismatch");

  const auto def_all = queryCatalogIds(catalog, data, FindItemQuery{.include_creatures = true}, idx);
  const auto by_id = queryCatalogIds(catalog, data, FindItemQuery{
      .sort_key = FindItemSortKey::ById, .sort_dir = FindItemSortDir::Descending,
      .include_creatures = false}, idx);
  const auto by_name = queryCatalogIds(catalog, data, FindItemQuery{
      .text = "*sword*", .sort_key = FindItemSortKey::ByName,
      .sort_dir = FindItemSortDir::Ascending}, idx);
  require(def_all.front() == 101 && def_all.back() == 0 &&
              by_id.front() == 21600 && by_id.back() == 101 && by_name.front() == 210,
          "Default/ById/ByName catalog sorting mismatch");

  const uint64_t epoch0 = catalog.cachedEpoch();
  catalog.query(data, FindItemQuery{.include_creatures = true}, idx);
  const auto fq = catalog.buildFilteredSearchQuery(idx, SearchScope::Selection);
  require(fq.target_item_ids.size() + fq.target_creature_names.size() == idx.size() &&
              fq.target_creature_names.size() == 2 &&
              fq.scope == SearchScope::Selection &&
              fq.title == "Filtered Search (" + std::to_string(idx.size()) + " items)",
          "buildFilteredSearchQuery mismatch");

  data.addMissingCreatureType("Frost Dragon", false)->outfit.lookType = 248;
  require(data.getCatalogEpoch() > epoch0, "Adding creature must bump catalog epoch");
  catalog.query(data, FindItemQuery{.text = "frost dragon"}, idx);
  require(catalog.cachedEpoch() == data.getCatalogEpoch() && idx.size() == 1 &&
              catalog.entries()[idx[0]].name == "Frost Dragon",
          "Catalog cache must auto-refresh on epoch increment");
}

void testProjectorAndContainerStripLayout() {
  ClientDataService data;
  populateMapTestClientData(data);
  auto state = buildProjectorSampleState();
  SearchResultProjector proj;
  const RowHeights h{};

  proj.project(state, &data.getItemDefinitionStore(), h);
  require(proj.totalGroups() == 3 && proj.totalMatches() == 103 &&
              proj.filteredGroups() == 3 && proj.filteredMatches() == 103 &&
              proj.rows()[0].group_index == 1,
          "Unfiltered projection metrics/default sort mismatch");

  state.sort_key = FindItemSortKey::ById;
  proj.collapseAll(state);
  proj.project(state, &data.getItemDefinitionStore(), h);
  require(proj.rows().size() == 3 && proj.rows()[0].group_index == 1 &&
              proj.rows()[1].group_index == 2 && proj.rows()[2].group_index == 0,
          "ById sort mismatch");

  state.sort_key = FindItemSortKey::ByName;
  proj.project(state, &data.getItemDefinitionStore(), h);
  require(proj.rows()[0].group_index == 2 && proj.rows()[1].group_index == 1 &&
              proj.rows()[2].group_index == 0,
          "ByName must be case-insensitive (alpha, Beta, charlie)");

  state.groups[1].expanded = true;
  state.sort_key = FindItemSortKey::Default;

  // Auto-expand: >100 header stays collapsed, child match always expands, <=100 expands
  state.live_filter = "BETA";
  proj.project(state, &data.getItemDefinitionStore(), h);
  require(proj.filteredGroups() == 1 && proj.filteredMatches() == 101 &&
              !proj.isGroupExpanded(state, 1) && proj.rows().size() == 1,
          "Header match >100 entries must stay collapsed");

  state.live_filter = "9988";
  proj.project(state, &data.getItemDefinitionStore(), h);
  require(proj.filteredGroups() == 1 && proj.filteredMatches() == 1 &&
              proj.isGroupExpanded(state, 1) && proj.rows().size() == 2 &&
              proj.rows()[1].entry_index == 77,
          "Child-only match must expand even for >100 entries");

  state.live_filter = "alpha";
  proj.project(state, &data.getItemDefinitionStore(), h);
  require(proj.isGroupExpanded(state, 2) && proj.rows().size() == 2,
          "Header match <=100 entries must auto-expand");
  proj.toggleGroupExpanded(state, 2);
  proj.project(state, &data.getItemDefinitionStore(), h);
  require(!proj.isGroupExpanded(state, 2) && !state.groups[2].expanded,
          "Filter-local toggle must not mutate manual expanded flag");

  // UID, AID, case-insensitive "POSITION:", contained item ID & resolved name
  for (const char *needle : {"5555", "6666", "POSITION: [100, 200, 7]", "2160", "CRYSTAL COIN"}) {
    state.live_filter = needle;
    proj.project(state, &data.getItemDefinitionStore(), h);
    require(proj.filteredGroups() == 1 && proj.rows()[0].group_index == 0,
            "Live filter failed to match UID/AID/position/contained item");
  }
  proj.project(state, nullptr, h);
  require(proj.filteredGroups() == 0, "Contained item name match requires ItemDefinitionStore*");

  // Clearing filter restores manual expanded state; check 38/44/74 offsets & findFirstVisibleRow
  state.live_filter.clear();
  proj.project(state, &data.getItemDefinitionStore(), h);
  require(proj.isGroupExpanded(state, 1) && !proj.isGroupExpanded(state, 2) &&
              !proj.isGroupExpanded(state, 0),
          "Clearing filter must restore manual group.expanded state");

  state.groups[0].expanded = true;
  state.groups[1].expanded = false;
  state.groups[2].expanded = true;
  proj.project(state, &data.getItemDefinitionStore(), h);
  require(proj.rows().size() == 5 && proj.rows()[0].y_offset == 4.0f &&
              proj.rows()[2].height == 44.0f && proj.rows()[4].y_offset == 178.0f &&
              proj.rows()[4].height == 74.0f &&
              proj.rows()[4].kind == ProjectedRowKind::ContainerChild &&
              proj.findFirstVisibleRow(0.0f) == 0 && proj.findFirstVisibleRow(42.0f) == 1 &&
              proj.findFirstVisibleRow(178.0f) == 4 &&
              proj.findFirstVisibleRow(9999.0f) == proj.rows().size() &&
              proj.findRowAtY(180.0f) == std::optional<size_t>{4} &&
              !proj.findRowAtY(44.0f).has_value(),
          "Variable-height row offsets or O(log N) lookup mismatch");

  static_assert(computeContainerStripLayout(200.0f, 0) == ContainerStripLayout{0, 0, true});
  static_assert(computeContainerStripLayout(104.0f, 3) == ContainerStripLayout{3, 0, false});
  static_assert(computeContainerStripLayout(104.0f, 4) == ContainerStripLayout{2, 2, false});
  static_assert(computeContainerStripLayout(32.0f, 3) == ContainerStripLayout{0, 3, false});
  static_assert(computeContainerStripLayout(10.0f, 3) == ContainerStripLayout{0, 3, false});
}

void testSearchControllerLifecycleAndHotkeys() {
  ClientDataService data;
  populateMapTestClientData(data);

  MockSearchHost host;
  constexpr SearchController::SessionID kSidA = 1, kSidB = 2;
  host.addSession(kSidA, data, 100);
  host.addSession(kSidB, data, 200);
  SearchController controller = host.createController(data);

  controller.setActiveSession(kSidA);
  require(controller.startCategorySearch(kSidA, SearchCategory::UniqueId, SearchScope::Map) &&
              controller.startCategorySearch(kSidB, SearchCategory::UniqueId, SearchScope::Map),
          "Starting concurrent searches failed");
  controller.processFrame(std::chrono::microseconds(0));
  require(host.sessions[kSidA]->search_state.progress.units_processed == 1 &&
              host.sessions[kSidB]->search_state.progress.units_processed == 0,
          "Active session must be prioritized");

  controller.setActiveSession(kSidB);
  while (controller.hasAnyActiveSearch()) controller.processFrame(std::chrono::seconds(1));
  require(host.sessions[kSidA]->search_state.total_matches == 3 &&
              host.sessions[kSidB]->search_state.total_matches == 3 &&
              host.completed.size() == 2 &&
              host.sessions[kSidA]->search_state.groups[0].entries[0].unique_id < 200 &&
              host.sessions[kSidB]->search_state.groups[0].entries[0].unique_id >= 200,
          "Multi-session results must stay cleanly isolated");

  // Destroy background session mid-scan
  host.completed.clear();
  controller.setActiveSession(kSidA);
  controller.startCategorySearch(kSidA, SearchCategory::UniqueId, SearchScope::Map);
  controller.startCategorySearch(kSidB, SearchCategory::UniqueId, SearchScope::Map);
  controller.onSessionDestroyed(kSidB);
  host.sessions.erase(kSidB);
  require(!controller.hasActiveSearch(kSidB) && controller.hasActiveSearch(kSidA),
          "onSessionDestroyed(bg) must cancel only background scan");
  while (controller.hasAnyActiveSearch()) controller.processFrame(std::chrono::seconds(1));
  require(host.completed.size() == 1 && host.completed[0].first == kSidA,
          "Foreground scan must finish after background destruction");

  // Refresh re-runs last_query & clears isStale()
  auto &state_a = host.sessions[kSidA]->search_state;
  require(!state_a.isStale(host.sessions[kSidA]->mutation_epoch), "Must not start stale");
  addTileItem(host.sessions[kSidA]->map, data, {1, 2, 7}, kPlainItemId)->setUniqueId(199);
  ++host.sessions[kSidA]->mutation_epoch;
  require(state_a.isStale(host.sessions[kSidA]->mutation_epoch) &&
              controller.refreshCurrentSearch(kSidA),
          "Stale search must be refreshable");
  while (controller.hasAnyActiveSearch()) controller.processFrame(std::chrono::seconds(1));
  require(!state_a.isStale(host.sessions[kSidA]->mutation_epoch) &&
              state_a.total_matches == 4,
          "Refresh must update results and clear staleness");

  // onClientDataUnloaded cancels scans & invalidates catalog
  std::vector<size_t> scratch;
  controller.getCatalogService().query(data, FindItemQuery{}, scratch);
  require(controller.getCatalogService().isCacheValid(), "Catalog must be warm");
  controller.startCategorySearch(kSidA, SearchCategory::UniqueId, SearchScope::Map);
  controller.onClientDataUnloaded();
  require(!controller.hasAnyActiveSearch() && !controller.getCatalogService().isCacheValid() &&
              !controller.getActiveSession().has_value() && !state_a.progress.active,
          "onClientDataUnloaded must cancel all scans and invalidate catalog");

  // HotkeyRegistry defaults & legacy migration
  const HotkeyRegistry defs = HotkeyRegistry::createDefaults();
  const auto *fb = defs.findByAction(MapEditor::Domain::Actions::FIND_ITEM);
  const auto *jb = defs.findByAction(MapEditor::Domain::Actions::JUMP_TO_ITEM);
  const auto *rb = defs.findByAction(MapEditor::Domain::Actions::REPLACE_ITEMS);
  const auto *csf = defs.findByKey(GLFW_KEY_F, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT);
  require(fb != nullptr && HotkeyRegistry::formatShortcut(*fb) == "Ctrl+F" &&
              jb != nullptr && HotkeyRegistry::formatShortcut(*jb) == "Ctrl+J" &&
              rb != nullptr && HotkeyRegistry::formatShortcut(*rb) == "Ctrl+Shift+F" &&
              defs.findByAction("ADVANCED_SEARCH") == nullptr &&
              defs.findByAction("QUICK_SEARCH") == nullptr &&
              csf != nullptr && csf->action_id == MapEditor::Domain::Actions::REPLACE_ITEMS,
          "HotkeyRegistry search defaults mismatch");

  HotkeyBindingMap legacy;
  legacy["QUICK_SEARCH"] = HotkeyBinding{"QUICK_SEARCH", GLFW_KEY_K, GLFW_MOD_CONTROL, ""};
  legacy["ADVANCED_SEARCH"] = HotkeyBinding{
      "ADVANCED_SEARCH", GLFW_KEY_F, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT, "search"};
  HotkeyRegistry::migrateLegacyBindings(legacy);
  require(!legacy.contains("QUICK_SEARCH") && !legacy.contains("ADVANCED_SEARCH") &&
              legacy.contains(MapEditor::Domain::Actions::FIND_ITEM) &&
              legacy[MapEditor::Domain::Actions::FIND_ITEM].key == GLFW_KEY_K &&
              legacy[MapEditor::Domain::Actions::FIND_ITEM].category == "search",
          "Legacy migration must move QUICK_SEARCH->FIND_ITEM and drop ADVANCED_SEARCH");

  HotkeyBindingMap both;
  both["QUICK_SEARCH"] = HotkeyBinding{"QUICK_SEARCH", GLFW_KEY_K, GLFW_MOD_CONTROL, "search"};
  both[MapEditor::Domain::Actions::FIND_ITEM] =
      HotkeyBinding{MapEditor::Domain::Actions::FIND_ITEM, GLFW_KEY_F, GLFW_MOD_CONTROL, "search"};
  HotkeyRegistry::migrateLegacyBindings(both);
  require(!both.contains("QUICK_SEARCH") &&
              both[MapEditor::Domain::Actions::FIND_ITEM].key == GLFW_KEY_F,
          "Existing FIND_ITEM must not be overwritten by legacy QUICK_SEARCH");
}

} // namespace

int main() {
  try {
    testFindItemUniqueActionAndContainers();
    testWriteableTeleportsCreaturesPickupableAndEverything();
    testMissingGroundAndSelectionScope();
    testTimeSlicingCancellationChunkRemovalAndGrouping();
    testItemCatalogFilters();
    testItemCatalogScoringSortAndEpochCache();
    testProjectorAndContainerStripLayout();
    testSearchControllerLifecycleAndHotkeys();
    std::cout << "SearchServiceTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "SearchServiceTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
