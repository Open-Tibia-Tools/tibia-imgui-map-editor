#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/RuleModel.h"
#include "Tests/TestEntry.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace {

using MapEditor::Domain::ItemDefinitionStore;
using MapEditor::Domain::ItemGroup;
using MapEditor::Domain::ItemType;
using MapEditor::Domain::Replace::hasFlag;
using MapEditor::Domain::Replace::kChanceMax;
using MapEditor::Domain::Replace::kRuleUndoMaxDepth;
using MapEditor::Domain::Replace::ReplacementTarget;
using MapEditor::Domain::Replace::RuleAction;
using MapEditor::Domain::Replace::RuleDiagnosticFlags;
using MapEditor::Domain::Replace::RuleGroup;
using MapEditor::Services::Replace::CellColumn;
using MapEditor::Services::Replace::CellMoveRequest;
using MapEditor::Services::Replace::DropZone;
using MapEditor::Services::Replace::ExternalDropRequest;
using MapEditor::Services::Replace::RuleModel;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

int32_t sumProbabilities(const std::vector<ReplacementTarget> &targets) {
  int32_t sum = 0;
  for (const auto &t : targets) {
    sum += t.probability;
  }
  return sum;
}

void testMappingsAndExpandRuleGroups() {
  std::vector<RuleGroup> groups;
  // Row 0: 1:1 complete
  groups.push_back(RuleGroup{.sources = {100}, .targets = {{200, 100}}});
  // Row 1: N:M with a zero source that must be skipped
  groups.push_back(RuleGroup{
      .sources = {101, 0, 102},
      .targets = {{201, 60}, {202, 40}},
      .action = RuleAction::Add,
  });
  // Row 2: Incomplete non-remove rule (empty targets) -> skipped
  groups.push_back(RuleGroup{.sources = {103}, .targets = {}});
  // Row 3: Empty sources -> skipped
  groups.push_back(RuleGroup{.sources = {}, .targets = {{204, 100}}});
  // Row 4: Remove rule with empty targets -> valid!
  groups.push_back(RuleGroup{.sources = {105, 106}, .targets = {}, .remove = true});

  const auto expanded = RuleModel::expandRuleGroups(groups);
  require(expanded.size() == 5u, "expected 5 expanded rules");
  require(expanded[0].from_id == 100u && expanded[0].source_row == 0u,
          "row 0 expansion mismatch");
  require(expanded[1].from_id == 101u && expanded[1].source_row == 1u &&
              expanded[1].action == RuleAction::Add,
          "row 1 first source mismatch");
  require(expanded[2].from_id == 102u && expanded[2].source_row == 1u &&
              expanded[2].targets.size() == 2u,
          "row 1 second source mismatch");
  require(expanded[3].from_id == 105u && expanded[3].source_row == 4u &&
              expanded[3].remove,
          "row 4 first source mismatch");
  require(expanded[4].from_id == 106u && expanded[4].source_row == 4u &&
              expanded[4].remove,
          "row 4 second source mismatch");
}

