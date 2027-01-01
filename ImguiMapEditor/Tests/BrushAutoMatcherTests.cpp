/**
 * @file BrushAutoMatcherTests.cpp
 * @brief Headless unit tests for Services::Replace::BrushAutoMatcher
 *        (Base 4 brush families + P10 extended semantic auto-matcher).
 */

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/BrushAutoMatcher.h"
#include "Services/Replace/RuleModel.h"
#include "Tests/BrushAutoMatcherParityCases.h"
#include "Tests/TestEntry.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::Replace;
using namespace MapEditor::Services::Replace;

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

int32_t sumProbabilities(const std::vector<ReplacementTarget> &targets) {
  int32_t sum = 0;
  for (const auto &t : targets) {
    require(t.probability > 0, "Target probability must be positive");
    sum += t.probability;
  }
  return sum;
}

bool hasDiagKind(const std::vector<AutoMatchDiagnostic> &diags,
                 AutoMatchDiagnosticKind kind) {
  return std::ranges::any_of(diags, [kind](const AutoMatchDiagnostic &d) {
    return d.kind == kind;
  });
}

template <typename BrushT, typename... Args>
BrushT &addOwnedBrush(BrushRegistry &reg, Args &&...args) {
  auto ptr = std::make_unique<BrushT>(std::forward<Args>(args)...);
  BrushT &ref = *ptr;
  reg.addBrush(std::move(ptr));
  return ref;
}

ItemType makeItemType(uint16_t server_id, ItemGroup group) {
  ItemType def;
  def.server_id = server_id;
  def.client_id = server_id;
  def.group = group;
  return def;
}

RuleModel makeUnmatchedModel(std::initializer_list<uint16_t> source_ids) {
  RuleModel model;
  std::vector<RuleGroup> rules;
  rules.reserve(source_ids.size());
  for (const uint16_t id : source_ids) rules.push_back(RuleGroup{.sources = {id}});
  model.setRules(std::move(rules));
  return model;
}

RuleModel makeRangeModel(uint16_t start, size_t count,
                         std::initializer_list<uint16_t> extra = {}) {
  RuleModel model;
  std::vector<RuleGroup> rules;
  rules.reserve(count + extra.size());
  for (size_t i = 0; i < count; ++i) {
    rules.push_back(RuleGroup{.sources = {static_cast<uint16_t>(start + i)}});
  }
  for (const uint16_t id : extra) rules.push_back(RuleGroup{.sources = {id}});
  model.setRules(std::move(rules));
  return model;
}

bool hasSingleTarget(const RuleModel &m, size_t row, uint16_t id) {
  const auto *r = m.getRule(row);
  return r && r->targets.size() == 1 && r->targets[0].id == id;
}

bool hasDiagAt(const AutoMatchReport &rep, AutoMatchDiagnosticKind kind,
               size_t row, uint16_t src) {
  return hasDiagKind(rep.diagnostics, kind) &&
         rep.diagnostics.front().row_index == row &&
         rep.diagnostics.front().source_id == src;
}

void verifySingleUndoRevertsAll(RuleModel &model, size_t expected_rows) {
  require(model.canUndo() && model.undo() && !model.canUndo(),
          "Batch auto-match must revert atomically in one undo step");
  for (size_t r = 0; r < expected_rows; ++r) {
    require(model.getRule(r)->targets.empty(),
            "Undo must clear targets on every matched row");
  }
}

// ---------------------------------------------------------------------------
// 1. normalizeWeightsToPercent (Hamilton rounding, dedup, zero-weight safety)
// ---------------------------------------------------------------------------

