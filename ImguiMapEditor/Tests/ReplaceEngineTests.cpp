#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/Replace/MapItemCollector.h"
#include "Services/Replace/ReplaceApplyService.h"
#include "Services/Replace/ReplacePlanService.h"
#include "Services/Replace/ReplacePreviewTileMap.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/ReplaceEngineEdgeCaseTests.h"
#include "Tests/TestEntry.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Domain::Replace;
using MapEditor::Domain::Selection::SelectionEntry;
using namespace MapEditor::Services::Replace;
using MapEditor::Services::Selection::SelectionService;

void require(bool cond, const char *msg) {
  if (!cond) throw std::runtime_error(msg);
}

ItemType makeType(uint16_t id, ItemGroup group = ItemGroup::None,
                  ItemFlag flags = ItemFlag::None, int8_t top_order = 0,
                  ItemTypeEnum type_enum = ItemTypeEnum::None) {
  ItemType t;
  t.server_id = id;
  t.client_id = id + 1000u;
  t.group = group;
  t.flags = flags;
  t.always_on_top_order = top_order;
  t.item_type = type_enum;
  return t;
}

ItemDefinitionStore makeTestStore() {
  ItemDefinitionStore store;
  std::vector<ItemType> items = {
      makeType(100, ItemGroup::Ground),
      makeType(101, ItemGroup::Ground),
      makeType(102, ItemGroup::Ground),
      makeType(103, ItemGroup::Ground),
      makeType(200, ItemGroup::None),
      makeType(201, ItemGroup::None),
      makeType(202, ItemGroup::None),
      makeType(210, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1),
      makeType(211, ItemGroup::None, ItemFlag::AlwaysOnBottom, 2),
      makeType(212, ItemGroup::None, ItemFlag::OnTop, 0),
      makeType(300, ItemGroup::Container, ItemFlag::None, 0, ItemTypeEnum::Container),
      makeType(301, ItemGroup::Container, ItemFlag::None, 0, ItemTypeEnum::Container),
      makeType(400, ItemGroup::None, ItemFlag::Stackable),
      makeType(401, ItemGroup::None, ItemFlag::Stackable),
      makeType(410, ItemGroup::Fluid),
      makeType(411, ItemGroup::Splash),
  };
  for (uint16_t bid = 500; bid <= 513; ++bid) {
    items.push_back(makeType(bid, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1));
  }
  store.setItems(std::move(items));
  return store;
}

std::unique_ptr<Item> makeItem(const ItemDefinitionStore &store, uint16_t id,
                               uint16_t count = 1) {
  auto item = std::make_unique<Item>(id, count);
  if (const ItemType *t = store.getItemTypeByServerId(id)) {
    item->setType(t);
    item->setClientId(t->client_id);
  }
  return item;
}

void testDeterminismSteppingCancelAndStaleGuard() {
  const ItemDefinitionStore store = makeTestStore();
  ChunkedMap map;
  map.createNew(512, 512, 1098);

  // 16 chunks (> kParallelMinChunks) exercises parallel fork-join.
  for (int32_t cx = 0; cx < 4; ++cx) {
    for (int32_t cy = 0; cy < 4; ++cy) {
      Tile *tile = map.getOrCreateTile(Position{cx * 32 + 5, cy * 32 + 7, 7});
      tile->setGround(makeItem(store, 100));
      tile->addItem(makeItem(store, 200));
    }
  }

  ReplacePlanJobContext ctx{
      .map = &map,
      .item_store = &store,
      .map_mutation_epoch = 42,
      .request = {.groups = {RuleGroup{.sources = {100}, .targets = {{101, 40}, {102, 35}}},
                             RuleGroup{.sources = {200}, .targets = {{201, 50}, {202, 50}}}},
                  .scope = ReplaceScope::AllMap,
                  .seed = 0x123456789ABCDEF0ULL},
  };

  ReplacePlanService parallel_planner;
  const ReplacePlan plan_parallel = parallel_planner.planAll(ctx);

  ReplacePlanService step_planner;
  step_planner.start(ctx);
  size_t steps = 0;
  while (step_planner.isActive()) {
    step_planner.step(std::chrono::microseconds(0));
    ++steps;
  }
  require(steps >= 16u, "expected >= 16 single-chunk steps");
  const ReplacePlan plan_stepped = step_planner.takePlan();
  require(plan_parallel.tile_ops == plan_stepped.tile_ops,
          "1-thread stepped plan must be bit-identical to N-thread fork-join");
  require(plan_parallel.total_potential_matches == 32u, "expected 32 matches");

  ctx.request.seed = 0xFEDCBA9876543210ULL;
  require(parallel_planner.planAll(ctx).tile_ops != plan_parallel.tile_ops,
          "different seeds should produce different plans");

  step_planner.start(ctx);
  step_planner.step(std::chrono::microseconds(0));
  step_planner.cancel();
  require(step_planner.getState() == ReplacePlanState::Cancelled && !step_planner.isActive(),
          "cancel() must leave planner in Cancelled state");

  HistoryManager history;
  require(ReplaceApplyService::apply(
              {.map = &map, .item_store = &store, .history = &history,
               .expected_map_mutation_epoch = 99ULL},
              plan_parallel)
                  .status == ReplaceApplyStatus::StalePlan,
          "epoch mismatch must return StalePlan");

  map.markChanged();
  require(ReplaceApplyService::apply(
              {.map = &map, .item_store = &store, .history = &history}, plan_parallel)
                  .status == ReplaceApplyStatus::StalePlan &&
              !history.canUndo(),
          "revision mismatch must return StalePlan without mutating map");
}

