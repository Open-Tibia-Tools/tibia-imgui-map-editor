#pragma once

/**
 * @file ReplaceEngineEdgeCaseTests.h
 * @brief Regression tests for ReplaceApplyService subtype domains, zero-ID
 *        item safety across Phase 1/3, failed zero-ID container removal
 *        cleanliness, and AddToTile Ground-target protection.
 */

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/Tile.h"
#include "Services/Replace/ReplaceApplyService.h"
#include "Services/Replace/ReplacePlanService.h"
#include "Services/Replace/ReplacePreviewTileMap.h"
#include "Services/Replace/SyncForkJoinPool.h"
#include "Tests/ReplaceTestFixtures.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace MapEditor::Tests::ReplaceEngineEdgeCases {

namespace Detail {

using ReplaceFixtures::makeItem;
using ReplaceFixtures::requireCheck;

inline Domain::ItemType makeEdgeType(
    uint16_t id, Domain::ItemGroup group = Domain::ItemGroup::None,
    Domain::ItemFlag flags = Domain::ItemFlag::None,
    Domain::ItemTypeEnum type_enum = Domain::ItemTypeEnum::None) {
  Domain::ItemType t = ReplaceFixtures::makeItemType(id, group, 0u, flags);
  t.item_type = type_enum;
  return t;
}

inline Domain::ItemDefinitionStore makeStore() {
  Domain::ItemDefinitionStore store;
  store.setItems({
      makeEdgeType(100, Domain::ItemGroup::Ground),
      makeEdgeType(101, Domain::ItemGroup::Ground),
      makeEdgeType(102, Domain::ItemGroup::Ground),
      makeEdgeType(200, Domain::ItemGroup::None),
      makeEdgeType(201, Domain::ItemGroup::None),
      makeEdgeType(202, Domain::ItemGroup::None),
      makeEdgeType(300, Domain::ItemGroup::Container, Domain::ItemFlag::None,
                   Domain::ItemTypeEnum::Container),
      makeEdgeType(400, Domain::ItemGroup::None, Domain::ItemFlag::Stackable),
      makeEdgeType(410, Domain::ItemGroup::Fluid),
      makeEdgeType(411, Domain::ItemGroup::Splash),
  });
  return store;
}

} // namespace Detail