void testSourceUniquenessDropsAndMoveCell() {
  RuleModel model;
  require(!model.addRuleWithSource(0).has_value(), "zero source must be ignored");
  const std::array<uint16_t, 1> single_100{100};
  require(model.addRulesWithSources(single_100) == 1u &&
              model.findSourceRow(100) == 0u,
          "addRulesWithSources 100 failed");
  require(model.addRulesWithSources(single_100) == 0u,
          "duplicate source must be rejected by addRulesWithSources");

  const std::array<uint16_t, 4> batch{100, 101, 101, 102};
  require(model.addRulesWithSources(batch) == 2u,
          "addRulesWithSources should add only 101 and 102");
  require(model.getRuleCount() == 3u, "expected 3 rules");

  // External drop onto NewRule with already-present source focuses existing row.
  const std::array<uint16_t, 1> dup_drop{101};
  const auto dup_res = model.applyExternalDrop(
      ExternalDropRequest{.zone = DropZone::NewRule, .item_ids = dup_drop});
  require(!dup_res.mutated && dup_res.focus_row == 1u,
          "duplicate NewRule drop should focus existing row without mutating");

  // Drop targets onto row 0.
  const std::array<uint16_t, 2> tgt_drop{200, 201};
  const auto tgt_res = model.applyExternalDrop(ExternalDropRequest{
      .zone = DropZone::Target, .row = 0, .item_ids = tgt_drop});
  require(tgt_res.mutated && model.getRule(0)->targets.size() == 2u,
          "target drop failed");
  require(sumProbabilities(model.getRule(0)->targets) == 100,
          "target drop probabilities must sum to 100");

  // Replace target slot 0 preserves its probability (50).
  const std::array<uint16_t, 1> repl_drop{250};
  const auto repl_res = model.applyExternalDrop(ExternalDropRequest{
      .zone = DropZone::Target,
      .row = 0,
      .replace_target_index = 0u,
      .item_ids = repl_drop,
  });
  require(repl_res.mutated && model.getRule(0)->targets[0].id == 250u &&
              model.getRule(0)->targets[0].probability == 50,
          "replace target slot should preserve probability");

  // Drop targets onto a remove-mode row must be ignored.
  require(model.toggleRuleRemoval(1), "toggleRuleRemoval failed");
  const auto blocked_res = model.applyExternalDrop(ExternalDropRequest{
      .zone = DropZone::Target, .row = 1, .item_ids = tgt_drop});
  require(!blocked_res.mutated, "target drop onto Remove row must be ignored");

  // Move source from row 2 to row 0 (empties row 2 -> row 2 erased!).
  require(model.moveCell(CellMoveRequest{
              .from_row = 2,
              .from_column = CellColumn::Source,
              .from_index = 0,
              .to_zone = DropZone::Source,
              .to_row = 0,
          }),
          "moveCell source across rows failed");
  require(model.getRuleCount() == 2u,
          "emptied source row should be removed on moveCell");
  require(model.countSource(0, 102u) == 1u, "moved source not in dest row");

  // Move target from row 0 to row 1 (after untoggling remove) with prob clamp.
  require(model.toggleRuleRemoval(1), "untoggle removal failed");
  const std::array<uint16_t, 1> row1_tgt{300};
  require(model.applyExternalDrop(
              {.zone = DropZone::Target, .row = 1, .item_ids = row1_tgt})
              .mutated,
          "drop target on row 1 failed");
  const std::array<int32_t, 1> row1_prob{80};
  require(model.setTargetProbabilities(1, row1_prob), "set prob 80 failed");
  require(model.moveCell(CellMoveRequest{
              .from_row = 0,
              .from_column = CellColumn::Target,
              .from_index = 0,
              .to_zone = DropZone::Target,
              .to_row = 1,
          }),
          "moveCell target failed");
  require(model.getRule(1)->targets.size() == 2u &&
              model.getRule(1)->targets[1].probability == 20,
          "moved target probability must be clamped to remaining budget (20)");
}

void testEvenDistributionAndPlaceNewTargetsInvariant() {
  require(RuleModel::computeEvenProbabilities(1) == std::vector<int32_t>({100}),
          "N=1 mismatch");
  require(RuleModel::computeEvenProbabilities(2) ==
              std::vector<int32_t>({50, 50}),
          "N=2 mismatch");
  require(RuleModel::computeEvenProbabilities(3) ==
              std::vector<int32_t>({33, 34, 33}),
          "N=3 must produce canonical 33/34/33");
  require(RuleModel::distributeEvenlyWithLocks(3) ==
              RuleModel::computeEvenProbabilities(3),
          "distributeEvenlyWithLocks without locks must match computeEvenProbabilities");
  require(RuleModel::computeEvenProbabilities(4) ==
              std::vector<int32_t>({25, 25, 25, 25}),
          "N=4 mismatch");
  const auto p7 = RuleModel::computeEvenProbabilities(7);
  require(p7.size() == 7u &&
              std::accumulate(p7.begin(), p7.end(), 0) == kChanceMax,
          "N=7 must sum to 100");

  // D11 fix: placeNewTargets when 0 < free < new_count MUST NOT exceed 100!
  RuleModel model;
  model.setRules({RuleGroup{
      .sources = {100},
      .targets = {{200, 99}, {201, 0}, {202, 0}, {203, 0}},
  }});
  model.placeNewTargets(0, 3);
  const int32_t total = sumProbabilities(model.getRule(0)->targets);
  require(total <= kChanceMax && total == 100,
          "placeNewTargets exceeded 100% when 0 < free < new_count");
  require(model.getRule(0)->targets[0].probability == 99,
          "existing target probability should remain 99");
}