void testNormalizeWeights() {
  require(BrushAutoMatcher::normalizeWeightsToPercent({}).empty(),
          "Empty weights must return empty");

  const std::vector<std::pair<uint16_t, uint32_t>> zero_only = {{0, 10}};
  require(BrushAutoMatcher::normalizeWeightsToPercent(zero_only).empty(),
          "Zero item_id must be ignored");

  const std::vector<std::pair<uint16_t, uint32_t>> single_zero = {{100, 0}};
  const auto single_res =
      BrushAutoMatcher::normalizeWeightsToPercent(single_zero);
  require(single_res.size() == 1 && single_res[0].id == 100 &&
              single_res[0].probability == 100,
          "Single item must receive 100% even with weight 0");

  // Deduplication preserves first-seen order and sums weights.
  const std::vector<std::pair<uint16_t, uint32_t>> dupes = {
      {10, 1}, {20, 4}, {10, 3}};
  const auto dup_res = BrushAutoMatcher::normalizeWeightsToPercent(dupes);
  require(dup_res.size() == 2 && dup_res[0].id == 10 &&
              dup_res[0].probability == 50 && dup_res[1].id == 20 &&
              dup_res[1].probability == 50,
          "Duplicate IDs must merge weights in first-seen order");

  // Hamilton largest remainder: 1:2:3 -> 16.67 / 33.33 / 50.00 -> 17/33/50.
  const std::vector<std::pair<uint16_t, uint32_t>> ratio = {
      {1, 1}, {2, 2}, {3, 3}};
  const auto ratio_res = BrushAutoMatcher::normalizeWeightsToPercent(ratio);
  require(ratio_res.size() == 3 && ratio_res[0].probability == 17 &&
              ratio_res[1].probability == 33 && ratio_res[2].probability == 50,
          "Hamilton rounding 1:2:3 must yield 17/33/50");

  // Zero-weight item must NEVER absorb rounding remainder when positive weights exist.
  const std::vector<std::pair<uint16_t, uint32_t>> with_zero = {
      {11, 1}, {12, 1}, {13, 1}, {14, 0}};
  const auto wz_res = BrushAutoMatcher::normalizeWeightsToPercent(with_zero);
  require(wz_res.size() == 3 && sumProbabilities(wz_res) == 100,
          "0-weight item must be excluded and positive items must sum to 100");
  require(wz_res[0].probability == 34 && wz_res[1].probability == 33 &&
              wz_res[2].probability == 33,
          "Positive items 1:1:1 must distribute as 34/33/33");

  // All-zero weights split equally via Hamilton.
  const std::vector<std::pair<uint16_t, uint32_t>> all_zero = {
      {21, 0}, {22, 0}, {23, 0}};
  const auto az_res = BrushAutoMatcher::normalizeWeightsToPercent(all_zero);
  require(az_res.size() == 3 && sumProbabilities(az_res) == 100 &&
              az_res[0].probability == 34 && az_res[1].probability == 33 &&
              az_res[2].probability == 33,
          "All-zero weights must split equally via Hamilton");

  // Over 100 equal items must still sum strictly to 100.
  std::vector<std::pair<uint16_t, uint32_t>> many;
  for (uint16_t id = 1; id <= 120; ++id) many.emplace_back(id, 0u);
  const auto many_res = BrushAutoMatcher::normalizeWeightsToPercent(many);
  require(many_res.size() == 100 && sumProbabilities(many_res) == 100,
          "Over 100 items must cap total probability at exactly 100");
}

// ---------------------------------------------------------------------------
// 2. WallBrush + WallDecorationBrush isolation + Doors + Redirects
// ---------------------------------------------------------------------------