inline void testStackableToFluidSubtypeResetAndZeroIdSafety() {
  using namespace Domain;
  using namespace Domain::History;
  using namespace Domain::Replace;
  using namespace Services::Replace;

  const ItemDefinitionStore store = Detail::makeStore();
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  HistoryManager history;

  // 1) Stackable (count=50) -> FluidContainer resets subtype to LIQUID_NONE;
  //    Stackable (count=50) -> Splash resets subtype to LIQUID_WATER.
  const Position p_sub{10, 10, 7};
  Tile *t_sub = map.getOrCreateTile(p_sub);
  t_sub->setGround(Detail::makeItem(store, 100));
  t_sub->addItem(Detail::makeItem(store, 400, 50u));
  t_sub->addItem(Detail::makeItem(store, 400, 50u));

  // Use two separate tiles so each tests a distinct target domain.
  const Position p_splash{11, 10, 7};
  Tile *t_splash = map.getOrCreateTile(p_splash);
  t_splash->setGround(Detail::makeItem(store, 100));
  t_splash->addItem(Detail::makeItem(store, 400, 50u));

  ReplacePlanService planner;
  {
    const ViewportRegion vp_sub{.floors = {{7, {10, 10, 10, 10}}}};
    const ReplacePlan plan_fluid = planner.planAll({
        .map = &map,
        .item_store = &store,
        .request = {.groups = {RuleGroup{.sources = {400}, .targets = {{410, 100}}}},
                    .scope = ReplaceScope::Viewport,
                    .viewport = vp_sub,
                    .seed = 1u},
    });
    const auto res = ReplaceApplyService::apply(
        {.map = &map, .item_store = &store, .history = &history}, plan_fluid);
    Detail::requireCheck(
        res.status == ReplaceApplyStatus::Ok &&
            t_sub->getItem(0)->getServerId() == 410u &&
            t_sub->getItem(0)->getCount() == LIQUID_NONE &&
            t_sub->getItem(1)->getServerId() == 410u &&
            t_sub->getItem(1)->getCount() == LIQUID_NONE,
        "Stackable (count=50) -> FluidContainer must reset count to LIQUID_NONE");

    Detail::requireCheck(!history.undo(&map, &store).empty() &&
                             t_sub->getItem(0)->getServerId() == 400u &&
                             t_sub->getItem(0)->getCount() == 50u,
                         "Undo must restore Stackable count=50");
    Detail::requireCheck(!history.redo(&map, &store).empty() &&
                             t_sub->getItem(0)->getServerId() == 410u &&
                             t_sub->getItem(0)->getCount() == LIQUID_NONE,
                         "Redo must re-apply FluidContainer LIQUID_NONE");
  }
  {
    const ViewportRegion vp_spl{.floors = {{7, {11, 10, 11, 10}}}};
    const ReplacePlan plan_splash = planner.planAll({
        .map = &map,
        .item_store = &store,
        .request = {.groups = {RuleGroup{.sources = {400}, .targets = {{411, 100}}}},
                    .scope = ReplaceScope::Viewport,
                    .viewport = vp_spl,
                    .seed = 2u},
    });
    const auto res = ReplaceApplyService::apply(
        {.map = &map, .item_store = &store, .history = &history}, plan_splash);
    Detail::requireCheck(
        res.status == ReplaceApplyStatus::Ok &&
            t_splash->getItem(0)->getServerId() == 411u &&
            t_splash->getItem(0)->getCount() == LIQUID_WATER,
        "Stackable (count=50) -> Splash must reset count to LIQUID_WATER");
  }

  // 2) Zero-ID stack item promoted to Ground in Phase 1 MUST NOT be deleted by
  //    Phase 3 Remove (even when original zero-ID ground + another zero-ID
  //    stack item are scheduled for Remove!).
  const Position p_zero{14, 10, 7};
  Tile *t_zero = map.getOrCreateTile(p_zero);
  t_zero->setGround(Detail::makeItem(store, 100));
  t_zero->addItem(Detail::makeItem(store, 200)); // zero-ID: Replace -> Ground 101
  t_zero->addItem(Detail::makeItem(store, 202)); // zero-ID: Remove
  t_zero->addItem(Detail::makeItem(store, 201)); // zero-ID: keeper
  t_zero->getGround()->setInstanceId(0ULL);
  for (size_t i = 0; i < t_zero->getItemCount(); ++i) {
    t_zero->getItem(i)->setInstanceId(0ULL);
  }

  const ViewportRegion vp_zero{.floors = {{7, {14, 10, 14, 10}}}};
  const std::vector<RuleGroup> zero_rules = {
      RuleGroup{.sources = {100}, .remove = true},
      RuleGroup{.sources = {200}, .targets = {{101, 100}}},
      RuleGroup{.sources = {202}, .remove = true},
  };
  const auto preview_zero = ReplacePlanService::buildPreviewSnapshot({
      .map = &map,
      .item_store = &store,
      .seed = 77ULL,
      .scope = ReplaceScope::Viewport,
      .active_viewport = vp_zero,
      .groups = zero_rules,
  });
  const ReplacePlan plan_zero = planner.planAll({
      .map = &map,
      .item_store = &store,
      .request = {.groups = zero_rules,
                  .scope = ReplaceScope::Viewport,
                  .viewport = vp_zero,
                  .seed = 77ULL,
                  .use_position_hash_rng = true},
  });
  const auto res_zero = ReplaceApplyService::apply(
      {.map = &map, .item_store = &store, .history = &history}, plan_zero);
  Detail::requireCheck(
      res_zero.status == ReplaceApplyStatus::Ok && t_zero->hasGround() &&
          t_zero->getGround()->getServerId() == 101u &&
          t_zero->getGround()->getInstanceId() == 0ULL &&
          t_zero->getItemCount() == 1u &&
          t_zero->getItem(0)->getServerId() == 201u &&
          t_zero->getItem(0)->getInstanceId() == 0ULL,
      "Zero-ID stack item promoted to Ground must survive Phase 3 Remove and restore ID=0");
  Detail::requireCheck(
      preview_zero.tile_overrides != nullptr &&
          preview_zero.tile_overrides->findOverrideTile(14, 10, 7) != nullptr &&
          t_zero->hasSameState(
              preview_zero.tile_overrides->findOverrideTile(14, 10, 7)),
      "Zero-ID promotion preview tile_overrides must match applied tile");

  Detail::requireCheck(!history.undo(&map, &store).empty() &&
                           t_zero->hasGround() &&
                           t_zero->getGround()->getServerId() == 100u &&
                           t_zero->getItemCount() == 3u,
                       "Undo must restore zero-ID tile cleanly");
  Detail::requireCheck(!history.redo(&map, &store).empty() &&
                           t_zero->hasGround() &&
                           t_zero->getGround()->getServerId() == 101u &&
                           t_zero->getItemCount() == 1u,
                       "Redo must re-apply zero-ID promoted ground cleanly");

  // 3) Failed zero-ID container child removal MUST NOT dirty tile or push
  //    phantom undo entry!
  const Position p_fail{16, 10, 7};
  Tile *t_fail = map.getOrCreateTile(p_fail);
  t_fail->setGround(Detail::makeItem(store, 100));
  auto bag = Detail::makeItem(store, 300);
  bag->addContainerItem(Detail::makeItem(store, 201));
  t_fail->addItem(std::move(bag));
  t_fail->getItem(0)->setInstanceId(0ULL);
  t_fail->getItem(0)->getContainerItems()[0]->setInstanceId(0ULL);
  Chunk *fail_chunk = t_fail->getParentChunk();
  Detail::requireCheck(fail_chunk != nullptr, "expected parent chunk");
  fail_chunk->setDirty(false);
  const uint32_t fail_chunk_ver = fail_chunk->getContentVersion();

  HistoryManager clean_history;
  const uint32_t rev_before = map.getRevision();
  ReplacePlan bad_zero_remove;
  bad_zero_remove.map_revision = rev_before;
  bad_zero_remove.tile_ops.push_back(PlannedTileOps{
      .pos = p_fail,
      .ops = {PlannedItemOp{
          .kind = PlannedOpKind::Remove,
          .location = {.kind = ItemLocationKind::ContainerChild,
                       .stack_index = 0u,
                       .entity_instance_id = 0ULL,
                       .container_path = {99u}}, // out-of-bounds missing child!
          .source_id = 202u,
          .target_id = 0u,
      }},
  });
  const auto res_fail = ReplaceApplyService::apply(
      {.map = &map, .item_store = &store, .history = &clean_history},
      bad_zero_remove);
  Detail::requireCheck(
      res_fail.status == ReplaceApplyStatus::EmptyPlan &&
          res_fail.removed_count == 0u && res_fail.affected_tiles == 0u &&
          !fail_chunk->isDirty() &&
          fail_chunk->getContentVersion() == fail_chunk_ver &&
          !clean_history.canUndo() &&
          clean_history.entryCount() == 0u && map.getRevision() == rev_before &&
          t_fail->getItem(0)->getContainerItems().size() == 1u,
      "Failed zero-ID container child remove must not dirty tile or push phantom undo");

  std::cout << "[PASS] Edge Case 3: Subtype reset, zero-ID ground promotion & clean failed container remove\n";
}

