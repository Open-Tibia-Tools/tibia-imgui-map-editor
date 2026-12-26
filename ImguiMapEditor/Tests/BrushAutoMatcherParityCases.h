#pragma once

/**
 * @file BrushAutoMatcherParityCases.h
 * @brief Regression tests for BrushAutoMatcher defect fixes:
 *   1. 2-pillar Archway ordinal 1:1 matching & single-archway fallback
 *   2. GroundBrush primary default border preference over specialized `to` rules
 *   3. DoorBrush in-place matching on WallDecorationBrush
 *   4. CarpetBrush / TableBrush missing-slot diagnostics
 */

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/BrushAutoMatcher.h"
#include "Services/Replace/RuleModel.h"

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace MapEditor::Tests::BrushAutoMatcherParity {

namespace Detail {

inline void requireCheck(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

inline bool hasDiagKind(
    const std::vector<Domain::Replace::AutoMatchDiagnostic> &diags,
    Domain::Replace::AutoMatchDiagnosticKind kind) {
  return std::ranges::any_of(
      diags, [kind](const auto &d) { return d.kind == kind; });
}

template <typename BrushT, typename... Args>
inline BrushT &addBrush(Brushes::BrushRegistry &reg, Args &&...args) {
  auto ptr = std::make_unique<BrushT>(std::forward<Args>(args)...);
  BrushT &ref = *ptr;
  reg.addBrush(std::move(ptr));
  return ref;
}

} // namespace Detail

inline void testArchwayTwoPillarOrdinalMatching() {
  using namespace Brushes;
  using namespace Domain::Replace;
  using namespace Services::Replace;

  BrushRegistry reg;
  auto &src_wall = Detail::addBrush<WallBrush>(reg, "stone arch wall", 1001, reg);
  auto &dst_two = Detail::addBrush<WallBrush>(reg, "marble arch wall", 2001, reg);
  auto &dst_one = Detail::addBrush<WallBrush>(reg, "wood single arch", 3001, reg);

  // Source has 2 horizontal archway pillars (ordinal 0 and ordinal 1) and 2 vertical pillars.
  src_wall.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Archway, WallAlign::Horizontal, {1110}, false, false});
  src_wall.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Archway, WallAlign::Horizontal, {1111}, false, false});
  src_wall.addDoorItem(
      WallAlign::Vertical,
      DoorNode{DoorType::Archway, WallAlign::Vertical, {1120}, false, false});
  src_wall.addDoorItem(
      WallAlign::Vertical,
      DoorNode{DoorType::Archway, WallAlign::Vertical, {1121}, false, false});

  // Target 1 has 2 matching pillars in both orientations.
  dst_two.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Archway, WallAlign::Horizontal, {2110}, false, false});
  dst_two.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Archway, WallAlign::Horizontal, {2111}, false, false});
  dst_two.addDoorItem(
      WallAlign::Vertical,
      DoorNode{DoorType::Archway, WallAlign::Vertical, {2120}, false, false});
  dst_two.addDoorItem(
      WallAlign::Vertical,
      DoorNode{DoorType::Archway, WallAlign::Vertical, {2121}, false, false});

  // Target 2 only defines a single archway node (ordinal 0).
  dst_one.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Archway, WallAlign::Horizontal, {3110}, false, false});

  const BrushAutoMatchContext ctx{.item_store = nullptr, .brush_registry = &reg};

  const auto h0 = BrushAutoMatcher::matchItemToBrush(1110, dst_two, ctx);
  const auto h1 = BrushAutoMatcher::matchItemToBrush(1111, dst_two, ctx);
  const auto v0 = BrushAutoMatcher::matchItemToBrush(1120, dst_two, ctx);
  const auto v1 = BrushAutoMatcher::matchItemToBrush(1121, dst_two, ctx);
  Detail::requireCheck(h0.size() == 1u && h0[0].id == 2110u,
                       "Horizontal Archway pillar 0 must map to target pillar 0");
  Detail::requireCheck(h1.size() == 1u && h1[0].id == 2111u,
                       "Horizontal Archway pillar 1 must map to target pillar 1");
  Detail::requireCheck(v0.size() == 1u && v0[0].id == 2120u,
                       "Vertical Archway pillar 0 must map to target pillar 0");
  Detail::requireCheck(v1.size() == 1u && v1[0].id == 2121u,
                       "Vertical Archway pillar 1 must map to target pillar 1");

  // Fallback to ordinal 0 when target wall only has 1 archway node.
  const auto fb0 = BrushAutoMatcher::matchItemToBrush(1110, dst_one, ctx);
  const auto fb1 = BrushAutoMatcher::matchItemToBrush(1111, dst_one, ctx);
  Detail::requireCheck(fb0.size() == 1u && fb0[0].id == 3110u &&
                           fb1.size() == 1u && fb1[0].id == 3110u,
                       "Pillar 1 must fall back to ordinal 0 when target has only 1 archway");

  // Mixing pillar 0 and pillar 1 in one N:1 rule must flag MixedSourceRoles.
  RuleModel model;
  model.setRules({RuleGroup{.sources = {1110, 1111}}});
  const AutoMatchReport rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(model, dst_two, ctx);
  Detail::requireCheck(
      rep.matched_rules == 1u &&
          Detail::hasDiagKind(rep.diagnostics,
                              AutoMatchDiagnosticKind::MixedSourceRoles),
      "Combining archway pillar 0 and pillar 1 must emit MixedSourceRoles");
}