void testWallAndDecorationBrushes() {
  BrushRegistry reg;
  auto &src_wall = addOwnedBrush<WallBrush>(reg, "stone wall", 1001, reg);
  auto &src_redir = addOwnedBrush<WallBrush>(reg, "stone wall ext", 1050, reg);
  auto &dst_wall = addOwnedBrush<WallBrush>(reg, "brick wall", 2001, reg);
  auto &src_deco =
      addOwnedBrush<WallDecorationBrush>(reg, "vine deco", 3001, reg);
  auto &dst_deco =
      addOwnedBrush<WallDecorationBrush>(reg, "moss deco", 4001, reg);

  // All alignments on source and target walls.
  for (size_t a = 0; a < WallBrush::kWallAlignCount; ++a) {
    const auto align = static_cast<WallAlign>(a);
    src_wall.addWallItem(align, static_cast<uint16_t>(1001 + a), 10);
    dst_wall.addWallItem(align, static_cast<uint16_t>(2001 + a), 10);
  }
  // Extra weighted variants + chance=0 item on target Horizontal.
  dst_wall.addWallItem(WallAlign::Horizontal, 2090, 30);
  dst_wall.addWallItem(WallAlign::Horizontal, 2091, 0);

  // Redirect chain on source wall.
  src_wall.addRedirectName("stone wall ext");
  src_redir.addWallItem(WallAlign::Corner, 1055, 10);

  // Doors with open/locked combinations on Horizontal.
  src_wall.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Normal, WallAlign::Horizontal, {1101}, false, false});
  src_wall.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Normal, WallAlign::Horizontal, {1102}, false, true});
  src_wall.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Normal, WallAlign::Horizontal, {1103}, true, false});
  src_wall.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Quest, WallAlign::Horizontal, {1104}, false, false});

  dst_wall.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Normal, WallAlign::Horizontal, {2101}, false, false});
  dst_wall.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Normal, WallAlign::Horizontal, {2102}, false, true});
  dst_wall.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Normal, WallAlign::Horizontal, {2103}, true, false});

  // WallDecoration items.
  src_deco.addWallItem(WallAlign::Horizontal, 3001, 10);
  src_deco.addWallItem(WallAlign::Vertical, 3002, 10);
  dst_deco.addWallItem(WallAlign::Horizontal, 4001, 10);
  dst_deco.addWallItem(WallAlign::Vertical, 4002, 10);

  const BrushAutoMatchContext ctx{.item_store = nullptr, .brush_registry = &reg};

  // Batch auto-match: all WallAligns + redirect + normal doors + fallback quest door + incompatible deco.
  const size_t kAlignCount = WallBrush::kWallAlignCount;
  RuleModel wall_model =
      makeRangeModel(1001, kAlignCount, {1055, 1101, 1102, 1103, 1104, 3001});
  const AutoMatchReport wall_rep = BrushAutoMatcher::autoMatchUnmatchedRules(
      wall_model, dst_wall, ctx, AutoMatchOptions{.strict_door_matching = false});
  require(wall_rep.unmatched_rules_considered == kAlignCount + 6 &&
              wall_rep.matched_rules == kAlignCount + 5 &&
              wall_rep.skipped_incompatible == 1 && wall_rep.diagnostics.empty(),
          "Wall batch auto-match counts or diagnostics mismatch");

  for (size_t a = 0; a < kAlignCount; ++a) {
    const auto &res = wall_model.getRule(a)->targets;
    require(!res.empty() && sumProbabilities(res) == 100,
            "Every WallAlign must match and sum to 100");
    if (static_cast<WallAlign>(a) == WallAlign::Horizontal) {
      require(res.size() == 2 && res[0].id == 2007 && res[0].probability == 25 &&
                  res[1].id == 2090 && res[1].probability == 75,
              "Horizontal wall weights (10,30,0) must yield 25/75 excluding 0-weight");
    } else {
      require(hasSingleTarget(wall_model, a, static_cast<uint16_t>(2001 + a)),
              "Wall alignment matched wrong target ID");
    }
  }
  require(hasSingleTarget(wall_model, kAlignCount,
                          static_cast<uint16_t>(2001 + static_cast<size_t>(WallAlign::Corner))),
          "Redirect wall item must resolve alignment cleanly");
  require(hasSingleTarget(wall_model, kAlignCount + 1, 2101) &&
              hasSingleTarget(wall_model, kAlignCount + 2, 2102) &&
              hasSingleTarget(wall_model, kAlignCount + 3, 2103),
          "Door exact (isOpen, isLocked) tie-break failed");
  const auto &fallback_res = wall_model.getRule(kAlignCount + 4)->targets;
  require(fallback_res.size() == 2 && fallback_res[0].id == 2007 &&
              sumProbabilities(fallback_res) == 100 &&
              wall_model.getRule(kAlignCount + 5)->targets.empty(),
          "Non-strict missing door fallback or deco isolation failed");
  verifySingleUndoRevertsAll(wall_model, kAlignCount + 6);

  // Strict missing DoorType (Quest) at row 3: skips matched rows, no undo, emits MissingDoorType.
  RuleModel strict_model;
  strict_model.setRules({
      RuleGroup{.sources = {1001}, .targets = {{2001, 100}}},
      RuleGroup{.sources = {1002}, .targets = {{2002, 100}}},
      RuleGroup{.sources = {1003}, .targets = {{2003, 100}}},
      RuleGroup{.sources = {1104}},
  });
  const AutoMatchReport strict_rep = BrushAutoMatcher::autoMatchUnmatchedRules(
      strict_model, dst_wall, ctx, AutoMatchOptions{.strict_door_matching = true});
  require(strict_rep.unmatched_rules_considered == 1 && strict_rep.matched_rules == 0 &&
              strict_rep.skipped_incompatible == 1 && !strict_model.canUndo() &&
              strict_model.getRule(3)->targets.empty() &&
              hasDiagAt(strict_rep, AutoMatchDiagnosticKind::MissingDoorType, 3, 1104),
          "Strict missing door must stay unmatched and emit MissingDoorType at row 3");

  // Strict WallBrush vs WallDecorationBrush isolation (D10).
  RuleModel deco_model = makeUnmatchedModel({1007, 3001});
  const AutoMatchReport deco_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(deco_model, dst_deco, ctx);
  require(deco_rep.matched_rules == 1 && deco_rep.skipped_incompatible == 1 &&
              deco_model.getRule(0)->targets.empty() &&
              hasSingleTarget(deco_model, 1, 4001) &&
              deco_model.getRule(1)->targets[0].probability == 100,
          "WallDecorationBrush must isolate WallBrush items and match compatible deco");
  verifySingleUndoRevertsAll(deco_model, 2);
}

// ---------------------------------------------------------------------------
// 3. CarpetBrush (D1 / Q1 regression) & TableBrush
// ---------------------------------------------------------------------------