void testP02ScrubCoalescingAndRebalanceWithLocks() {
  RuleModel model;
  model.setRules({RuleGroup{
      .sources = {100},
      .targets = {{200, 50}, {201, 30}, {202, 20}},
  }});
  const uint64_t rev0 = model.getRevision();

  // P02 live scrub Undo coalescing: 1 pushUndoSnapshot + multiple WithoutUndo.
  model.pushUndoSnapshot();
  const std::array<int32_t, 3> step1{55, 25, 20};
  const std::array<int32_t, 3> step2{60, 20, 20};
  require(model.setTargetProbabilitiesWithoutUndo(0, step1), "step1 failed");
  require(model.setTargetProbabilitiesWithoutUndo(0, step2), "step2 failed");
  require(model.getRevision() == rev0 + 2u, "revision should bump per scrub");
  require(model.undo(), "coalesced undo failed");
  require(model.getRule(0)->targets[0].probability == 50 && !model.canUndo(),
          "single undo must revert entire scrub gesture");

  // Rebalance without locks: [50, 30, 20] -> edit idx 0 to 70 -> [70, 18, 12].
  const std::array<int32_t, 3> initial_probs{50, 30, 20};
  const auto rebalanced = RuleModel::rebalanceWithLocks(initial_probs, 0u, 70);
  require(model.setTargetProbabilities(0, rebalanced), "rebalance failed");
  require(model.getRule(0)->targets[0].probability == 70 &&
              model.getRule(0)->targets[1].probability == 18 &&
              model.getRule(0)->targets[2].probability == 12,
          "proportional rebalance mismatch");

  // Rebalance with idx 1 locked (18): edit idx 0 to 90 -> clamped to 82, idx 2 -> 0.
  const std::array<uint8_t, 3> lock_idx1{0u, 1u, 0u};
  const auto locked_rebalanced =
      RuleModel::rebalanceWithLocks(rebalanced, 0u, 90, lock_idx1);
  require(model.setTargetProbabilities(0, locked_rebalanced),
          "locked rebalance failed");
  require(model.getRule(0)->targets[0].probability == 82 &&
              model.getRule(0)->targets[1].probability == 18 &&
              model.getRule(0)->targets[2].probability == 0,
          "locked target must be preserved and edited clamped");
}