inline void testGroundPrimaryDefaultBorderPreference() {
  using namespace Brushes;
  using namespace Domain::Replace;
  using namespace Services::Replace;

  BrushRegistry reg;
  auto &src_grass = Detail::addBrush<GroundBrush>(reg, "grass", 7001, reg);
  src_grass.addGroundItem(7001, 10);
  BorderBlock src_blk;
  src_blk.addItem(EdgeType::N, 7010, 10);
  src_grass.addBorderRule(
      GroundBrush::BorderRule{.block = src_blk, .outer = true});
  BorderBlock src_inner_blk;
  src_inner_blk.addItem(EdgeType::N, 7011, 10);
  src_grass.addBorderRule(
      GroundBrush::BorderRule{.block = src_inner_blk, .outer = false});

  // Target 1 puts specialized `to="lava"` BEFORE default primary rule (`to=""`).
  auto &dst_snow = Detail::addBrush<GroundBrush>(reg, "snow", 7101, reg);
  dst_snow.addGroundItem(7101, 10);
  BorderBlock spec_lava;
  spec_lava.addItem(EdgeType::N, 7150, 10);
  dst_snow.addBorderRule(GroundBrush::BorderRule{
      .block = spec_lava, .outer = true, .targetName = "lava"});
  BorderBlock default_outer;
  default_outer.addItem(EdgeType::N, 7160, 10);
  dst_snow.addBorderRule(GroundBrush::BorderRule{
      .block = default_outer, .outer = true, .targetName = ""});
  BorderBlock spec_ice_inner;
  spec_ice_inner.addItem(EdgeType::N, 7170, 10);
  dst_snow.addBorderRule(GroundBrush::BorderRule{
      .block = spec_ice_inner, .outer = false, .targetName = "ice"});

  // Target 2 has specialized `to="water"` first, then `to="none"` default rule.
  auto &dst_mud = Detail::addBrush<GroundBrush>(reg, "mud", 7201, reg);
  dst_mud.addGroundItem(7201, 10);
  BorderBlock spec_water;
  spec_water.addItem(EdgeType::N, 7250, 10);
  dst_mud.addBorderRule(GroundBrush::BorderRule{
      .block = spec_water, .outer = true, .targetName = "water"});
  BorderBlock default_none;
  default_none.addItem(EdgeType::N, 7260, 10);
  dst_mud.addBorderRule(GroundBrush::BorderRule{
      .block = default_none, .outer = true, .targetName = "none", .targetNone = true});

  // Target 3 has ONLY specialized transition border (fallback still works).
  auto &dst_spec_only = Detail::addBrush<GroundBrush>(reg, "ash", 7301, reg);
  dst_spec_only.addGroundItem(7301, 10);
  BorderBlock spec_only;
  spec_only.addItem(EdgeType::N, 7350, 10);
  dst_spec_only.addBorderRule(GroundBrush::BorderRule{
      .block = spec_only, .outer = true, .targetName = "lava"});

  const BrushAutoMatchContext ctx{.item_store = nullptr, .brush_registry = &reg};

  const auto snow_outer = BrushAutoMatcher::matchItemToBrush(7010, dst_snow, ctx);
  Detail::requireCheck(snow_outer.size() == 1u && snow_outer[0].id == 7160u,
                       "GroundBrush must prefer empty-target default border (7160) over specialized to='lava' (7150)");

  // Inner source vs snow (which only has outer default 7160 and inner specialized to="ice" 7170):
  // default primary rule (7160) must win over specialized transition rule (7170).
  const auto snow_inner = BrushAutoMatcher::matchItemToBrush(7011, dst_snow, ctx);
  Detail::requireCheck(snow_inner.size() == 1u && snow_inner[0].id == 7160u,
                       "GroundBrush must prefer default primary border (7160) over specialized inner to='ice' (7170)");

  const auto mud_outer = BrushAutoMatcher::matchItemToBrush(7010, dst_mud, ctx);
  Detail::requireCheck(mud_outer.size() == 1u && mud_outer[0].id == 7260u,
                       "GroundBrush must prefer to='none' default border (7260) over specialized to='water' (7250)");

  const auto spec_fb = BrushAutoMatcher::matchItemToBrush(7010, dst_spec_only, ctx);
  Detail::requireCheck(spec_fb.size() == 1u && spec_fb[0].id == 7350u,
                       "GroundBrush must still fall back to specialized border when no default border exists");
}

