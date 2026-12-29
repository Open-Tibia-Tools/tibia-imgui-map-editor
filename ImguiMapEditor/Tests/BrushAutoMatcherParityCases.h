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
#include <initializer_list>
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

inline Services::Replace::RuleModel
makeUnmatchedModel(std::initializer_list<uint16_t> source_ids) {
  Services::Replace::RuleModel model;
  std::vector<Domain::Replace::RuleGroup> rules;
  rules.reserve(source_ids.size());
  for (const uint16_t id : source_ids) {
    rules.push_back(Domain::Replace::RuleGroup{.sources = {id}});
  }
  model.setRules(std::move(rules));
  return model;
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

  RuleModel two_model = Detail::makeUnmatchedModel({1110, 1111, 1120, 1121});
  const AutoMatchReport two_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(two_model, dst_two, ctx);
  Detail::requireCheck(two_rep.matched_rules == 4u && two_rep.diagnostics.empty() &&
                           two_model.getRule(0)->targets.size() == 1u &&
                           two_model.getRule(0)->targets[0].id == 2110u &&
                           two_model.getRule(1)->targets.size() == 1u &&
                           two_model.getRule(1)->targets[0].id == 2111u &&
                           two_model.getRule(2)->targets.size() == 1u &&
                           two_model.getRule(2)->targets[0].id == 2120u &&
                           two_model.getRule(3)->targets.size() == 1u &&
                           two_model.getRule(3)->targets[0].id == 2121u &&
                           two_model.undo() && !two_model.canUndo(),
                       "2-pillar Archway batch must map H/V pillars 1:1 and undo atomically");

  // Fallback to ordinal 0 when target wall only has 1 archway node.
  RuleModel one_model = Detail::makeUnmatchedModel({1110, 1111});
  const AutoMatchReport one_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(one_model, dst_one, ctx);
  Detail::requireCheck(one_rep.matched_rules == 2u &&
                           one_model.getRule(0)->targets.size() == 1u &&
                           one_model.getRule(0)->targets[0].id == 3110u &&
                           one_model.getRule(1)->targets.size() == 1u &&
                           one_model.getRule(1)->targets[0].id == 3110u,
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

  RuleModel snow_model = Detail::makeUnmatchedModel({7010, 7011});
  const AutoMatchReport snow_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(snow_model, dst_snow, ctx);
  Detail::requireCheck(snow_rep.matched_rules == 2u &&
                           snow_model.getRule(0)->targets.size() == 1u &&
                           snow_model.getRule(0)->targets[0].id == 7160u &&
                           snow_model.getRule(1)->targets.size() == 1u &&
                           snow_model.getRule(1)->targets[0].id == 7160u,
                       "GroundBrush must prefer empty-target default border (7160) over specialized rules");

  RuleModel mud_model = Detail::makeUnmatchedModel({7010});
  const AutoMatchReport mud_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(mud_model, dst_mud, ctx);
  Detail::requireCheck(mud_rep.matched_rules == 1u &&
                           mud_model.getRule(0)->targets.size() == 1u &&
                           mud_model.getRule(0)->targets[0].id == 7260u,
                       "GroundBrush must prefer to='none' default border (7260) over specialized to='water' (7250)");

  RuleModel spec_model = Detail::makeUnmatchedModel({7010});
  const AutoMatchReport spec_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(spec_model, dst_spec_only, ctx);
  Detail::requireCheck(spec_rep.matched_rules == 1u &&
                           spec_model.getRule(0)->targets.size() == 1u &&
                           spec_model.getRule(0)->targets[0].id == 7350u,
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

  RuleModel q_model = Detail::makeUnmatchedModel({8810});
  const AutoMatchReport q_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(q_model, quest_door, ctx);
  Detail::requireCheck(q_rep.matched_rules == 1u &&
                           q_model.getRule(0)->targets.size() == 1u &&
                           q_model.getRule(0)->targets[0].id == 8811u,
                       "DoorBrush must convert doors in-place on WallDecorationBrush");

  RuleModel a_model = Detail::makeUnmatchedModel({8821});
  const AutoMatchReport a_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(a_model, arch_door, ctx);
  Detail::requireCheck(a_rep.matched_rules == 1u &&
                           a_model.getRule(0)->targets.size() == 1u &&
                           a_model.getRule(0)->targets[0].id == 8821u,
                       "DoorBrush(Archway) must preserve archway ordinal on WallDecorationBrush");

  RuleModel m_model;
  m_model.setRules({
      RuleGroup{.sources = {8801}, .targets = {{8801, 100}}},
      RuleGroup{.sources = {8820}, .targets = {{8820, 100}}},
      RuleGroup{.sources = {8810}},
  });
  const AutoMatchReport m_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(m_model, magic_door, ctx);
  Detail::requireCheck(
      m_rep.matched_rules == 0u && m_rep.skipped_incompatible == 1u &&
          !m_model.canUndo() &&
          Detail::hasDiagKind(m_rep.diagnostics,
                              AutoMatchDiagnosticKind::MissingDoorType) &&
          m_rep.diagnostics.front().row_index == 2u &&
          m_rep.diagnostics.front().source_id == 8810u,
      "Missing door on WallDecorationBrush must emit MissingDoorType at row 2");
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

  RuleModel carpet_model = Detail::makeUnmatchedModel({5301, 5302, 6302});
  const AutoMatchReport carpet_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(carpet_model, dst_carpet, ctx);
  Detail::requireCheck(
      carpet_rep.matched_rules == 1u && carpet_rep.skipped_incompatible == 2u &&
          carpet_model.getRule(0)->targets.size() == 1u &&
          carpet_model.getRule(0)->targets[0].id == 5401u &&
          carpet_model.getRule(1)->targets.empty() &&
          carpet_model.getRule(2)->targets.empty() &&
          carpet_rep.diagnostics.size() == 1u &&
          Detail::hasDiagKind(carpet_rep.diagnostics,
                              AutoMatchDiagnosticKind::MissingBorderEdge) &&
          carpet_rep.diagnostics.front().row_index == 1u &&
          carpet_rep.diagnostics.front().source_id == 5302u &&
          carpet_model.undo() && !carpet_model.canUndo(),
      "CarpetBrush batch must emit MissingBorderEdge only for missing carpet edge (not incompatible table)");

  RuleModel table_model = Detail::makeUnmatchedModel({6301, 6302, 5302});
  const AutoMatchReport table_rep =
      BrushAutoMatcher::autoMatchUnmatchedRules(table_model, dst_table, ctx);
  Detail::requireCheck(
      table_rep.matched_rules == 1u && table_rep.skipped_incompatible == 2u &&
          table_model.getRule(0)->targets.size() == 1u &&
          table_model.getRule(0)->targets[0].id == 6401u &&
          table_model.getRule(1)->targets.empty() &&
          table_model.getRule(2)->targets.empty() &&
          table_rep.diagnostics.size() == 1u &&
          Detail::hasDiagKind(table_rep.diagnostics,
                              AutoMatchDiagnosticKind::NoCompatibleMatch) &&
          table_rep.diagnostics.front().row_index == 1u &&
          table_rep.diagnostics.front().source_id == 6302u &&
          table_model.undo() && !table_model.canUndo(),
      "TableBrush batch must emit NoCompatibleMatch only for missing table alignment (not incompatible carpet)");
}

inline void runAll() {
  testArchwayTwoPillarOrdinalMatching();
  testGroundPrimaryDefaultBorderPreference();
  testDoorBrushOnWallDecoration();
  testCarpetAndTableMissingSlotDiagnostics();
}

} // namespace MapEditor::Tests::BrushAutoMatcherParity
