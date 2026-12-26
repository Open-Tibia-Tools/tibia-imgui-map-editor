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

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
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

  // Every alignment matches.
  for (size_t a = 0; a < WallBrush::kWallAlignCount; ++a) {
    const auto res = BrushAutoMatcher::matchItemToBrush(
        static_cast<uint16_t>(1001 + a), dst_wall, ctx);
    require(!res.empty() && sumProbabilities(res) == 100,
            "Every WallAlign must match and sum to 100");
    if (static_cast<WallAlign>(a) == WallAlign::Horizontal) {
      require(res.size() == 2 && res[0].id == 2007 && res[0].probability == 25 &&
                  res[1].id == 2090 && res[1].probability == 75,
              "Horizontal wall weights (10,30,0) must yield 25/75 excluding 0-weight");
    } else {
      require(res.size() == 1 && res[0].id == static_cast<uint16_t>(2001 + a),
              "Wall alignment matched wrong target ID");
    }
  }

  // Redirect source item matches target Corner.
  const auto redir_res = BrushAutoMatcher::matchItemToBrush(1055, dst_wall, ctx);
  require(redir_res.size() == 1 &&
              redir_res[0].id == static_cast<uint16_t>(2001 + static_cast<size_t>(WallAlign::Corner)),
          "Redirect wall item must resolve alignment cleanly");

  // Door exact (isOpen, isLocked) tie-break.
  const auto d_closed_unlocked =
      BrushAutoMatcher::matchItemToBrush(1101, dst_wall, ctx);
  const auto d_closed_locked =
      BrushAutoMatcher::matchItemToBrush(1102, dst_wall, ctx);
  const auto d_open = BrushAutoMatcher::matchItemToBrush(1103, dst_wall, ctx);
  require(d_closed_unlocked.size() == 1 && d_closed_unlocked[0].id == 2101,
          "Closed unlocked door tie-break failed");
  require(d_closed_locked.size() == 1 && d_closed_locked[0].id == 2102,
          "Closed locked door tie-break failed");
  require(d_open.size() == 1 && d_open[0].id == 2103,
          "Open door tie-break failed");

  // Missing DoorType (Quest): fallback vs strict mode.
  std::vector<AutoMatchDiagnostic> diags;
  const auto fallback_res = BrushAutoMatcher::matchItemToBrush(
      1104, dst_wall, ctx, AutoMatchOptions{.strict_door_matching = false},
      &diags, 3);
  require(fallback_res.size() == 2 && fallback_res[0].id == 2007 &&
              sumProbabilities(fallback_res) == 100 && diags.empty(),
          "Non-strict missing door must fall through to wall items");

  const auto strict_res = BrushAutoMatcher::matchItemToBrush(
      1104, dst_wall, ctx, AutoMatchOptions{.strict_door_matching = true},
      &diags, 3);
  require(strict_res.empty() &&
              hasDiagKind(diags, AutoMatchDiagnosticKind::MissingDoorType) &&
              diags.front().row_index == 3 && diags.front().source_id == 1104,
          "Strict missing door must return empty and emit MissingDoorType");

  // Strict WallBrush vs WallDecorationBrush isolation (D10).
  require(BrushAutoMatcher::matchItemToBrush(1007, dst_deco, ctx).empty(),
          "WallBrush item must NOT match WallDecorationBrush");
  require(BrushAutoMatcher::matchItemToBrush(3001, dst_wall, ctx).empty(),
          "WallDecorationBrush item must NOT match WallBrush");
  const auto deco_res = BrushAutoMatcher::matchItemToBrush(3001, dst_deco, ctx);
  require(deco_res.size() == 1 && deco_res[0].id == 4001 &&
              deco_res[0].probability == 100,
          "WallDecorationBrush must match compatible WallDecorationBrush");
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

  for (size_t e = 1; e < CarpetBrush::kEdgeTypeCount; ++e) {
    const auto res = BrushAutoMatcher::matchItemToBrush(
        static_cast<uint16_t>(5000 + e), dst_carpet, ctx);
    require(!res.empty() && sumProbabilities(res) == 100,
            "CarpetBrush Q1 regression: every edge must match");
    if (static_cast<EdgeType>(e) == EdgeType::Center) {
      require(res.size() == 2 && res[0].id == 5113 && res[0].probability == 33 &&
                  res[1].id == 5199 && res[1].probability == 67,
              "Carpet Center weighted variants (10,20) must normalize to 33/67");
    } else {
      require(res.size() == 1 && res[0].id == static_cast<uint16_t>(5100 + e),
              "Carpet edge matched wrong target ID");
    }
  }
  require(BrushAutoMatcher::matchItemToBrush(6000, dst_carpet, ctx).empty(),
          "Table item must not match CarpetBrush");

  for (size_t a = 0; a < TableBrush::kTableAlignCount; ++a) {
    const auto res = BrushAutoMatcher::matchItemToBrush(
        static_cast<uint16_t>(6000 + a), dst_table, ctx);
    require(!res.empty() && sumProbabilities(res) == 100,
            "Every TableAlign must match");
    if (static_cast<TableAlign>(a) == TableAlign::Alone) {
      require(res.size() == 2 && res[0].probability == 50 &&
                  res[1].probability == 50,
              "Table Alone equal variants must yield 50/50");
    } else {
      require(res.size() == 1 && res[0].id == static_cast<uint16_t>(6100 + a),
              "Table alignment matched wrong target ID");
    }
  }
  require(BrushAutoMatcher::matchItemToBrush(5001, dst_table, ctx).empty(),
          "Carpet item must not match TableBrush");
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

  // Base ground matches target ground weights.
  const auto base_res = BrushAutoMatcher::matchItemToBrush(7001, dst_ground, ctx);
  require(base_res.size() == 2 && base_res[0].id == 7101 &&
              base_res[0].probability == 70 && base_res[1].id == 7102 &&
              base_res[1].probability == 30,
          "Base ground must normalize to target ground weights 70/30");

  // Raw ground item (via ItemDefinitionStore) also matches base ground.
  const auto raw_gnd = BrushAutoMatcher::matchItemToBrush(7099, dst_ground, ctx);
  require(raw_gnd == base_res, "Raw ItemGroup::Ground item must match base ground");

  // Non-ground weapon must NOT match GroundBrush.
  require(BrushAutoMatcher::matchItemToBrush(7999, dst_ground, ctx).empty(),
          "Non-ground non-border item must not match GroundBrush");

  // Q2 regression: regular non-ground overlay border matches by edge & polarity!
  const auto inner_n = BrushAutoMatcher::matchItemToBrush(7002, dst_ground, ctx);
  require(inner_n.size() == 1 && inner_n[0].id == 7110,
          "Inner non-ground overlay border N must match inner rule 7110");
  const auto outer_n = BrushAutoMatcher::matchItemToBrush(7003, dst_ground, ctx);
  require(outer_n.size() == 1 && outer_n[0].id == 7120,
          "Outer non-ground overlay border N must prefer outer rule 7120");

  // ground_equivalent border (isGround()==true) matches border edge (falls back across polarity).
  const auto ge_e = BrushAutoMatcher::matchItemToBrush(7004, dst_ground, ctx);
  require(ge_e.size() == 1 && ge_e[0].id == 7111,
          "ground_equivalent border E must match border 7111, not base ground");

  // Optional border checks target optionalBorder FIRST.
  const auto opt_n = BrushAutoMatcher::matchItemToBrush(7005, dst_ground, ctx);
  require(opt_n.size() == 1 && opt_n[0].id == 7130,
          "Optional border N must prefer target optional border 7130");

  // Missing border edge S: MUST NOT fall through to base ground, MUST emit MissingBorderEdge.
  std::vector<AutoMatchDiagnostic> diags;
  const auto missing_s = BrushAutoMatcher::matchItemToBrush(
      7006, dst_ground, ctx, {}, &diags, 2);
  require(missing_s.empty() &&
              hasDiagKind(diags, AutoMatchDiagnosticKind::MissingBorderEdge) &&
              diags.front().row_index == 2 && diags.front().source_id == 7006,
          "Missing border edge must return empty + MissingBorderEdge (no base ground fallthrough)");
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

  const auto sw_a_h = BrushAutoMatcher::matchItemToBrush(8010, quest_closed, ctx);
  require(sw_a_h.size() == 1 && sw_a_h[0].id == 8011,
          "DoorBrush must swap to closed Quest door in SAME wall A (Horizontal)");
  const auto sw_a_open = BrushAutoMatcher::matchItemToBrush(8010, quest_open, ctx);
  require(sw_a_open.size() == 1 && sw_a_open[0].id == 8012,
          "DoorBrush(open=true) must prefer open Quest door in wall A");
  const auto sw_a_v = BrushAutoMatcher::matchItemToBrush(8020, quest_closed, ctx);
  require(sw_a_v.size() == 1 && sw_a_v[0].id == 8021,
          "DoorBrush must preserve Vertical alignment in wall A");
  const auto sw_b_h = BrushAutoMatcher::matchItemToBrush(8110, quest_closed, ctx);
  require(sw_b_h.size() == 1 && sw_b_h[0].id == 8111,
          "DoorBrush must stay inside wall B without mixing wall A");
  require(BrushAutoMatcher::matchItemToBrush(8001, quest_closed, ctx).empty(),
          "Solid wall piece must not match DoorBrush");

  std::vector<AutoMatchDiagnostic> diags;
  require(BrushAutoMatcher::matchItemToBrush(8010, magic_door, ctx, {}, &diags, 1)
              .empty() &&
              hasDiagKind(diags, AutoMatchDiagnosticKind::MissingDoorType),
          "Missing door type on source wall must emit MissingDoorType");

  // Extended disabled -> UnsupportedBrushType.
  diags.clear();
  require(BrushAutoMatcher::matchItemToBrush(
              8010, quest_closed, ctx,
              AutoMatchOptions{.enable_extended_brushes = false}, &diags, 0)
              .empty() &&
              hasDiagKind(diags, AutoMatchDiagnosticKind::UnsupportedBrushType),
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

  const auto doodad_res = BrushAutoMatcher::matchItemToBrush(8501, dst_doodad, ctx);
  require(doodad_res.size() == 3 && sumProbabilities(doodad_res) == 100 &&
              doodad_res[0].id == 8601 && doodad_res[0].probability == 13 &&
              doodad_res[1].id == 8602 && doodad_res[1].probability == 37 &&
              doodad_res[2].id == 8603 && doodad_res[2].probability == 50,
          "DoodadBrush singles must normalize across alternatives (1:3:4 -> 13/37/50)");

  diags.clear();
  require(BrushAutoMatcher::matchItemToBrush(8510, dst_doodad, ctx, {}, &diags, 4)
              .empty() &&
              hasDiagKind(diags, AutoMatchDiagnosticKind::SkippedCompositeDoodad),
          "Composite doodad source item must skip with SkippedCompositeDoodad");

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

  const auto border_n = BrushAutoMatcher::matchItemToBrush(9001, *dst_border, ctx);
  require(border_n.size() == 2 && border_n[0].id == 9101 &&
              border_n[0].probability == 50 && border_n[1].id == 9102 &&
              border_n[1].probability == 50,
          "Standalone BorderBrush must match edge N with normalized weights");

  diags.clear();
  require(BrushAutoMatcher::matchItemToBrush(9002, *dst_border, ctx, {}, &diags, 5)
              .empty() &&
              hasDiagKind(diags, AutoMatchDiagnosticKind::MissingBorderEdge),
          "Standalone BorderBrush missing edge W must emit MissingBorderEdge");

  BorderBlock b_opt;
  b_opt.setOptional(true);
  b_opt.addItem(EdgeType::N, 9201, 10);
  reg.registerBorderTemplate(103, b_opt);
  OptionalBorderBrush opt_brush;
  opt_brush.setBrushRegistry(&reg);
  const auto opt_res = BrushAutoMatcher::matchItemToBrush(9001, opt_brush, ctx);
  require(opt_res.size() == 1 && opt_res[0].id == 9201,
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
              report.skipped_incompatible == 1,
          "AutoMatchReport counts mismatch");
  require(model.getRevision() == rev_before + 1,
          "autoMatchUnmatchedRules must bump revision once");

  // Row 0 matched cleanly with action reset to Replace.
  const auto *r0 = model.getRule(0);
  require(r0 && r0->action == RuleAction::Replace && r0->targets.size() == 2 &&
              r0->targets[0].id == 201 && r0->targets[0].probability == 70 &&
              r0->targets[1].id == 202 && r0->targets[1].probability == 30,
          "Row 0 targets or action mismatch");

  // Row 1 emitted MixedSourceRoles warning AND still matched using sources.front() (101).
  const auto *r1 = model.getRule(1);
  require(r1 && r1->targets == r0->targets,
          "Mixed N:1 row must still match using primary source");
  require(report.diagnostics.size() == 1 &&
              report.diagnostics[0].kind == AutoMatchDiagnosticKind::MixedSourceRoles &&
              report.diagnostics[0].row_index == 1 &&
              report.diagnostics[0].source_id == 103,
          "Mixed N:1 row must emit exactly one MixedSourceRoles diagnostic for row 1");

  // Rows 2, 3, 4 untouched.
  require(model.getRule(2)->targets.size() == 1 &&
              model.getRule(2)->targets[0].id == 999,
          "Already-matched row must remain untouched");
  require(model.getRule(3)->remove && model.getRule(3)->targets.empty(),
          "Remove row must remain untouched");
  require(model.getRule(4)->targets.empty(),
          "Incompatible row must remain unmatched");

  // Single Undo snapshot reverts BOTH matched rows at once!
  require(model.canUndo(), "Batch match must push undo snapshot");
  require(model.undo(), "Undo must succeed");
  require(!model.canUndo(), "Batch match must push ONLY ONE undo snapshot");
  require(model.getRule(0)->targets.empty() && model.getRule(1)->targets.empty(),
          "Single undo must revert all matched rules");
  require(model.redo() && model.getRule(0)->targets.size() == 2 &&
              model.getRule(1)->targets.size() == 2,
          "Redo must restore all matched rules");

  // Second run with nothing left matching must NOT push another undo snapshot.
  const uint64_t rev_after = model.getRevision();
  const AutoMatchReport noop =
      BrushAutoMatcher::autoMatchUnmatchedRules(model, dst_wall, ctx);
  require(noop.matched_rules == 0 && noop.unmatched_rules_considered == 1 &&
              noop.skipped_incompatible == 1 && model.getRevision() == rev_after,
          "No-match run must not mutate model or bump revision");

  // extractBrushWeightsForTargets (P02 [From Brush]).
  const std::vector<uint16_t> g_all = {301, 302, 303};
  const auto w_all = BrushAutoMatcher::extractBrushWeightsForTargets(g_all, ctx);
  require(w_all.has_value() && *w_all == std::vector<int32_t>({10, 20, 70}),
          "extractBrushWeightsForTargets must return XML ground weights 10/20/70");

  const std::vector<uint16_t> g_sub = {303, 301};
  const auto w_sub = BrushAutoMatcher::extractBrushWeightsForTargets(g_sub, ctx);
  require(w_sub.has_value() && *w_sub == std::vector<int32_t>({88, 12}),
          "Reordered subset (70,10) must normalize via Hamilton to 88/12");

  const std::vector<uint16_t> wall_same = {201, 202};
  const auto w_wall =
      BrushAutoMatcher::extractBrushWeightsForTargets(wall_same, ctx);
  require(w_wall.has_value() && *w_wall == std::vector<int32_t>({70, 30}),
          "Same wall alignment bucket must return 70/30");

  const std::vector<uint16_t> wall_diff = {201, 203};
  require(!BrushAutoMatcher::extractBrushWeightsForTargets(wall_diff, ctx).has_value(),
          "Items from different wall alignments must return nullopt");

  const std::vector<uint16_t> cross_brush = {201, 301};
  require(!BrushAutoMatcher::extractBrushWeightsForTargets(cross_brush, ctx).has_value(),
          "Items from different brushes must return nullopt");
  require(!BrushAutoMatcher::extractBrushWeightsForTargets({}, ctx).has_value(),
          "Empty target list must return nullopt");
  const std::vector<uint16_t> with_zero = {201, 0};
  require(!BrushAutoMatcher::extractBrushWeightsForTargets(with_zero, ctx).has_value(),
          "Zero target ID must return nullopt");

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

int main() {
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