void testCarpetAndTableBrushes() {
  BrushRegistry reg;
  auto &src_carpet = addOwnedBrush<CarpetBrush>(reg, "red carpet", 5001, reg);
  auto &dst_carpet = addOwnedBrush<CarpetBrush>(reg, "blue carpet", 5101, reg);
  for (size_t e = 1; e < CarpetBrush::kEdgeTypeCount; ++e) {
    const auto edge = static_cast<EdgeType>(e);
    src_carpet.addAlignedItem(edge, static_cast<uint16_t>(5000 + e), 10);
    dst_carpet.addAlignedItem(edge, static_cast<uint16_t>(5100 + e), 10);
  }
  dst_carpet.addAlignedItem(EdgeType::Center, 5199, 20);

  auto &src_table = addOwnedBrush<TableBrush>(reg, "oak table", 6000, reg);
  auto &dst_table = addOwnedBrush<TableBrush>(reg, "stone table", 6100, reg);
  for (size_t a = 0; a < TableBrush::kTableAlignCount; ++a) {
    const auto align = static_cast<TableAlign>(a);
    src_table.addAlignedItem(align, static_cast<uint16_t>(6000 + a), 10);
    dst_table.addAlignedItem(align, static_cast<uint16_t>(6100 + a), 10);
  }
  dst_table.addAlignedItem(TableAlign::Alone, 6199, 10);

  const BrushAutoMatchContext ctx{.item_store = nullptr, .brush_registry = &reg};

  RuleModel carpet_model =
      makeRangeModel(5001, CarpetBrush::kEdgeTypeCount - 1, {6000});
  const AutoMatchReport carpet_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(carpet_model, dst_carpet, ctx);
  require(carpet_rep.matched_rules == CarpetBrush::kEdgeTypeCount - 1 &&
              carpet_rep.skipped_incompatible == 1 && carpet_rep.diagnostics.empty(),
          "Carpet batch auto-match counts mismatch");
  for (size_t e = 1; e < CarpetBrush::kEdgeTypeCount; ++e) {
    const auto &res = carpet_model.getRule(e - 1)->targets;
    require(!res.empty() && sumProbabilities(res) == 100,
            "CarpetBrush Q1 regression: every edge must match");
    if (static_cast<EdgeType>(e) == EdgeType::Center) {
      require(res.size() == 2 && res[0].id == 5113 && res[0].probability == 33 &&
                  res[1].id == 5199 && res[1].probability == 67,
              "Carpet Center weighted variants (10,20) must normalize to 33/67");
    } else {
      require(hasSingleTarget(carpet_model, e - 1, static_cast<uint16_t>(5100 + e)),
              "Carpet edge matched wrong target ID");
    }
  }
  require(carpet_model.getRule(CarpetBrush::kEdgeTypeCount - 1)->targets.empty(),
          "Table item must not match CarpetBrush");
  verifySingleUndoRevertsAll(carpet_model, CarpetBrush::kEdgeTypeCount);

  RuleModel table_model =
      makeRangeModel(6000, TableBrush::kTableAlignCount, {5001});
  const AutoMatchReport table_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(table_model, dst_table, ctx);
  require(table_rep.matched_rules == TableBrush::kTableAlignCount &&
              table_rep.skipped_incompatible == 1 && table_rep.diagnostics.empty(),
          "Table batch auto-match counts mismatch");
  for (size_t a = 0; a < TableBrush::kTableAlignCount; ++a) {
    const auto &res = table_model.getRule(a)->targets;
    require(!res.empty() && sumProbabilities(res) == 100,
            "Every TableAlign must match");
    if (static_cast<TableAlign>(a) == TableAlign::Alone) {
      require(res.size() == 2 && res[0].probability == 50 &&
                  res[1].probability == 50,
              "Table Alone equal variants must yield 50/50");
    } else {
      require(hasSingleTarget(table_model, a, static_cast<uint16_t>(6100 + a)),
              "Table alignment matched wrong target ID");
    }
  }
  require(table_model.getRule(TableBrush::kTableAlignCount)->targets.empty(),
          "Carpet item must not match TableBrush");
  verifySingleUndoRevertsAll(table_model, TableBrush::kTableAlignCount + 1);
}

// ---------------------------------------------------------------------------
// 4. GroundBrush (base ground, overlay border Q2, ground_equivalent, polarity,
//    optional border, and strict no-fallthrough when edge missing)
// ---------------------------------------------------------------------------