inline void testDoorBrushOnWallDecoration() {
  using namespace Brushes;
  using namespace Domain::Replace;
  using namespace Services::Replace;

  BrushRegistry reg;
  auto &deco = Detail::addBrush<WallDecorationBrush>(reg, "vine trim", 8801, reg);
  deco.addWallItem(WallAlign::Horizontal, 8801, 10);
  deco.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Normal, WallAlign::Horizontal, {8810}, false, false});
  deco.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Quest, WallAlign::Horizontal, {8811}, false, false});
  deco.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Archway, WallAlign::Horizontal, {8820}, false, false});
  deco.addDoorItem(
      WallAlign::Horizontal,
      DoorNode{DoorType::Archway, WallAlign::Horizontal, {8821}, false, false});

  auto &quest_door =
      Detail::addBrush<DoorBrush>(reg, "quest door", 8811, DoorType::Quest, reg);
  auto &magic_door =
      Detail::addBrush<DoorBrush>(reg, "magic door", 0, DoorType::Magic, reg);
  auto &arch_door =
      Detail::addBrush<DoorBrush>(reg, "archway", 8820, DoorType::Archway, reg);

  const BrushAutoMatchContext ctx{.item_store = nullptr, .brush_registry = &reg};

  const auto res = BrushAutoMatcher::matchItemToBrush(8810, quest_door, ctx);
  Detail::requireCheck(res.size() == 1u && res[0].id == 8811u,
                       "DoorBrush must convert doors in-place on WallDecorationBrush");

  const auto arch_res = BrushAutoMatcher::matchItemToBrush(8821, arch_door, ctx);
  Detail::requireCheck(arch_res.size() == 1u && arch_res[0].id == 8821u,
                       "DoorBrush(Archway) must preserve archway ordinal on WallDecorationBrush");

  std::vector<AutoMatchDiagnostic> diags;
  const auto missing =
      BrushAutoMatcher::matchItemToBrush(8810, magic_door, ctx, {}, &diags, 2);
  Detail::requireCheck(
      missing.empty() &&
          Detail::hasDiagKind(diags, AutoMatchDiagnosticKind::MissingDoorType) &&
          diags.front().row_index == 2u && diags.front().source_id == 8810u,
      "Missing door on WallDecorationBrush must emit MissingDoorType");
}