void testPrecedenceShadowingSinglePassAndThreePhase() {
  const ItemDefinitionStore store = makeTestStore();
  ChunkedMap map;
  map.createNew(64, 64, 1098);

  const Position p1{10, 10, 7};
  Tile *t1 = map.getOrCreateTile(p1);
  t1->setGround(makeItem(store, 100));
  t1->addItem(makeItem(store, 200));

  ReplacePlanService planner;
  const ReplacePlan shadowed = planner.planAll({
      .map = &map,
      .item_store = &store,
      .request = {.groups = {RuleGroup{.sources = {100}, .targets = {{101, 100}}},
                             RuleGroup{.sources = {100}, .targets = {{102, 0}}}},
                  .scope = ReplaceScope::AllMap,
                  .seed = 7},
  });
  require(shadowed.total_potential_matches == 0u && shadowed.empty(),
          "0%-probability later rule must shadow earlier rule with 0 hits");

  const ReplacePlan plan = planner.planAll({
      .map = &map,
      .item_store = &store,
      .request =
          {.groups = {RuleGroup{.sources = {100}, .remove = true},
                      RuleGroup{.sources = {200}, .targets = {{201, 100}}, .action = RuleAction::Add},
                      RuleGroup{.sources = {201}, .targets = {{202, 100}}}},
           .scope = ReplaceScope::AllMap,
           .seed = 11},
  });
  HistoryManager history;
  const auto applied = ReplaceApplyService::apply(
      {.map = &map, .item_store = &store, .history = &history}, plan);
  require(applied.status == ReplaceApplyStatus::Ok && !t1->hasGround() &&
              t1->getItemCount() == 2u && t1->getItem(0)->getServerId() == 200u &&
              t1->getItem(1)->getServerId() == 201u,
          "Add-before-Remove must allow newly added item 201 to survive without chaining to 202");

  t1->setGround(makeItem(store, 102));
  ReplacePlan zero_plan;
  zero_plan.map_revision = map.getRevision();
  zero_plan.tile_ops.push_back(PlannedTileOps{
      .pos = p1,
      .ops = {PlannedItemOp{.kind = PlannedOpKind::Replace,
                            .location = {.kind = ItemLocationKind::Ground,
                                         .entity_instance_id = t1->getGround()->getInstanceId()},
                            .source_id = 102,
                            .target_id = 0}},
  });
  require(ReplaceApplyService::apply({.map = &map, .item_store = &store, .history = &history},
                                     zero_plan)
                  .status == ReplaceApplyStatus::EmptyPlan &&
              t1->getGround()->getServerId() == 102u,
          "target_id == 0 must be safely skipped");
}