void testGroundBrush() {
  BrushRegistry reg;
  ItemDefinitionStore store;
  store.setItems({
      makeItemType(7001, ItemGroup::Ground), // grass base
      makeItemType(7002, ItemGroup::None),   // non-ground overlay border N (inner)
      makeItemType(7003, ItemGroup::None),   // non-ground overlay border N (outer)
      makeItemType(7004, ItemGroup::Ground), // ground_equivalent border E
      makeItemType(7005, ItemGroup::None),   // optional border N
      makeItemType(7006, ItemGroup::None),   // border S missing in target
      makeItemType(7099, ItemGroup::Ground), // raw ground not in any GroundBrush
      makeItemType(7999, ItemGroup::Weapon), // non-ground weapon
  });

  auto &src_ground = addOwnedBrush<GroundBrush>(reg, "grass", 7001, reg);
  src_ground.addGroundItem(7001, 10);

  BorderBlock src_inner;
  src_inner.addItem(EdgeType::N, 7002, 10);
  src_inner.addItem(EdgeType::S, 7006, 10);
  src_ground.addBorderRule(GroundBrush::BorderRule{.block = src_inner, .outer = false});

  BorderBlock src_outer;
  src_outer.addItem(EdgeType::N, 7003, 10);
  src_outer.setGroundEquivalent(7001);
  src_outer.addItem(EdgeType::E, 7004, 10);
  src_ground.addBorderRule(GroundBrush::BorderRule{.block = src_outer, .outer = true});

  BorderBlock src_opt;
  src_opt.addItem(EdgeType::N, 7005, 10);
  src_ground.setOptionalBorder(src_opt, false);

  auto &dst_ground = addOwnedBrush<GroundBrush>(reg, "sand", 7101, reg);
  dst_ground.addGroundItem(7101, 70);
  dst_ground.addGroundItem(7102, 30);

  BorderBlock dst_inner;
  dst_inner.addItem(EdgeType::N, 7110, 10);
  dst_inner.addItem(EdgeType::E, 7111, 10); // fallback when outer lacks E
  dst_ground.addBorderRule(GroundBrush::BorderRule{.block = dst_inner, .outer = false});

  BorderBlock dst_outer;
  dst_outer.addItem(EdgeType::N, 7120, 10);
  dst_ground.addBorderRule(GroundBrush::BorderRule{.block = dst_outer, .outer = true});

  BorderBlock dst_opt;
  dst_opt.addItem(EdgeType::N, 7130, 10);
  dst_ground.setOptionalBorder(dst_opt, false);

  const BrushAutoMatchContext ctx{.item_store = &store, .brush_registry = &reg};

  RuleModel model = makeUnmatchedModel(
      {7001, 7099, 7999, 7002, 7003, 7004, 7005, 7006});
  const AutoMatchReport rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(model, dst_ground, ctx);
  require(rep.unmatched_rules_considered == 8 && rep.matched_rules == 6 &&
              rep.skipped_incompatible == 2,
          "Ground batch auto-match counts mismatch");

  const auto &base_res = model.getRule(0)->targets;
  require(base_res.size() == 2 && base_res[0].id == 7101 &&
              base_res[0].probability == 70 && base_res[1].id == 7102 &&
              base_res[1].probability == 30,
          "Base ground must normalize to target ground weights 70/30");
  require(model.getRule(1)->targets == base_res &&
              model.getRule(2)->targets.empty() &&
              hasSingleTarget(model, 3, 7110) && hasSingleTarget(model, 4, 7120) &&
              hasSingleTarget(model, 5, 7111) && hasSingleTarget(model, 6, 7130),
          "Raw ground, weapon isolation, or overlay/optional border match failed");
  require(model.getRule(7)->targets.empty() && rep.diagnostics.size() == 1 &&
              hasDiagAt(rep, AutoMatchDiagnosticKind::MissingBorderEdge, 7, 7006),
          "Missing border edge must stay unmatched + emit MissingBorderEdge at row 7");
  verifySingleUndoRevertsAll(model, 8);
}

// ---------------------------------------------------------------------------
// 5. P10 Extended Families: DoorBrush, DoodadBrush, BorderBrush, OptionalBorderBrush
// ---------------------------------------------------------------------------