void testUndoDepth64DedupCycleAndDiagnostics() {
  RuleModel model;
  // Push 65 distinct edits -> oldest ({}) evicted at depth 64, leaving {1}..{1..64}.
  for (uint16_t i = 1; i <= 65; ++i) {
    require(model.addRuleWithSource(i).has_value(), "addRule failed");
  }
  require(model.getRuleCount() == 65u, "expected 65 rules");

  size_t undo_steps = 0;
  while (model.undo()) {
    ++undo_steps;
  }
  require(undo_steps == kRuleUndoMaxDepth,
          "undo stack depth must be capped at kRuleUndoMaxDepth (64)");
  require(model.getRuleCount() == 1u,
          "oldest snapshot should have been evicted leaving 1 rule");
  require(model.redo() && model.getRuleCount() == 2u, "redo failed");

  // setRules clears both undo and redo stacks.
  model.setRules({RuleGroup{.sources = {100}, .targets = {{200, 100}}}});
  require(!model.canUndo() && !model.canRedo(),
          "setRules must clear undo/redo stacks");

  // Consecutive equal snapshot pushes must deduplicate to a single undo entry.
  model.pushUndoSnapshot();
  model.pushUndoSnapshot();
  require(model.addRuleWithSource(101).has_value(), "add 101 failed");
  require(model.undo() && model.getRuleCount() == 1u && !model.canUndo(),
          "consecutive identical snapshots must deduplicate");

  // cycleRuleAction: Replace -> Add -> Remove -> Replace
  require(model.cycleRuleAction(0), "cycle 1 failed");
  require(model.getRule(0)->action == RuleAction::Add &&
              !model.getRule(0)->remove,
          "cycle 1 must be Add");
  require(model.cycleRuleAction(0), "cycle 2 failed");
  require(model.getRule(0)->remove, "cycle 2 must be Remove");
  require(model.cycleRuleAction(0), "cycle 3 failed");
  require(model.getRule(0)->action == RuleAction::Replace &&
              !model.getRule(0)->remove,
          "cycle 3 must return to Replace");

  // Duplicate row + P01 computeRowDiagnostics
  ItemDefinitionStore store;
  ItemType ground_item;
  ground_item.server_id = 100;
  ground_item.group = ItemGroup::Ground;
  ItemType stack_item;
  stack_item.server_id = 200;
  stack_item.group = ItemGroup::None;
  store.setItems({ground_item, stack_item});

  const std::vector<RuleGroup> diag_groups = {
      RuleGroup{.sources = {100}, .targets = {{200, 100}}}, // Row 0: GroundMismatch + Duplicate + Shadowed by Row 1
      RuleGroup{.sources = {100}, .targets = {{100, 0}}},   // Row 1: Duplicate (peer 0) + ZeroProbability
      RuleGroup{.sources = {300}, .targets = {}},           // Row 2: IncompleteRule
      RuleGroup{.sources = {100}, .targets = {{200, 100}}, .action = RuleAction::Add}, // Row 3: Add -> no GroundMismatch!
  };
  const auto diags = RuleModel::computeRowDiagnostics(diag_groups, &store);
  require(diags.size() == 4u, "expected 4 diagnostic rows");
  require(diags[0].ground_mismatch &&
              hasFlag(diags[0].flags, RuleDiagnosticFlags::GroundMismatch),
          "row 0 must flag GroundMismatch");
  require(hasFlag(diags[0].flags, RuleDiagnosticFlags::DuplicateSource) &&
              hasFlag(diags[0].flags, RuleDiagnosticFlags::ShadowedSource),
          "row 0 must flag DuplicateSource and ShadowedSource");
  require(hasFlag(diags[1].flags, RuleDiagnosticFlags::ZeroProbability) &&
              hasFlag(diags[1].flags, RuleDiagnosticFlags::ShadowedSource),
          "row 1 must flag ZeroProbability and ShadowedSource");
  require(hasFlag(diags[2].flags, RuleDiagnosticFlags::IncompleteRule),
          "row 2 must flag IncompleteRule");
  require(!diags[3].ground_mismatch &&
              !hasFlag(diags[3].flags, RuleDiagnosticFlags::GroundMismatch),
          "Add action must NOT flag GroundMismatch");
  require(hasFlag(diags[3].flags, RuleDiagnosticFlags::DuplicateSource) &&
              !hasFlag(diags[3].flags, RuleDiagnosticFlags::ShadowedSource) &&
              diags[3].duplicate_with_row == std::optional<size_t>{1u},
          "last active duplicate row should not be shadowed and should reference peer");

  // Edge Case 4b: AddToTile with a Ground item target flags GroundMismatch.
  const std::vector<RuleGroup> add_ground_groups = {
      RuleGroup{.sources = {200}, .targets = {{100, 100}}, .action = RuleAction::Add},
      RuleGroup{.sources = {200}, .targets = {{200, 50}, {100, 50}}, .action = RuleAction::Add},
      RuleGroup{.sources = {200}, .targets = {{100, 100}}, .action = RuleAction::Add, .remove = true},
  };
  const auto add_diags = RuleModel::computeRowDiagnostics(add_ground_groups, &store);
  require(add_diags.size() == 3u &&
              add_diags[0].ground_mismatch &&
              hasFlag(add_diags[0].flags, RuleDiagnosticFlags::GroundMismatch) &&
              add_diags[1].ground_mismatch &&
              hasFlag(add_diags[1].flags, RuleDiagnosticFlags::GroundMismatch) &&
              !add_diags[2].ground_mismatch &&
              !hasFlag(add_diags[2].flags, RuleDiagnosticFlags::GroundMismatch),
          "Add action with Ground target must flag GroundMismatch (unless remove=true)");
}