void testNestedContainersAttributesAndSubtypeNormalization() {
  const ItemDefinitionStore store = makeTestStore();
  ChunkedMap map;
  map.createNew(64, 64, 1098);

  const Position pos{12, 12, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(makeItem(store, 100));

  auto bag1 = makeItem(store, 300);
  bag1->setActionId(1234);
  bag1->setUniqueId(5678);
  bag1->setText("quest bag");
  auto bag2 = makeItem(store, 300);
  auto bag3 = makeItem(store, 300);
  bag3->addContainerItem(makeItem(store, 400, 50));
  bag3->addContainerItem(makeItem(store, 200));
  bag3->addContainerItem(makeItem(store, 202));
  bag2->addContainerItem(std::move(bag3));
  bag1->addContainerItem(std::move(bag2));
  tile->addItem(std::move(bag1));
  tile->addItem(makeItem(store, 201, 1));
  tile->addItem(makeItem(store, 410, MapEditor::Domain::LIQUID_BLOOD));

  ReplacePlanService planner;
  const ReplacePlan plan = planner.planAll({
      .map = &map,
      .item_store = &store,
      .request =
          {.groups =
               {RuleGroup{.sources = {300}, .targets = {{301, 100}}},
                RuleGroup{.sources = {400}, .targets = {{401, 100}}},
                RuleGroup{.sources = {200}, .targets = {{212, 100}}, .action = RuleAction::Add},
                RuleGroup{.sources = {202}, .remove = true},
                RuleGroup{.sources = {201}, .targets = {{410, 100}}},
                RuleGroup{.sources = {410}, .targets = {{201, 100}}}},
           .scope = ReplaceScope::AllMap,
           .seed = 99},
  });

  HistoryManager history;
  const auto res = ReplaceApplyService::apply(
      {.map = &map, .item_store = &store, .history = &history}, plan);
  require(res.status == ReplaceApplyStatus::Ok && res.added_count == 1u &&
              res.removed_count == 1u,
          "container 3-level apply failed");

  const Item *top = tile->getItem(0);
  require(top && top->getServerId() == 301u && top->getActionId() == 1234u &&
              top->getUniqueId() == 5678u && top->getText() == "quest bag",
          "container replacement must preserve attributes");
  const Item *lvl2 = top->getContainerItems()[0].get();
  const Item *lvl3 = lvl2->getContainerItems()[0].get();
  require(lvl2->getServerId() == 301u && lvl3->getServerId() == 301u &&
              lvl3->getContainerItems().size() == 2u &&
              lvl3->getContainerItems()[0]->getServerId() == 401u &&
              lvl3->getContainerItems()[0]->getCount() == 50u,
          "3-level container recursion and stackable count preservation failed");
  require(tile->getItemCount() == 4u && tile->getItem(3)->getServerId() == 212u,
          "Add inside container must add onto tile stack");
  require(tile->getItem(1)->getServerId() == 410u &&
              tile->getItem(1)->getCount() == MapEditor::Domain::LIQUID_NONE &&
              tile->getItem(2)->getServerId() == 201u &&
              tile->getItem(2)->getCount() == 1u,
          "subtype normalization failed");

  // Container -> non-container clears container_items.
  const ReplacePlan flat = planner.planAll({
      .map = &map,
      .item_store = &store,
      .request = {.groups = {RuleGroup{.sources = {301}, .targets = {{200, 100}}}},
                  .scope = ReplaceScope::AllMap,
                  .seed = 100},
  });
  require(ReplaceApplyService::apply({.map = &map, .item_store = &store, .history = &history},
                                     flat)
                  .status == ReplaceApplyStatus::Ok &&
              !tile->getItem(0)->isContainer(),
          "container -> non-container must clear container_items");
}

void testGroundStackMigrationSortingSelectionAndUndoRedo() {
  const ItemDefinitionStore store = makeTestStore();
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  SelectionService selection;
  HistoryManager history;

  const Position pos_a{15, 15, 7};
  Tile *tile_a = map.getOrCreateTile(pos_a);
  tile_a->setGround(makeItem(store, 100));
  tile_a->addItem(makeItem(store, 202));
  tile_a->addItem(makeItem(store, 200));
  selection.addEntity(SelectionEntry::forGround(pos_a, 100u));
  selection.addEntity(SelectionEntry::forItem(pos_a, 1u, 200u));

  const Position pos_b{16, 15, 7};
  Tile *tile_b = map.getOrCreateTile(pos_b);
  tile_b->addItem(makeItem(store, 201));
  selection.addEntity(SelectionEntry::forItem(pos_b, 0u, 201u));

  ReplacePlanService planner;
  const ReplacePlan plan = planner.planAll({
      .map = &map,
      .item_store = &store,
      .selection = &selection,
      .request = {.groups = {RuleGroup{.sources = {100}, .targets = {{201, 100}}},
                             RuleGroup{.sources = {200}, .targets = {{210, 100}}},
                             RuleGroup{.sources = {201}, .targets = {{101, 100}}}},
                  .scope = ReplaceScope::Selection,
                  .selection_mode = SelectionTargetMode::SelectedEntities,
                  .seed = 123},
  });

  const auto applied = ReplaceApplyService::apply(
      {.map = &map, .item_store = &store, .history = &history, .selection = &selection},
      plan);
  require(applied.status == ReplaceApplyStatus::Ok, "migration apply failed");
  require(!tile_a->hasGround() && tile_a->getItemCount() == 3u &&
              tile_a->getItem(0)->getServerId() == 210u &&
              !selection.isGroundSelected(pos_a) &&
              selection.isItemSelected(pos_a, 0),
          "tile A migration, tier resort, or selection reconciliation failed");

  bool found_migrated_201 = false;
  for (uint32_t i = 0; i < static_cast<uint32_t>(tile_a->getItemCount()); ++i) {
    if (tile_a->getItem(i)->getServerId() == 201u && selection.isItemSelected(pos_a, i)) {
      found_migrated_201 = true;
    }
  }
  require(found_migrated_201, "migrated ground 201 must stay selected in stack");
  require(tile_b->hasGround() && tile_b->getGround()->getServerId() == 101u &&
              tile_b->getItemCount() == 0u && selection.isGroundSelected(pos_b) &&
              !selection.isItemSelected(pos_b, 0),
          "tile B stack->ground promotion or selection reconciliation failed");

  require(!history.undo(&map, &store, &selection).empty(), "undo failed");
  require(tile_a->hasGround() && tile_a->getGround()->getServerId() == 100u &&
              tile_a->getItemCount() == 2u && tile_a->getItem(1)->getServerId() == 200u &&
              selection.isGroundSelected(pos_a) && selection.isItemSelected(pos_a, 1) &&
              !selection.isItemSelected(pos_a, 0),
          "undo must restore tile A and its selection");
  require(!tile_b->hasGround() && tile_b->getItemCount() == 1u &&
              tile_b->getItem(0)->getServerId() == 201u &&
              selection.isItemSelected(pos_b, 0) && !selection.isGroundSelected(pos_b),
          "undo must restore tile B and its selection");

  require(!history.redo(&map, &store, &selection).empty(), "redo failed");
  require(!tile_a->hasGround() && tile_a->getItem(0)->getServerId() == 210u &&
              selection.isItemSelected(pos_a, 0) && tile_b->hasGround() &&
              tile_b->getGround()->getServerId() == 101u &&
              selection.isGroundSelected(pos_b),
          "redo must restore migrated tiles and selection");
}

void testMultiStackToGroundPromotionAndUndoRedo() {
  const ItemDefinitionStore store = makeTestStore();
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  SelectionService selection;
  HistoryManager history;

  // Tile 1: two stack items (200 -> ground 101, 201 -> ground 102) + keeper (202).
  const Position pos1{20, 20, 7};
  Tile *t1 = map.getOrCreateTile(pos1);
  t1->addItem(makeItem(store, 200));
  t1->addItem(makeItem(store, 202));
  t1->addItem(makeItem(store, 201));
  selection.addEntity(SelectionEntry::forItem(pos1, 0u, 200u));
  selection.addEntity(SelectionEntry::forItem(pos1, 2u, 201u));

  // Tile 2: ground (100 -> bottom stack 210) AND two stack items (200 -> 101, 201 -> 102).
  const Position pos2{21, 20, 7};
  Tile *t2 = map.getOrCreateTile(pos2);
  t2->setGround(makeItem(store, 100));
  t2->addItem(makeItem(store, 200));
  t2->addItem(makeItem(store, 202));
  t2->addItem(makeItem(store, 201));

  ReplacePlanService planner;
  const ReplacePlan plan = planner.planAll({
      .map = &map,
      .item_store = &store,
      .request = {.groups = {RuleGroup{.sources = {100}, .targets = {{210, 100}}},
                             RuleGroup{.sources = {200}, .targets = {{101, 100}}},
                             RuleGroup{.sources = {201}, .targets = {{102, 100}}}},
                  .scope = ReplaceScope::AllMap,
                  .seed = 42},
  });

  const auto applied = ReplaceApplyService::apply(
      {.map = &map, .item_store = &store, .history = &history, .selection = &selection},
      plan);
  require(applied.status == ReplaceApplyStatus::Ok, "multi-promotion apply failed");

  // Tile 1: last promoted (102) becomes ground; zero ground-typed items remain in stack.
  require(t1->hasGround() && t1->getGround()->getServerId() == 102u &&
              t1->getItemCount() == 1u && t1->getItem(0)->getServerId() == 202u &&
              selection.isGroundSelected(pos1) && !selection.isItemSelected(pos1, 0),
          "tile 1 multi-stack promotion must remove all promoted items from stack");

  // Tile 2: ground migrated to stack (210 sorted before 202), last promoted (102) is ground.
  require(t2->hasGround() && t2->getGround()->getServerId() == 102u &&
              t2->getItemCount() == 2u && t2->getItem(0)->getServerId() == 210u &&
              t2->getItem(1)->getServerId() == 202u,
          "tile 2 simultaneous ground->stack + multi-stack->ground invariant failed");
  for (size_t i = 0; i < t2->getItemCount(); ++i) {
    const auto *it = t2->getItem(i);
    require(it && (!it->getType() || !it->getType()->isGround()),
            "no ground-typed item may remain inside Tile::items_");
  }

  require(!history.undo(&map, &store, &selection).empty(), "multi-promotion undo failed");
  require(!t1->hasGround() && t1->getItemCount() == 3u &&
              t1->getItem(0)->getServerId() == 200u &&
              t1->getItem(1)->getServerId() == 202u &&
              t1->getItem(2)->getServerId() == 201u &&
              !selection.isGroundSelected(pos1) &&
              selection.isItemSelected(pos1, 0) && selection.isItemSelected(pos1, 2),
          "multi-promotion undo must restore tile 1 stack & selection");
  require(t2->hasGround() && t2->getGround()->getServerId() == 100u &&
              t2->getItemCount() == 3u && t2->getItem(0)->getServerId() == 200u &&
              t2->getItem(1)->getServerId() == 202u &&
              t2->getItem(2)->getServerId() == 201u,
          "multi-promotion undo must restore tile 2 ground & stack");

  require(!history.redo(&map, &store, &selection).empty(), "multi-promotion redo failed");
  require(t1->hasGround() && t1->getGround()->getServerId() == 102u &&
              t1->getItemCount() == 1u && t1->getItem(0)->getServerId() == 202u &&
              selection.isGroundSelected(pos1) &&
              t2->hasGround() && t2->getGround()->getServerId() == 102u &&
              t2->getItemCount() == 2u && t2->getItem(0)->getServerId() == 210u &&
              t2->getItem(1)->getServerId() == 202u,
          "multi-promotion redo must restore promoted ground & stack invariants");
}

void testScopesCollectorAndP04PositionHashParity() {
  const ItemDefinitionStore store = makeTestStore();
  ChunkedMap map;
  map.createNew(256, 256, 1098);

  for (int32_t x = 10; x <= 20; ++x) {
    for (int32_t y = 10; y <= 20; ++y) {
      Tile *t = map.getOrCreateTile(Position{x, y, 7});
      t->setGround(makeItem(store, 100));
      t->addItem(makeItem(store, 200));
    }
  }
  for (int32_t x = 40; x <= 45; ++x) {
    Tile *t = map.getOrCreateTile(Position{x, 40, 7});
    t->setGround(makeItem(store, 100));
    auto bag = makeItem(store, 300);
    bag->addContainerItem(makeItem(store, 400));
    t->addItem(std::move(bag));
  }
  map.getOrCreateTile(Position{12, 12, 6})->setGround(makeItem(store, 103));

  const ViewportRegion vp{.floors = {
                              ViewportFloorSlice{.z = 7, .bounds = {10, 10, 20, 20}},
                              ViewportFloorSlice{.z = 6, .bounds = {10, 10, 20, 20}},
                          }};
  require(MapItemCollector::collectViewportScope(map, vp).item_ids ==
              std::vector<uint16_t>({100, 103, 200}),
          "collectViewportScope item_ids mismatch");

  SelectionService sel;
  sel.addEntity(SelectionEntry::forItem(Position{40, 40, 7}, 0u, 300u));
  require(MapItemCollector::collectSelectionScope(map, sel).item_ids ==
              std::vector<uint16_t>({300}),
          "collectSelectionScope must only return selected top-level entities");

  ReplacePlanService planner;
  const ReplacePlan sel_plan = planner.planAll({
      .map = &map,
      .item_store = &store,
      .selection = &sel,
      .request = {.groups = {RuleGroup{.sources = {100}, .targets = {{101, 100}}},
                             RuleGroup{.sources = {400}, .targets = {{401, 100}}}},
                  .scope = ReplaceScope::Selection,
                  .selection_mode = SelectionTargetMode::SelectedEntities,
                  .seed = 5},
  });
  require(sel_plan.tile_ops.size() == 1u && sel_plan.tile_ops[0].ops.size() == 1u &&
              sel_plan.tile_ops[0].ops[0].source_id == 400u,
          "SelectedEntities must recurse into selected container and skip unselected ground");

  // P04 Position-Hash Seed Parity: Viewport Preview vs AllMap Execute bit-identical!
  const std::vector<RuleGroup> p04_rules = {
      RuleGroup{.sources = {100}, .targets = {{101, 33}, {102, 34}, {103, 33}}},
      RuleGroup{.sources = {200}, .targets = {{201, 45}, {202, 25}}},
  };
  constexpr uint64_t kSeed = 0xDEADBEEF12345678ULL;

  const auto preview = planner.buildPreviewSnapshotWithPool({
      .map = &map,
      .item_store = &store,
      .seed = kSeed,
      .scope = ReplaceScope::AllMap,
      .active_viewport = vp,
      .groups = p04_rules,
  });
  require(preview.enabled && !preview.empty(), "P04 preview must be non-empty");

  const ReplacePlan full_plan = planner.planAll({
      .map = &map,
      .item_store = &store,
      .request = {.groups = p04_rules,
                  .scope = ReplaceScope::AllMap,
                  .seed = kSeed,
                  .use_position_hash_rng = true},
  });

  size_t visible_affected_tiles = 0u;
  for (const auto &te : full_plan.tile_ops) {
    if (te.pos.z == 7 && te.pos.x >= 10 && te.pos.x <= 20 && te.pos.y >= 10 &&
        te.pos.y <= 20 && !te.ops.empty()) {
      ++visible_affected_tiles;
    }
  }
  require(preview.tile_overrides != nullptr &&
              preview.total_affected_tiles == visible_affected_tiles,
          "P04 viewport preview affected tile count must match full-map visible tile count");

  auto orig_clone = map.clone();
  require(ReplaceApplyService::apply(
              {.map = &map, .item_store = &store}, full_plan)
                  .status == ReplaceApplyStatus::Ok,
          "P04 full-map apply failed");
  for (int32_t x = 10; x <= 20; ++x) {
    for (int32_t y = 10; y <= 20; ++y) {
      const Tile *ov = preview.tile_overrides->findOverrideTile(x, y, 7);
      const Tile *applied = map.getTile(Position{x, y, 7});
      const Tile *orig = orig_clone->getTile(Position{x, y, 7});
      if (ov != nullptr) {
        require(applied != nullptr && ov->hasSameState(applied),
                "P04 preview override tile must be bit-identical to full-map applied tile");
      } else {
        require(applied != nullptr && orig != nullptr && applied->hasSameState(orig),
                "P04 unaffected viewport tile must match unchanged original tile");
      }
    }
  }
}

void testP10PostBorderizeSingleUndoRedo() {
  const ItemDefinitionStore store = makeTestStore();
  BrushRegistry registry;

  auto grass = std::make_unique<GroundBrush>("grass", 100, registry);
  grass->setZOrder(10);
  grass->addGroundItem(100, 100);
  GroundBrush *grass_ptr = grass.get();
  registry.addBrush(std::move(grass));

  auto dirt = std::make_unique<GroundBrush>("dirt", 101, registry);
  dirt->setZOrder(20);
  dirt->addGroundItem(101, 100);
  BorderBlock b;
  b.setTemplateId(1);
  const std::array<EdgeType, 12> edges = {
      EdgeType::N,   EdgeType::E,   EdgeType::S,   EdgeType::W,
      EdgeType::CNW, EdgeType::CNE, EdgeType::CSW, EdgeType::CSE,
      EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
  for (size_t i = 0; i < edges.size(); ++i) {
    b.addItem(edges[i], static_cast<uint32_t>(500u + i), 100);
  }
  registry.registerBorderTemplate(1, b);
  dirt->addBorderRule(GroundBrush::BorderRule{.block = b, .outer = true});
  registry.addBrush(std::move(dirt));

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const auto grass_bid = registry.getBrushId(grass_ptr);
  for (int32_t x = 9; x <= 11; ++x) {
    for (int32_t y = 9; y <= 11; ++y) {
      Tile *t = map.getOrCreateTile(Position{x, y, 7});
      auto g = makeItem(store, 100);
      g->setOwnerBrushId(grass_bid);
      t->setGround(std::move(g));
    }
  }

  const Position center{10, 10, 7};
  const ViewportRegion center_vp{
      .floors = {ViewportFloorSlice{.z = 7, .bounds = {10, 10, 10, 10}}}};
  const ReplacePlanRequest req{
      .groups = {RuleGroup{.sources = {100}, .targets = {{101, 100}}}},
      .scope = ReplaceScope::Viewport,
      .viewport = center_vp,
      .seed = 77,
  };
  ReplacePlanService planner;

  // Limit skip guard (max_post_borderize_tiles = 0).
  {
    auto clone = map.clone();
    const auto sp = planner.planAll({.map = clone.get(), .item_store = &store, .request = req});
    const auto skipped = ReplaceApplyService::apply(
        {.map = clone.get(), .item_store = &store, .brush_registry = &registry,
         .options = ReplaceApplyOptions{.post_borderize = true, .max_post_borderize_tiles = 0}},
        sp);
    require(skipped.status == ReplaceApplyStatus::Ok &&
                !skipped.post_borderize_applied && skipped.post_borderize_skipped_limit,
            "exceeding max_post_borderize_tiles must set post_borderize_skipped_limit");
  }

  // Full P10 post_borderize inside ONE single HistoryManager operation.
  HistoryManager history;
  const ReplacePlan plan = planner.planAll({.map = &map, .item_store = &store, .request = req});
  const auto applied = ReplaceApplyService::apply(
      {.map = &map, .item_store = &store, .history = &history,
       .brush_registry = &registry, .options = ReplaceApplyOptions{.post_borderize = true}},
      plan);
  require(applied.status == ReplaceApplyStatus::Ok && applied.post_borderize_applied &&
              !applied.post_borderize_skipped_limit &&
              map.getTile(center)->getGround()->getServerId() == 101u &&
              history.canUndo(),
          "P10 post_borderize must apply in 1 history entry");

  auto countNeighborBorders = [&map]() {
    size_t n = 0;
    for (int32_t x = 9; x <= 11; ++x) {
      for (int32_t y = 9; y <= 11; ++y) {
        if (x == 10 && y == 10) continue;
        if (const Tile *nb = map.getTile(Position{x, y, 7}); nb && nb->getItemCount() > 0u) ++n;
      }
    }
    return n;
  };
  const size_t borders_after = countNeighborBorders();
  require(borders_after >= 4u && applied.mutated_positions.size() >= 5u,
          "post_borderize must place dirt borders onto surrounding grass tiles");

  require(!history.undo(&map, &store).empty() && !history.canUndo(),
          "single undo failed");
  require(map.getTile(center)->getGround()->getServerId() == 100u &&
              countNeighborBorders() == 0u,
          "single undo must restore grass and remove all generated borders");

  require(!history.redo(&map, &store).empty(), "single redo failed");
  require(map.getTile(center)->getGround()->getServerId() == 101u &&
              countNeighborBorders() == borders_after,
          "single redo must restore dirt and exact neighbor borders");
}

void testLivePreviewTileOverridesParityAndReadOnly() {
  const ItemDefinitionStore store = makeTestStore();
  ChunkedMap map;
  map.createNew(128, 128, 1098);
  const Position p_rep{10, 10, 7}, p_rem{11, 10, 7}, p_clean{12, 10, 7}, p_empty{13, 10, 7};
  Tile *t_rep = map.getOrCreateTile(p_rep);
  t_rep->setGround(makeItem(store, 100));
  t_rep->addItem(makeItem(store, 201));
  t_rep->addItem(makeItem(store, 200));
  Tile *t_rem = map.getOrCreateTile(p_rem);
  t_rem->setGround(makeItem(store, 102));
  t_rem->addItem(makeItem(store, 202));
  Tile *t_empty = map.getOrCreateTile(p_empty);
  t_empty->addItem(makeItem(store, 202));
  map.getOrCreateTile(p_clean)->setGround(makeItem(store, 103));
  map.getOrCreateTile(Position{70, 70, 7})->setGround(makeItem(store, 103));
  map.getOrCreateTile(Position{10, 10, 6})->setGround(makeItem(store, 103));

  const uint32_t rev_before = map.getRevision();
  const ViewportRegion vp{.floors = {{7, {0, 0, 96, 96}}, {6, {0, 0, 96, 96}}}};
  const std::vector<RuleGroup> rules = {
      {.sources = {100}, .targets = {{101, 100}}},
      {.sources = {200}, .targets = {{210, 100}}},
      {.sources = {201}, .targets = {{212, 100}}, .action = RuleAction::Add},
      {.sources = {202}, .remove = true},
  };
  ReplacePlanService planner;
  const auto snap = planner.buildPreviewSnapshotWithPool({
      .map = &map, .item_store = &store, .seed = 0x55AA1234ULL,
      .scope = ReplaceScope::Viewport, .active_viewport = vp, .groups = rules,
  });
  require(snap.enabled && snap.tile_overrides &&
              snap.tile_overrides->hasOverridesInChunk(0, 0, 7) &&
              !snap.tile_overrides->hasOverridesInChunk(2, 2, 7) &&
              !snap.tile_overrides->hasOverridesInChunk(0, 0, 6) &&
              snap.tile_overrides->findOverrideTile(12, 10, 7) == nullptr,
          "tile_overrides chunk filtering / unaffected tile lookup mismatch");
  const Tile *ov_rep = snap.tile_overrides->findOverrideTile(10, 10, 7);
  const Tile *ov_rem = snap.tile_overrides->findOverrideTile(11, 10, 7);
  const Tile *ov_empty = snap.tile_overrides->findOverrideTile(13, 10, 7);
  require(ov_rep && ov_rep->getGround() && ov_rep->getGround()->getServerId() == 101u &&
              ov_rep->getItemCount() == 3u && ov_rep->getItem(0)->getServerId() == 210u &&
              ov_rep->getItem(1)->getServerId() == 201u &&
              ov_rep->getItem(2)->getServerId() == 212u &&
              ov_rem && ov_rem->getGround() && ov_rem->getGround()->getServerId() == 102u &&
              ov_rem->getItemCount() == 0u && ov_empty && ov_empty->isEmpty(),
          "virtual override tiles must reflect Replace, AddToTile, and Remove");
  require(map.getRevision() == rev_before && t_rep->getGround()->getServerId() == 100u &&
              t_rep->getItemCount() == 2u && t_rep->getItem(0)->getServerId() == 201u &&
              t_rep->getItem(1)->getServerId() == 200u && t_rem->getItemCount() == 1u &&
              t_rem->getItem(0)->getServerId() == 202u && t_empty->getItemCount() == 1u,
          "buildPreviewSnapshotWithPool must NOT mutate ChunkedMap");

  const ReplacePlan plan = planner.planAll({
      .map = &map, .item_store = &store,
      .request = {.groups = rules, .scope = ReplaceScope::Viewport,
                  .viewport = vp, .seed = 0x55AA1234ULL, .use_position_hash_rng = true},
  });
  require(ReplaceApplyService::apply({.map = &map, .item_store = &store}, plan).status ==
                  ReplaceApplyStatus::Ok &&
              t_rep->hasSameState(ov_rep) && t_rem->hasSameState(ov_rem) &&
              t_empty->hasSameState(ov_empty),
          "Live Preview tile_overrides must be identical to ReplaceApplyService::apply");
}

} // namespace

TME_TEST_MAIN(ReplaceEngineTests) {
  try {
    testDeterminismSteppingCancelAndStaleGuard();
    testPrecedenceShadowingSinglePassAndThreePhase();
    testNestedContainersAttributesAndSubtypeNormalization();
    testGroundStackMigrationSortingSelectionAndUndoRedo();
    testMultiStackToGroundPromotionAndUndoRedo();
    testScopesCollectorAndP04PositionHashParity();
    testP10PostBorderizeSingleUndoRedo();
    testLivePreviewTileOverridesParityAndReadOnly();
    MapEditor::Tests::ReplaceEngineEdgeCases::runAll();
    std::cout << "ReplaceEngineTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "ReplaceEngineTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