void testExtendedFamilies() {
  BrushRegistry reg;
  const BrushAutoMatchContext ctx{.item_store = nullptr, .brush_registry = &reg};

  // --- DoorBrush: in-place conversion on SAME WallBrush ---
  auto &wall_a = addOwnedBrush<WallBrush>(reg, "wall a", 8001, reg);
  wall_a.addWallItem(WallAlign::Horizontal, 8001, 10);
  wall_a.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Normal, WallAlign::Horizontal, {8010}, false, false});
  wall_a.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Quest, WallAlign::Horizontal, {8011}, false, false});
  wall_a.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Quest, WallAlign::Horizontal, {8012}, true, false});
  wall_a.addDoorItem(
      WallAlign::Vertical,
      DoorNode{DoorType::Normal, WallAlign::Vertical, {8020}, false, false});
  wall_a.addDoorItem(
      WallAlign::Vertical,
      DoorNode{DoorType::Quest, WallAlign::Vertical, {8021}, false, false});

  auto &wall_b = addOwnedBrush<WallBrush>(reg, "wall b", 8101, reg);
  wall_b.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Normal, WallAlign::Horizontal, {8110}, false, false});
  wall_b.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Quest, WallAlign::Horizontal, {8111}, false, false});

  auto &quest_closed =
      addOwnedBrush<DoorBrush>(reg, "quest closed", 8011, DoorType::Quest, reg);
  quest_closed.setOpen(false);
  auto &quest_open =
      addOwnedBrush<DoorBrush>(reg, "quest open", 8012, DoorType::Quest, reg);
  quest_open.setOpen(true);
  auto &magic_door =
      addOwnedBrush<DoorBrush>(reg, "magic door", 0, DoorType::Magic, reg);

  RuleModel door_model = makeUnmatchedModel({8010, 8020, 8110, 8001});
  const AutoMatchReport door_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(door_model, quest_closed, ctx);
  require(door_rep.matched_rules == 3 && door_rep.skipped_incompatible == 1 &&
              hasSingleTarget(door_model, 0, 8011) &&
              hasSingleTarget(door_model, 1, 8021) &&
              hasSingleTarget(door_model, 2, 8111) &&
              door_model.getRule(3)->targets.empty(),
          "DoorBrush batch must preserve wall/orientation and skip solid wall piece");
  verifySingleUndoRevertsAll(door_model, 4);

  RuleModel open_model = makeUnmatchedModel({8010});
  require(BrushAutoMatcher::autoMatchUnmatchedRules(open_model, quest_open, ctx)
                  .matched_rules == 1 &&
              hasSingleTarget(open_model, 0, 8012),
          "DoorBrush(open=true) must prefer open Quest door in wall A");

  RuleModel magic_model;
  magic_model.setRules({{.sources = {8001}, .targets = {{8001, 100}}}, {.sources = {8010}}});
  const AutoMatchReport magic_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(magic_model, magic_door, ctx);
  require(magic_rep.matched_rules == 0 && magic_rep.skipped_incompatible == 1 &&
              !magic_model.canUndo() &&
              hasDiagAt(magic_rep, AutoMatchDiagnosticKind::MissingDoorType, 1, 8010),
          "Missing door type on source wall must emit MissingDoorType at row 1");

  // Extended disabled -> UnsupportedBrushType without mutating model.
  RuleModel disabled_model = makeUnmatchedModel({8010, 8020});
  const AutoMatchReport dis_rep = BrushAutoMatcher::autoMatchUnmatchedRules(
      disabled_model, quest_closed, ctx,
      AutoMatchOptions{.enable_extended_brushes = false});
  require(dis_rep.unmatched_rules_considered == 2 && dis_rep.matched_rules == 0 &&
              dis_rep.skipped_incompatible == 2 && !disabled_model.canUndo() &&
              hasDiagKind(dis_rep.diagnostics, AutoMatchDiagnosticKind::UnsupportedBrushType),
          "Disabling extended brushes must reject DoorBrush with UnsupportedBrushType");

  // --- DoodadBrush: singles vs composite skip ---
  auto &src_doodad = addOwnedBrush<DoodadBrush>(reg, "rocks", 8501, reg, true);
  DoodadAlternative src_alt;
  src_alt.addSingleItem(SingleItem{.itemId = 8501, .chance = 10});
  CompositeItem comp;
  comp.chance = 10;
  comp.tiles.push_back({0, 0, 0, {SingleItem{.itemId = 8510, .chance = 10}}});
  comp.tiles.push_back({1, 0, 0, {SingleItem{.itemId = 8511, .chance = 10}}});
  src_alt.addComposite(std::move(comp));
  src_doodad.addAlternative(std::move(src_alt));

  auto &dst_doodad = addOwnedBrush<DoodadBrush>(reg, "flowers", 8601, reg, true);
  DoodadAlternative dst_alt1;
  dst_alt1.addSingleItem(SingleItem{.itemId = 8601, .chance = 1});
  dst_alt1.addSingleItem(SingleItem{.itemId = 8602, .chance = 3});
  dst_doodad.addAlternative(std::move(dst_alt1));
  DoodadAlternative dst_alt2;
  dst_alt2.addSingleItem(SingleItem{.itemId = 8603, .chance = 4});
  dst_doodad.addAlternative(std::move(dst_alt2));

  RuleModel doodad_model = makeUnmatchedModel({8501, 8510});
  const AutoMatchReport doodad_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(doodad_model, dst_doodad, ctx);
  const auto &doodad_res = doodad_model.getRule(0)->targets;
  require(doodad_rep.matched_rules == 1 && doodad_rep.skipped_incompatible == 1 &&
              doodad_res.size() == 3 && sumProbabilities(doodad_res) == 100 &&
              doodad_res[0].id == 8601 && doodad_res[0].probability == 13 &&
              doodad_res[1].id == 8602 && doodad_res[1].probability == 37 &&
              doodad_res[2].id == 8603 && doodad_res[2].probability == 50 &&
              doodad_model.getRule(1)->targets.empty() &&
              hasDiagAt(doodad_rep, AutoMatchDiagnosticKind::SkippedCompositeDoodad, 1, 8510),
          "DoodadBrush batch must normalize singles (13/37/50) and skip composite with diagnostic");
  verifySingleUndoRevertsAll(doodad_model, 2);

  // --- Standalone BorderBrush & OptionalBorderBrush ---
  BorderBlock b_src;
  b_src.addItem(EdgeType::N, 9001, 10);
  b_src.addItem(EdgeType::W, 9002, 10);
  reg.registerBorderTemplate(101, b_src);

  BorderBlock b_dst;
  b_dst.addItem(EdgeType::N, 9101, 1);
  b_dst.addItem(EdgeType::N, 9102, 1);
  reg.registerBorderTemplate(102, b_dst);
  const BorderBrush *dst_border = reg.getBorderBrush(102);
  require(dst_border != nullptr, "Target BorderBrush must exist");

  RuleModel border_model = makeUnmatchedModel({9001, 9002});
  const AutoMatchReport border_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(border_model, *dst_border, ctx);
  const auto &border_n = border_model.getRule(0)->targets;
  require(border_rep.matched_rules == 1 && border_rep.skipped_incompatible == 1 &&
              border_n.size() == 2 && border_n[0].id == 9101 &&
              border_n[0].probability == 50 && border_n[1].id == 9102 &&
              border_n[1].probability == 50 &&
              border_model.getRule(1)->targets.empty() &&
              hasDiagAt(border_rep, AutoMatchDiagnosticKind::MissingBorderEdge, 1, 9002),
          "Standalone BorderBrush batch must match N (50/50) and emit MissingBorderEdge for W");
  verifySingleUndoRevertsAll(border_model, 2);

  BorderBlock b_opt;
  b_opt.setOptional(true);
  b_opt.addItem(EdgeType::N, 9201, 10);
  reg.registerBorderTemplate(103, b_opt);
  OptionalBorderBrush opt_brush;
  opt_brush.setBrushRegistry(&reg);
  RuleModel opt_model = makeUnmatchedModel({9001});
  require(BrushAutoMatcher::autoMatchUnmatchedRules(opt_model, opt_brush, ctx)
                  .matched_rules == 1 &&
              hasSingleTarget(opt_model, 0, 9201),
          "OptionalBorderBrush must match optional border template for edge N");
}