inline void testAddToTileWithGroundTargetNeverOverwritesGround() {
  using namespace Domain;
  using namespace Domain::History;
  using namespace Domain::Replace;
  using namespace Services::Replace;

  const ItemDefinitionStore store = Detail::makeStore();
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  HistoryManager history;

  const Position p_with_gnd{20, 10, 7};
  Tile *t_with = map.getOrCreateTile(p_with_gnd);
  t_with->setGround(Detail::makeItem(store, 100));
  t_with->addItem(Detail::makeItem(store, 200));

  const Position p_no_gnd{21, 10, 7};
  Tile *t_none = map.getOrCreateTile(p_no_gnd);
  t_none->addItem(Detail::makeItem(store, 200));
  Chunk *add_chunk = t_with->getParentChunk();
  Detail::requireCheck(add_chunk != nullptr, "expected parent chunk");
  add_chunk->setDirty(false);
  const uint32_t add_chunk_ver = add_chunk->getContentVersion();

  ReplacePlanService planner;
  const uint32_t rev_before = map.getRevision();
  const ReplacePlan ground_add_only = planner.planAll({
      .map = &map,
      .item_store = &store,
      .request = {.groups = {RuleGroup{.sources = {200},
                                       .targets = {{102, 100}},
                                       .action = RuleAction::Add}},
                  .scope = ReplaceScope::AllMap,
                  .seed = 5u},
  });
  const auto res_only = ReplaceApplyService::apply(
      {.map = &map, .item_store = &store, .history = &history},
      ground_add_only);
  Detail::requireCheck(
      res_only.status == ReplaceApplyStatus::EmptyPlan &&
          res_only.added_count == 0u && !history.canUndo() &&
          map.getRevision() == rev_before && !add_chunk->isDirty() &&
          add_chunk->getContentVersion() == add_chunk_ver &&
          t_with->hasGround() &&
          t_with->getGround()->getServerId() == 100u &&
          t_with->getItemCount() == 1u && !t_none->hasGround() &&
          t_none->getItemCount() == 1u,
      "AddToTile with Ground target must never overwrite ground or place ground on stack");

  // Mixed: Add Ground (102) on source 200 + Add Stack (201) on source 100 ->
  // only non-ground 201 is added, existing ground 100 stays untouched!
  const ReplacePlan mixed_add = planner.planAll({
      .map = &map,
      .item_store = &store,
      .request =
          {.groups = {RuleGroup{.sources = {200},
                                .targets = {{102, 100}},
                                .action = RuleAction::Add},
                      RuleGroup{.sources = {100},
                                .targets = {{201, 100}},
                                .action = RuleAction::Add}},
           .scope = ReplaceScope::AllMap,
           .seed = 6u},
  });
  const auto res_mixed = ReplaceApplyService::apply(
      {.map = &map, .item_store = &store, .history = &history}, mixed_add);
  Detail::requireCheck(
      res_mixed.status == ReplaceApplyStatus::Ok && res_mixed.added_count == 1u &&
          t_with->getGround()->getServerId() == 100u &&
          t_with->getItemCount() == 2u &&
          t_with->getItem(1)->getServerId() == 201u && !t_none->hasGround() &&
          t_none->getItemCount() == 1u,
      "Mixed AddToTile must skip Ground target while applying non-ground Add cleanly");

  std::cout << "[PASS] Edge Case 4a: AddToTile with Ground target never overwrites ground\n";
}