inline void testCarpetAndTableMissingSlotDiagnostics() {
  using namespace Brushes;
  using namespace Domain::Replace;
  using namespace Services::Replace;

  BrushRegistry reg;
  auto &src_carpet = Detail::addBrush<CarpetBrush>(reg, "full carpet", 5301, reg);
  src_carpet.addAlignedItem(EdgeType::N, 5301, 10);
  src_carpet.addAlignedItem(EdgeType::CNW, 5302, 10);

  auto &dst_carpet = Detail::addBrush<CarpetBrush>(reg, "partial carpet", 5401, reg);
  dst_carpet.addAlignedItem(EdgeType::N, 5401, 10);
  // Intentionally omit EdgeType::CNW.

  auto &src_table = Detail::addBrush<TableBrush>(reg, "full table", 6301, reg);
  src_table.addAlignedItem(TableAlign::Alone, 6301, 10);
  src_table.addAlignedItem(TableAlign::South, 6302, 10);

  auto &dst_table = Detail::addBrush<TableBrush>(reg, "partial table", 6401, reg);
  dst_table.addAlignedItem(TableAlign::Alone, 6401, 10);
  // Intentionally omit TableAlign::South.

  const BrushAutoMatchContext ctx{.item_store = nullptr, .brush_registry = &reg};

  std::vector<AutoMatchDiagnostic> carpet_diags;
  const auto missing_carpet = BrushAutoMatcher::matchItemToBrush(
      5302, dst_carpet, ctx, {}, &carpet_diags, 4);
  Detail::requireCheck(
      missing_carpet.empty() &&
          Detail::hasDiagKind(carpet_diags, AutoMatchDiagnosticKind::MissingBorderEdge) &&
          carpet_diags.front().row_index == 4u &&
          carpet_diags.front().source_id == 5302u,
      "CarpetBrush missing target edge must emit MissingBorderEdge");

  // Non-carpet item must NOT emit MissingBorderEdge when matched against CarpetBrush.
  std::vector<AutoMatchDiagnostic> cross_diags;
  Detail::requireCheck(
      BrushAutoMatcher::matchItemToBrush(6302, dst_carpet, ctx, {}, &cross_diags, 0)
              .empty() &&
          cross_diags.empty(),
      "Incompatible table item must return empty without missing-slot diagnostic on CarpetBrush");

  std::vector<AutoMatchDiagnostic> table_diags;
  const auto missing_table = BrushAutoMatcher::matchItemToBrush(
      6302, dst_table, ctx, {}, &table_diags, 5);
  Detail::requireCheck(
      missing_table.empty() &&
          Detail::hasDiagKind(table_diags, AutoMatchDiagnosticKind::NoCompatibleMatch) &&
          table_diags.front().row_index == 5u &&
          table_diags.front().source_id == 6302u,
      "TableBrush missing target alignment must emit NoCompatibleMatch");

  Detail::requireCheck(
      BrushAutoMatcher::matchItemToBrush(5302, dst_table, ctx, {}, &cross_diags, 0)
              .empty() &&
          cross_diags.empty(),
      "Incompatible carpet item must return empty without missing-slot diagnostic on TableBrush");
}

inline void runAll() {
  testArchwayTwoPillarOrdinalMatching();
  testGroundPrimaryDefaultBorderPreference();
  testDoorBrushOnWallDecoration();
  testCarpetAndTableMissingSlotDiagnostics();
}

} // namespace MapEditor::Tests::BrushAutoMatcherParity