void testNormalizeTo100AndLocksBeyond64Targets() {
  // Edge Case 6a: normalizeProbabilitiesTo100({50, 50, 50}) sums to exact 100%.
  const std::array<int32_t, 3> p_50_50_50{50, 50, 50};
  const auto norm_50 = RuleModel::normalizeProbabilitiesTo100(p_50_50_50);
  require(norm_50 == std::vector<int32_t>({34, 33, 33}) &&
              std::accumulate(norm_50.begin(), norm_50.end(), 0) == kChanceMax,
          "normalizeProbabilitiesTo100({50, 50, 50}) must sum to exact 100%");

  const std::array<int32_t, 3> p_zero{0, 0, 0};
  const auto norm_zero = RuleModel::normalizeProbabilitiesTo100(p_zero);
  require(std::accumulate(norm_zero.begin(), norm_zero.end(), 0) == kChanceMax,
          "normalizeProbabilitiesTo100({0, 0, 0}) must sum to exact 100%");

  // Edge Case 6b: distributeEvenlyWithLocks & rebalanceWithLocks across >64 targets!
  constexpr size_t kManyTargets = 80u;
  std::vector<uint8_t> locked_flags(kManyTargets, 0u);
  std::vector<int32_t> current_probs(kManyTargets, 1);
  // Lock indices 0, 63, 64, 79 (explicitly exercising indices >= 64!).
  const std::array<size_t, 4> locked_indices{0u, 63u, 64u, 79u};
  for (const size_t idx : locked_indices) {
    locked_flags[idx] = 1u;
    current_probs[idx] = 10;
  }

  const auto dist =
      RuleModel::distributeEvenlyWithLocks(kManyTargets, locked_flags, current_probs);
  require(dist.size() == kManyTargets &&
              std::accumulate(dist.begin(), dist.end(), 0) == kChanceMax,
          "distributeEvenlyWithLocks across 80 targets must sum to exact 100%");
  for (const size_t idx : locked_indices) {
    require(dist[idx] == 10,
            "distributeEvenlyWithLocks must preserve locked slots across >64 targets");
  }
  int32_t unlocked_sum = 0;
  for (size_t i = 0u; i < kManyTargets; ++i) {
    if (locked_flags[i] == 0u) {
      require(dist[i] == 0 || dist[i] == 1,
              "unlocked targets splitting 60% across 76 slots must each be 0 or 1");
      unlocked_sum += dist[i];
    }
  }
  require(unlocked_sum == 60,
          "unlocked targets must split exact remaining budget (60%)");

  // Also verify rebalanceWithLocks preserves locked slots at index 64 and 79.
  const auto reb = RuleModel::rebalanceWithLocks(dist, 1u, 30, locked_flags);
  require(reb.size() == kManyTargets && reb[1u] == 30 &&
              std::accumulate(reb.begin(), reb.end(), 0) == kChanceMax &&
              reb[0u] == 10 && reb[63u] == 10 && reb[64u] == 10 && reb[79u] == 10,
          "rebalanceWithLocks must preserve locks at indices >= 64 and sum to 100%");
}