inline void testSyncForkJoinPoolReuseExternalPoolAndExceptions() {
  using namespace Domain;
  using namespace Domain::Replace;
  using namespace Services::Replace;

  SyncForkJoinPool pool(4u);
  Detail::requireCheck(pool.workerCount() == 4u,
                       "SyncForkJoinPool workerCount mismatch");

  // 1) Reuse across varying active_workers waves (1, 4, 2, 4).
  std::array<std::atomic<int>, 4> counts{};
  auto resetCounts = [&]() {
    for (auto &c : counts) {
      c.store(0, std::memory_order_relaxed);
    }
  };

  pool.run(1u, [&](size_t w) { counts[w].fetch_add(1); });
  Detail::requireCheck(counts[0] == 1 && counts[1] == 0 && counts[2] == 0 &&
                           counts[3] == 0,
                       "run(1) must execute only worker 0");

  resetCounts();
  pool.run(4u, [&](size_t w) { counts[w].fetch_add(1); });
  pool.run(4u, [&](size_t w) { counts[w].fetch_add(1); });
  Detail::requireCheck(counts[0] == 2 && counts[1] == 2 && counts[2] == 2 &&
                           counts[3] == 2,
                       "repeated run(4) must reuse workers cleanly");

  resetCounts();
  pool.run(2u, [&](size_t w) { counts[w].fetch_add(1); });
  Detail::requireCheck(counts[0] == 1 && counts[1] == 1 && counts[2] == 0 &&
                           counts[3] == 0,
                       "run(2) must execute only workers 0 and 1");

  // 2) Background worker exception propagates cleanly without breaking pool.
  bool caught_bg = false;
  try {
    pool.run(4u, [](size_t w) {
      if (w == 2u) {
        throw std::runtime_error("bg worker boom");
      }
    });
  } catch (const std::runtime_error &e) {
    caught_bg = (std::string(e.what()) == "bg worker boom");
  }
  Detail::requireCheck(caught_bg,
                       "SyncForkJoinPool must propagate background exception");

  // 3) Simultaneous main-thread + background exception rethrows main exception
  //    (logging suppressed background error) and leaves pool reusable.
  bool caught_main = false;
  try {
    pool.run(4u, [](size_t w) {
      if (w == 0u) {
        throw std::runtime_error("main thread boom");
      }
      if (w == 2u) {
        throw std::runtime_error("bg suppressed boom");
      }
    });
  } catch (const std::runtime_error &e) {
    caught_main = (std::string(e.what()) == "main thread boom");
  }
  Detail::requireCheck(
      caught_main,
      "SyncForkJoinPool must rethrow main-thread exception when both throw");

  resetCounts();
  pool.run(4u, [&](size_t w) { counts[w].fetch_add(1); });
  Detail::requireCheck(counts[0] == 1 && counts[1] == 1 && counts[2] == 1 &&
                           counts[3] == 1,
                       "SyncForkJoinPool must remain reusable after exceptions");

  // 4) Multiple ReplacePlanService instances sharing one external pool produce
  //    bit-identical results to single-step inline planning.
  const ItemDefinitionStore store = Detail::makeStore();
  ChunkedMap map;
  map.createNew(512, 512, 1098);
  ReplaceFixtures::populate16Chunks(map, store);

  const ReplacePlanJobContext job{
      .map = &map,
      .item_store = &store,
      .request = {.groups = {RuleGroup{.sources = {100},
                                       .targets = {{101, 50}, {102, 50}}}},
                  .scope = ReplaceScope::AllMap,
                  .seed = 0x13572468ULL},
  };
  ReplacePlanService planner_a(&pool);
  ReplacePlanService planner_b(&pool);
  const ReplacePlan plan_a = planner_a.planAll(job);
  const ReplacePlan plan_b = planner_b.planAll(job);
  Detail::requireCheck(
      plan_a.total_potential_matches == 16u && plan_a.tile_ops == plan_b.tile_ops,
      "Shared external SyncForkJoinPool must yield deterministic identical plans");

  std::cout << "[PASS] Edge Case 9: SyncForkJoinPool reuse, external pool sharing & exception propagation\n";
}

inline void runAll() {
  testStackableToFluidSubtypeResetAndZeroIdSafety();
  testAddToTileWithGroundTargetNeverOverwritesGround();
  testSyncForkJoinPoolReuseExternalPoolAndExceptions();
}

} // namespace MapEditor::Tests::ReplaceEngineEdgeCases