// ---------------------------------------------------------------------------
// 6. autoMatchUnmatchedRules (N:1 MixedSourceRoles, single Undo, skipped rules)
//    & extractBrushWeightsForTargets (P02 [From Brush])
// ---------------------------------------------------------------------------

void testBatchAutoMatchAndExtractWeights() {
  BrushRegistry reg;
  auto &src_wall = addOwnedBrush<WallBrush>(reg, "src wall", 100, reg);
  auto &dst_wall = addOwnedBrush<WallBrush>(reg, "dst wall", 200, reg);
  src_wall.addWallItem(WallAlign::Horizontal, 101, 10);
  src_wall.addWallItem(WallAlign::Horizontal, 102, 10);
  src_wall.addWallItem(WallAlign::Vertical, 103, 10);
  dst_wall.addWallItem(WallAlign::Horizontal, 201, 70);
  dst_wall.addWallItem(WallAlign::Horizontal, 202, 30);
  dst_wall.addWallItem(WallAlign::Vertical, 203, 10);

  auto &ground = addOwnedBrush<GroundBrush>(reg, "meadow", 301, reg);
  ground.addGroundItem(301, 10);
  ground.addGroundItem(302, 20);
  ground.addGroundItem(303, 70);

  const BrushAutoMatchContext ctx{.item_store = nullptr, .brush_registry = &reg};

  RuleModel model;
  model.setRules({
      // Row 0: coherent N:1 (both Horizontal walls) -> match, NO MixedSourceRoles
      RuleGroup{.sources = {101, 102}, .targets = {}, .action = RuleAction::Add},
      // Row 1: mixed N:1 (Horizontal + Vertical) -> MixedSourceRoles, matched via 101
      RuleGroup{.sources = {101, 103}, .targets = {}, .action = RuleAction::Replace},
      // Row 2: already matched -> untouched
      RuleGroup{.sources = {103}, .targets = {{999, 100}}, .action = RuleAction::Replace},
      // Row 3: remove rule -> untouched
      RuleGroup{.sources = {103}, .targets = {}, .action = RuleAction::Replace, .remove = true},
      // Row 4: incompatible source (ground) -> skipped
      RuleGroup{.sources = {301}, .targets = {}, .action = RuleAction::Replace},
  });
  const uint64_t rev_before = model.getRevision();
  require(!model.canUndo(), "Fresh setRules must have empty undo stack");

  const AutoMatchReport report =
      BrushAutoMatcher::autoMatchUnmatchedRules(model, dst_wall, ctx);
  require(report.unmatched_rules_considered == 3 && report.matched_rules == 2 &&
              report.skipped_incompatible == 1 && model.getRevision() == rev_before + 1,
          "AutoMatchReport counts or revision bump mismatch");

  // Row 0 matched with action reset to Replace; Row 1 warns MixedSourceRoles & matches via 101.
  const auto *r0 = model.getRule(0);
  const auto *r1 = model.getRule(1);
  require(r0 && r0->action == RuleAction::Replace && r0->targets.size() == 2 &&
              r0->targets[0].id == 201 && r0->targets[0].probability == 70 &&
              r0->targets[1].id == 202 && r0->targets[1].probability == 30 &&
              r1 && r1->targets == r0->targets && report.diagnostics.size() == 1 &&
              hasDiagAt(report, AutoMatchDiagnosticKind::MixedSourceRoles, 1, 103),
          "Row 0/1 targets, action reset, or MixedSourceRoles diagnostic mismatch");

  // Rows 2, 3, 4 untouched; single Undo reverts BOTH matched rows and Redo restores them.
  require(hasSingleTarget(model, 2, 999) && model.getRule(3)->remove &&
              model.getRule(3)->targets.empty() && model.getRule(4)->targets.empty(),
          "Matched/remove/incompatible rows must remain untouched");
  require(model.canUndo() && model.undo() && !model.canUndo() &&
              model.getRule(0)->targets.empty() && model.getRule(1)->targets.empty() &&
              model.redo() && model.getRule(0)->targets.size() == 2 &&
              model.getRule(1)->targets.size() == 2,
          "Single Undo/Redo must atomically revert and restore all matched rules");

  // Second run with nothing left matching must NOT push another undo snapshot.
  const uint64_t rev_after = model.getRevision();
  const AutoMatchReport noop =
      BrushAutoMatcher::autoMatchUnmatchedRules(model, dst_wall, ctx);
  require(noop.matched_rules == 0 && noop.unmatched_rules_considered == 1 &&
              noop.skipped_incompatible == 1 && model.getRevision() == rev_after,
          "No-match run must not mutate model or bump revision");

  // extractBrushWeightsForTargets (P02 [From Brush]).
  auto extract = [&](std::initializer_list<uint16_t> ids) {
    return BrushAutoMatcher::extractBrushWeightsForTargets(
        std::span<const uint16_t>(ids.begin(), ids.size()), ctx);
  };
  require(extract({301, 302, 303}) == std::vector<int32_t>{10, 20, 70} &&
              extract({303, 301}) == std::vector<int32_t>{88, 12} &&
              extract({201, 202}) == std::vector<int32_t>{70, 30},
          "extractBrushWeightsForTargets ground/subset/wall bucket mismatch");
  require(!extract({201, 203}).has_value() && !extract({201, 301}).has_value() &&
              !BrushAutoMatcher::extractBrushWeightsForTargets({}, ctx).has_value() &&
              !extract({201, 0}).has_value(),
          "Mismatched, cross-brush, empty, or zero target lists must return nullopt");

  // Unsupported target brush in batch auto-match emits UnsupportedBrushType and pushes no undo.
  auto *raw_brush = reg.getOrCreateRAWBrush(301);
  require(raw_brush != nullptr, "RAW brush must be created");
  const AutoMatchReport unsup =
      BrushAutoMatcher::autoMatchUnmatchedRules(model, *raw_brush, ctx);
  require(unsup.matched_rules == 0 && unsup.unmatched_rules_considered == 1 &&
              unsup.skipped_incompatible == 1 &&
              hasDiagKind(unsup.diagnostics, AutoMatchDiagnosticKind::UnsupportedBrushType) &&
              model.getRevision() == rev_after,
          "Unsupported batch brush must emit UnsupportedBrushType without mutating model");
}

} // namespace

TME_TEST_MAIN(BrushAutoMatcherTests) {
  try {
    testNormalizeWeights();
    testWallAndDecorationBrushes();
    testCarpetAndTableBrushes();
    testGroundBrush();
    testExtendedFamilies();
    testBatchAutoMatchAndExtractWeights();
    MapEditor::Tests::BrushAutoMatcherParity::runAll();
    std::cout << "BrushAutoMatcherTests passed\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "BrushAutoMatcherTests failed: " << ex.what() << "\n";
    return 1;
  }
}