void testMultiItemExternalDropSemantics() {
  RuleModel model;
  model.setRules({RuleGroup{.sources = {100}, .targets = {{200, 100}}}});

  // 1. Multi-item drop (N > 1) onto an EXISTING Target cell (replace_target_index = 0)
  //    MUST append all N items cleanly without overwriting targets[0] (200).
  const std::array<uint16_t, 3> multi_targets{250, 251, 252};
  const auto res_target = model.applyExternalDrop(ExternalDropRequest{
      .zone = DropZone::Target,
      .row = 0,
      .replace_target_index = 0u,
      .item_ids = multi_targets,
  });
  require(res_target.mutated && res_target.focus_row == 0u,
          "multi-item drop onto existing target slot must succeed");
  const auto &tgts = model.getRule(0)->targets;
  require(tgts.size() == 4u && tgts[0].id == 200u && tgts[1].id == 250u &&
              tgts[2].id == 251u && tgts[3].id == 252u,
          "multi-item target drop must preserve existing target[0] and append all N unique items");
  require(sumProbabilities(tgts) == kChanceMax && tgts[0].probability == 25 &&
              tgts[1].probability == 25 && tgts[2].probability == 25 &&
              tgts[3].probability == 25,
          "multi-item target drop must rebalance evenly to 100%");

  // Deduplicating multi-item target drop when free budget exists preserves existing probabilities.
  model.setRules({RuleGroup{.sources = {100}, .targets = {{200, 60}}}});
  const std::array<uint16_t, 3> mixed_targets{200, 260, 261};
  const auto res_mixed = model.applyExternalDrop(ExternalDropRequest{
      .zone = DropZone::Target,
      .row = 0,
      .replace_target_index = 0u,
      .item_ids = mixed_targets,
  });
  require(res_mixed.mutated && model.getRule(0)->targets.size() == 3u &&
              model.getRule(0)->targets[0].id == 200u &&
              model.getRule(0)->targets[0].probability == 60 &&
              model.getRule(0)->targets[1].id == 260u &&
              model.getRule(0)->targets[1].probability == 20 &&
              model.getRule(0)->targets[2].id == 261u &&
              model.getRule(0)->targets[2].probability == 20,
          "multi-item target drop must deduplicate and distribute free budget cleanly");

  // Single-item drop (N == 1) onto existing Target cell STILL replaces that slot.
  const std::array<uint16_t, 1> single_replace{299};
  const auto res_single = model.applyExternalDrop(ExternalDropRequest{
      .zone = DropZone::Target,
      .row = 0,
      .replace_target_index = 0u,
      .item_ids = single_replace,
  });
  require(res_single.mutated && model.getRule(0)->targets.size() == 3u &&
              model.getRule(0)->targets[0].id == 299u &&
              model.getRule(0)->targets[0].probability == 60,
          "single-item target drop must still replace the targeted slot");

  // 2. Multi-item drop onto existing DropZone::Source appends all unique items to that 1 row.
  const std::array<uint16_t, 3> multi_sources{101, 102, 103};
  const auto res_src = model.applyExternalDrop(ExternalDropRequest{
      .zone = DropZone::Source,
      .row = 0,
      .item_ids = multi_sources,
  });
  require(res_src.mutated && res_src.focus_row == 0u &&
              model.getRuleCount() == 1u &&
              model.getRule(0)->sources == std::vector<uint16_t>({100, 101, 102, 103}),
          "multi-item Source drop must append all N unique items to the single target row");

  // 3. Multi-item drop onto DropZone::NewRule creates N separate rules (skipping duplicates).
  const std::array<uint16_t, 4> new_rules_drop{101, 110, 111, 112};
  const auto res_new = model.applyExternalDrop(ExternalDropRequest{
      .zone = DropZone::NewRule,
      .item_ids = new_rules_drop,
  });
  require(res_new.mutated && res_new.focus_row == 1u &&
              model.getRuleCount() == 4u &&
              model.getRule(1)->sources == std::vector<uint16_t>({110}) &&
              model.getRule(2)->sources == std::vector<uint16_t>({111}) &&
              model.getRule(3)->sources == std::vector<uint16_t>({112}),
          "multi-item NewRule drop must create 1 separate rule per unique new item");
}

} // namespace

TME_TEST_MAIN(ReplaceRuleModelTests) {
  try {
    testMappingsAndExpandRuleGroups();
    testSourceUniquenessDropsAndMoveCell();
    testEvenDistributionAndPlaceNewTargetsInvariant();
    testP02ScrubCoalescingAndRebalanceWithLocks();
    testUndoDepth64DedupCycleAndDiagnostics();
    testNormalizeTo100AndLocksBeyond64Targets();
    testMultiItemExternalDropSemantics();
    std::cout << "ReplaceRuleModelTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "ReplaceRuleModelTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
