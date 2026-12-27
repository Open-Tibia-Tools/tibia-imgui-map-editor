#include "Services/Replace/RuleModel.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/Replace/RuleProbabilityMath.h"

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::Services::Replace {

using Domain::Replace::kChanceMax;
using Domain::Replace::kRuleUndoMaxDepth;
using Domain::Replace::ReplacementRule;
using Domain::Replace::ReplacementTarget;
using Domain::Replace::RuleAction;
using Domain::Replace::RuleDiagnosticFlags;
using Domain::Replace::RuleGroup;
using Domain::Replace::RuleRowTelemetry;

namespace {

[[nodiscard]] bool hasTargetId(const std::vector<ReplacementTarget> &targets,
                               uint16_t id,
                               std::optional<size_t> ignore_index = std::nullopt) noexcept {
  for (size_t i = 0; i < targets.size(); ++i) {
    if ((!ignore_index || i != *ignore_index) && targets[i].id == id) return true;
  }
  return false;
}

[[nodiscard]] std::vector<uint16_t>
collectUniqueNonZeroIds(std::span<const uint16_t> item_ids) {
  std::vector<uint16_t> out;
  out.reserve(item_ids.size());
  std::unordered_set<uint16_t> seen;
  seen.reserve(item_ids.size());
  for (const uint16_t id : item_ids) {
    if (id != 0u && seen.insert(id).second) out.push_back(id);
  }
  return out;
}

[[nodiscard]] std::vector<int32_t>
extractRowProbabilities(const std::vector<ReplacementTarget> &targets) {
  std::vector<int32_t> probs;
  probs.reserve(targets.size());
  for (const auto &target : targets) {
    probs.push_back(target.probability);
  }
  return probs;
}

[[nodiscard]] bool hasAnyNonZeroSource(const RuleGroup &group) noexcept {
  return std::any_of(group.sources.begin(), group.sources.end(),
                     [](uint16_t id) noexcept { return id != 0u; });
}

[[nodiscard]] bool hasGroundMismatch(const RuleGroup &group,
                                     const Domain::ItemDefinitionStore &store) noexcept {
  for (const uint16_t src : group.sources) {
    if (src == 0u) continue;
    const Domain::ItemType *src_type = store.getItemTypeByServerId(src);
    if (!src_type) continue;
    for (const ReplacementTarget &t : group.targets) {
      if (t.id == 0u) continue;
      if (const Domain::ItemType *tgt_type = store.getItemTypeByServerId(t.id);
          tgt_type && src_type->isGround() != tgt_type->isGround()) {
        return true;
      }
    }
  }
  return false;
}

[[nodiscard]] bool hasGroundAddTarget(
    const RuleGroup &group, const Domain::ItemDefinitionStore &store) noexcept {
  for (const ReplacementTarget &t : group.targets) {
    if (t.id == 0u) continue;
    if (const Domain::ItemType *tgt_type = store.getItemTypeByServerId(t.id);
        tgt_type && tgt_type->isGround()) {
      return true;
    }
  }
  return false;
}

} // namespace

// === Frozen Public Accessors & Undo/Redo ===

void RuleModel::setRules(std::vector<RuleGroup> rules) {
  rules_ = std::move(rules);
  undo_stack_.clear();
  redo_stack_.clear();
  markMutated();
}

void RuleModel::pushUndoSnapshot() {
  redo_stack_.clear();
  if (!undo_stack_.empty() && undo_stack_.back() == rules_) return;
  undo_stack_.push_back(rules_);
  while (undo_stack_.size() > kRuleUndoMaxDepth) undo_stack_.pop_front();
}

bool RuleModel::undo() {
  if (undo_stack_.empty()) return false;
  redo_stack_.push_back(std::move(rules_));
  while (redo_stack_.size() > kRuleUndoMaxDepth) redo_stack_.pop_front();
  rules_ = std::move(undo_stack_.back());
  undo_stack_.pop_back();
  markMutated();
  return true;
}

bool RuleModel::redo() {
  if (redo_stack_.empty()) return false;
  undo_stack_.push_back(std::move(rules_));
  while (undo_stack_.size() > kRuleUndoMaxDepth) undo_stack_.pop_front();
  rules_ = std::move(redo_stack_.back());
  redo_stack_.pop_back();
  markMutated();
  return true;
}

// === Rule Editing Operations ===

std::optional<size_t> RuleModel::addRuleWithSource(uint16_t source_id) {
  if (source_id == 0u) return std::nullopt;
  pushUndoSnapshot();
  const size_t row = rules_.size();
  rules_.push_back(RuleGroup{.sources = {source_id}});
  markMutated();
  return row;
}

std::optional<size_t> RuleModel::addRuleIfNewSource(uint16_t source_id) {
  if (source_id == 0u || findSourceRow(source_id).has_value()) return std::nullopt;
  return addRuleWithSource(source_id);
}

size_t RuleModel::addRulesWithSources(std::span<const uint16_t> source_ids) {
  std::vector<uint16_t> to_add;
  for (const uint16_t id : collectUniqueNonZeroIds(source_ids)) {
    if (!findSourceRow(id).has_value()) to_add.push_back(id);
  }
  if (to_add.empty()) return 0u;

  pushUndoSnapshot();
  rules_.reserve(rules_.size() + to_add.size());
  for (const uint16_t id : to_add) rules_.push_back(RuleGroup{.sources = {id}});
  markMutated();
  return to_add.size();
}

bool RuleModel::removeRule(size_t row) {
  if (row >= rules_.size()) return false;
  pushUndoSnapshot();
  rules_.erase(rules_.begin() + static_cast<ptrdiff_t>(row));
  markMutated();
  return true;
}

std::optional<size_t> RuleModel::duplicateRow(size_t row) {
  if (row >= rules_.size()) return std::nullopt;
  pushUndoSnapshot();
  RuleGroup copy = rules_[row];
  const size_t inserted = row + 1u;
  rules_.insert(rules_.begin() + static_cast<ptrdiff_t>(inserted), std::move(copy));
  markMutated();
  return inserted;
}

bool RuleModel::removeSource(size_t row, size_t source_index) {
  if (row >= rules_.size() || source_index >= rules_[row].sources.size()) return false;
  pushUndoSnapshot();
  rules_[row].sources.erase(rules_[row].sources.begin() +
                            static_cast<ptrdiff_t>(source_index));
  eraseRowIfEmpty(row);
  markMutated();
  return true;
}

bool RuleModel::removeTarget(size_t row, size_t target_index) {
  if (row >= rules_.size() || target_index >= rules_[row].targets.size()) return false;
  pushUndoSnapshot();
  rules_[row].targets.erase(rules_[row].targets.begin() +
                            static_cast<ptrdiff_t>(target_index));
  eraseRowIfEmpty(row);
  markMutated();
  return true;
}

bool RuleModel::toggleRuleRemoval(size_t row) {
  if (row >= rules_.size()) return false;
  pushUndoSnapshot();
  rules_[row].remove = !rules_[row].remove;
  markMutated();
  return true;
}

bool RuleModel::setRuleAction(size_t row, RuleAction action, bool remove) {
  if (row >= rules_.size()) return false;
  RuleGroup &group = rules_[row];
  if (group.action == action && group.remove == remove) return false;
  pushUndoSnapshot();
  group.action = action;
  group.remove = remove;
  markMutated();
  return true;
}

bool RuleModel::cycleRuleAction(size_t row) {
  if (row >= rules_.size()) return false;
  pushUndoSnapshot();
  RuleGroup &group = rules_[row];
  if (group.remove) {
    group.remove = false;
    group.action = RuleAction::Replace;
  } else if (group.action == RuleAction::Replace) {
    group.action = RuleAction::Add;
  } else {
    group.remove = true;
    group.action = RuleAction::Replace;
  }
  markMutated();
  return true;
}

bool RuleModel::applyTargetProbabilitiesImpl(
    size_t row, std::span<const int32_t> probabilities, bool record_undo) {
  if (row >= rules_.size() || probabilities.size() != rules_[row].targets.size()) {
    return false;
  }

  auto &targets = rules_[row].targets;
  std::vector<int32_t> clamped(probabilities.size(), 0);
  int32_t running_sum = 0;
  bool changed = false;
  for (size_t i = 0; i < probabilities.size(); ++i) {
    clamped[i] = std::clamp<int32_t>(
        probabilities[i], 0, std::max<int32_t>(0, kChanceMax - running_sum));
    running_sum += clamped[i];
    changed = changed || (clamped[i] != targets[i].probability);
  }
  if (!changed) return false;

  if (record_undo) pushUndoSnapshot();
  for (size_t i = 0; i < targets.size(); ++i) targets[i].probability = clamped[i];
  markMutated();
  return true;
}

bool RuleModel::setTargetProbabilities(size_t row,
                                       std::span<const int32_t> probabilities) {
  return applyTargetProbabilitiesImpl(row, probabilities, true);
}

bool RuleModel::setTargetProbabilitiesWithoutUndo(
    size_t row, std::span<const int32_t> probabilities) {
  return applyTargetProbabilitiesImpl(row, probabilities, false);
}

bool RuleModel::distributeEvenly(size_t row) {
  if (row >= rules_.size() || rules_[row].targets.empty()) return false;
  return setTargetProbabilities(
      row, computeEvenProbabilities(rules_[row].targets.size()));
}

bool RuleModel::distributeEvenly(size_t row,
                                 std::span<const uint8_t> locked_flags) {
  if (row >= rules_.size() || rules_[row].targets.empty()) return false;
  const auto current_probs = extractRowProbabilities(rules_[row].targets);
  return setTargetProbabilities(
      row, distributeEvenlyWithLocks(current_probs.size(), locked_flags,
                                     current_probs));
}

bool RuleModel::rebalanceWithLocks(size_t row, size_t edited_idx,
                                   int32_t new_prob,
                                   std::span<const uint8_t> locked_flags,
                                   bool push_undo) {
  if (row >= rules_.size() || edited_idx >= rules_[row].targets.size()) {
    return false;
  }
  const auto current_probs = extractRowProbabilities(rules_[row].targets);
  const auto next_probs = rebalanceWithLocks(
      current_probs, edited_idx, new_prob, locked_flags,
      ProbabilityRebalanceMode::FillBudget);
  return applyTargetProbabilitiesImpl(row, next_probs, push_undo);
}

bool RuleModel::rebalanceWithLocks(size_t row, size_t edited_idx,
                                   int32_t new_prob, uint64_t locked_mask,
                                   bool push_undo) {
  if (row >= rules_.size() || edited_idx >= rules_[row].targets.size()) {
    return false;
  }
  const size_t n = rules_[row].targets.size();
  std::vector<uint8_t> locked_flags(n, 0u);
  const size_t mask_bits = std::min<size_t>(n, 64u);
  for (size_t i = 0u; i < mask_bits; ++i) {
    locked_flags[i] = (((locked_mask >> i) & 1ULL) != 0ULL) ? uint8_t{1u}
                                                            : uint8_t{0u};
  }
  return rebalanceWithLocks(row, edited_idx, new_prob,
                            std::span<const uint8_t>(locked_flags), push_undo);
}

void RuleModel::placeNewTargets(size_t row, size_t new_count) {
  if (row >= rules_.size() || new_count == 0u ||
      new_count > rules_[row].targets.size()) {
    return;
  }
  auto &targets = rules_[row].targets;
  const size_t existing_count = targets.size() - new_count;
  int32_t existing_sum = 0;
  for (size_t i = 0; i < existing_count; ++i) {
    existing_sum += std::max<int32_t>(0, targets[i].probability);
  }

  const int32_t free_budget = kChanceMax - existing_sum;
  if (existing_count == 0u || free_budget <= 0) {
    const auto even = computeEvenProbabilities(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) targets[i].probability = even[i];
  } else {
    const auto split =
        RuleProbabilityMath::distributeBudgetEvenly(new_count, free_budget);
    for (size_t k = 0; k < new_count; ++k) {
      targets[existing_count + k].probability = split[k];
    }
  }
  markMutated();
}

ExternalDropResult
RuleModel::applyExternalDrop(const ExternalDropRequest &request) {
  const auto valid_ids = collectUniqueNonZeroIds(request.item_ids);
  if (valid_ids.empty()) return {};

  if (request.zone == DropZone::NewRule) {
    const size_t first_row = rules_.size();
    if (addRulesWithSources(valid_ids) > 0u) {
      return {.mutated = true, .focus_row = first_row};
    }
    return {.mutated = false, .focus_row = findSourceRow(valid_ids.front())};
  }
  if (request.row >= rules_.size()) return {};

  if (request.zone == DropZone::Source) {
    std::vector<uint16_t> new_sources;
    for (const uint16_t id : valid_ids) {
      if (!findSourceRow(id).has_value()) new_sources.push_back(id);
    }
    if (new_sources.empty()) {
      return {.mutated = false, .focus_row = findSourceRow(valid_ids.front())};
    }
    pushUndoSnapshot();
    auto &sources = rules_[request.row].sources;
    sources.insert(sources.end(), new_sources.begin(), new_sources.end());
    markMutated();
    return {.mutated = true, .focus_row = request.row};
  }

  RuleGroup &group = rules_[request.row];
  if (group.remove) return {.mutated = false, .focus_row = request.row};

  // Single-slot replacement is reserved strictly for 1-item drops; multi-item
  // drops ignore replace_target_index and append all unique items cleanly.
  const bool replace_single_slot =
      valid_ids.size() == 1u && request.replace_target_index.has_value() &&
      *request.replace_target_index < group.targets.size();
  const auto ignore_slot =
      replace_single_slot ? request.replace_target_index : std::nullopt;
  const bool will_replace =
      replace_single_slot &&
      !hasTargetId(group.targets, valid_ids.front(), ignore_slot) &&
      group.targets[*ignore_slot].id != valid_ids.front();

  std::vector<uint16_t> to_append;
  if (!replace_single_slot) {
    for (const uint16_t id : valid_ids) {
      if (!hasTargetId(group.targets, id)) {
        to_append.push_back(id);
      }
    }
  }
  if (!will_replace && to_append.empty()) {
    return {.mutated = false, .focus_row = request.row};
  }

  pushUndoSnapshot();
  if (will_replace) group.targets[*ignore_slot].id = valid_ids.front();
  for (const uint16_t id : to_append) {
    group.targets.push_back(ReplacementTarget{.id = id, .probability = 0});
  }
  if (!to_append.empty()) placeNewTargets(request.row, to_append.size());
  else markMutated();
  return {.mutated = true, .focus_row = request.row};
}

bool RuleModel::moveCell(const CellMoveRequest &request) {
  if (request.from_row >= rules_.size()) return false;

  if (request.from_column == CellColumn::Source) {
    if (request.from_index >= rules_[request.from_row].sources.size()) return false;
    const uint16_t item_id = rules_[request.from_row].sources[request.from_index];

    if (request.to_zone == DropZone::NewRule) {
      if (rules_.size() == 1u && rules_[0].sources.size() == 1u &&
          rules_[0].targets.empty()) {
        return false;
      }
      pushUndoSnapshot();
      auto &src = rules_[request.from_row].sources;
      src.erase(src.begin() + static_cast<ptrdiff_t>(request.from_index));
      eraseRowIfEmpty(request.from_row);
      rules_.push_back(RuleGroup{.sources = {item_id}});
      markMutated();
      return true;
    }

    if (request.to_zone != DropZone::Source || request.to_row >= rules_.size() ||
        request.to_row == request.from_row ||
        countSource(request.to_row, item_id) > 0u) {
      return false;
    }
    pushUndoSnapshot();
    auto &from_src = rules_[request.from_row].sources;
    from_src.erase(from_src.begin() + static_cast<ptrdiff_t>(request.from_index));
    const bool erased = from_src.empty() && rules_[request.from_row].targets.empty();
    size_t dest_row = request.to_row;
    if (erased) {
      rules_.erase(rules_.begin() + static_cast<ptrdiff_t>(request.from_row));
      if (request.from_row < dest_row) --dest_row;
    }
    rules_[dest_row].sources.push_back(item_id);
    markMutated();
    return true;
  }

  // CellColumn::Target
  if (request.from_index >= rules_[request.from_row].targets.size() ||
      request.to_zone != DropZone::Target || request.to_row >= rules_.size() ||
      rules_[request.to_row].remove) {
    return false;
  }
  if (request.to_row == request.from_row) {
    if (!request.replace_target_index ||
        *request.replace_target_index >= rules_[request.from_row].targets.size() ||
        *request.replace_target_index == request.from_index) {
      return false;
    }
    pushUndoSnapshot();
    std::swap(rules_[request.from_row].targets[request.from_index],
              rules_[request.from_row].targets[*request.replace_target_index]);
    markMutated();
    return true;
  }

  ReplacementTarget moved = rules_[request.from_row].targets[request.from_index];
  const auto &dest_before = rules_[request.to_row].targets;
  const bool replace_slot = request.replace_target_index.has_value() &&
                            *request.replace_target_index < dest_before.size();
  if (hasTargetId(dest_before, moved.id,
                  replace_slot ? request.replace_target_index : std::nullopt)) {
    return false;
  }

  pushUndoSnapshot();
  auto &from_tgt = rules_[request.from_row].targets;
  from_tgt.erase(from_tgt.begin() + static_cast<ptrdiff_t>(request.from_index));
  const bool erased = rules_[request.from_row].sources.empty() && from_tgt.empty();
  size_t dest_row = request.to_row;
  if (erased) {
    rules_.erase(rules_.begin() + static_cast<ptrdiff_t>(request.from_row));
    if (request.from_row < dest_row) --dest_row;
  }

  auto &dest_tgt = rules_[dest_row].targets;
  int32_t others_sum = 0;
  for (size_t i = 0; i < dest_tgt.size(); ++i) {
    if (!replace_slot || i != *request.replace_target_index) {
      others_sum += std::max<int32_t>(0, dest_tgt[i].probability);
    }
  }
  moved.probability =
      std::clamp<int32_t>(moved.probability, 0, std::max<int32_t>(0, kChanceMax - others_sum));
  if (replace_slot) dest_tgt[*request.replace_target_index] = moved;
  else dest_tgt.push_back(moved);
  markMutated();
  return true;
}

void RuleModel::clear() {
  if (rules_.empty()) return;
  pushUndoSnapshot();
  rules_.clear();
  markMutated();
}

// === Queries & Static Helpers ===

std::optional<size_t> RuleModel::findSourceRow(uint16_t source_id) const noexcept {
  for (size_t r = 0; r < rules_.size(); ++r) {
    if (std::find(rules_[r].sources.begin(), rules_[r].sources.end(), source_id) !=
        rules_[r].sources.end()) {
      return r;
    }
  }
  return std::nullopt;
}

size_t RuleModel::countSource(size_t row, uint16_t source_id) const noexcept {
  if (row >= rules_.size()) return 0u;
  return static_cast<size_t>(
      std::count(rules_[row].sources.begin(), rules_[row].sources.end(), source_id));
}

std::vector<int32_t>
RuleModel::computeHamiltonPercentages(std::span<const uint64_t> weights) {
  return RuleProbabilityMath::computeHamiltonPercentages(weights);
}

std::vector<int32_t> RuleModel::computeEvenProbabilities(size_t count) {
  return RuleProbabilityMath::computeEvenProbabilities(count);
}

std::vector<int32_t> RuleModel::distributeEvenlyWithLocks(
    size_t count, std::span<const uint8_t> locked_flags,
    std::span<const int32_t> current_probs) {
  return RuleProbabilityMath::distributeEvenlyWithLocks(count, locked_flags,
                                                        current_probs);
}

std::vector<int32_t> RuleModel::rebalanceWithLocks(
    std::span<const int32_t> current_probs, size_t edited_index,
    int32_t desired_value, std::span<const uint8_t> locked_flags,
    ProbabilityRebalanceMode mode) {
  return RuleProbabilityMath::rebalanceWithLocks(
      current_probs, edited_index, desired_value, locked_flags, mode);
}

std::vector<int32_t> RuleModel::fillRemainingWithLocks(
    std::span<const int32_t> current_probs,
    std::span<const uint8_t> locked_flags) {
  return RuleProbabilityMath::fillRemainingWithLocks(current_probs,
                                                     locked_flags);
}

std::vector<int32_t> RuleModel::normalizeProbabilitiesTo100(
    std::span<const int32_t> current_probs) {
  return RuleProbabilityMath::normalizeProbabilitiesTo100(current_probs);
}

std::vector<int32_t> RuleModel::clampProbabilitiesToBudget(
    std::span<const int32_t> current_probs) {
  return RuleProbabilityMath::clampProbabilitiesToBudget(current_probs);
}

std::vector<ReplacementRule>
RuleModel::expandRuleGroups(std::span<const RuleGroup> groups) {
  std::vector<ReplacementRule> expanded;
  for (size_t row = 0; row < groups.size(); ++row) {
    const RuleGroup &group = groups[row];
    if (group.sources.empty() || (!group.remove && group.targets.empty())) continue;
    for (const uint16_t src : group.sources) {
      if (src == 0u) continue;
      expanded.push_back(ReplacementRule{
          .from_id = src,
          .targets = group.targets,
          .action = group.action,
          .remove = group.remove,
          .source_row = row,
      });
    }
  }
  return expanded;
}

std::vector<RuleRowTelemetry>
RuleModel::computeRowDiagnostics(std::span<const RuleGroup> groups,
                                 const Domain::ItemDefinitionStore *item_store) {
  std::vector<RuleRowTelemetry> telemetry(groups.size());
  std::vector<bool> row_complete(groups.size(), false);
  std::unordered_map<uint16_t, std::vector<size_t>> rows_by_source;

  for (size_t r = 0; r < groups.size(); ++r) {
    const RuleGroup &group = groups[r];
    RuleRowTelemetry &row = telemetry[r];
    row.row_index = r;

    const bool incomplete =
        !hasAnyNonZeroSource(group) || (!group.remove && group.targets.empty());
    row_complete[r] = !incomplete;
    if (incomplete) row.flags |= RuleDiagnosticFlags::IncompleteRule;

    if (!group.remove && !group.targets.empty()) {
      int64_t prob_sum = 0;
      for (const ReplacementTarget &t : group.targets) {
        if (t.id != 0u && t.probability > 0) prob_sum += t.probability;
      }
      if (prob_sum <= 0) row.flags |= RuleDiagnosticFlags::ZeroProbability;
    }

    std::unordered_set<uint16_t> seen_in_row;
    for (const uint16_t src : group.sources) {
      if (src == 0u) continue;
      if (!seen_in_row.insert(src).second) {
        row.flags |= RuleDiagnosticFlags::DuplicateSource;
        if (!row.duplicate_with_row.has_value()) row.duplicate_with_row = r;
        continue;
      }
      rows_by_source[src].push_back(r);
    }

    if (item_store != nullptr && !group.remove) {
      const bool mismatch =
          (group.action == RuleAction::Replace &&
           hasGroundMismatch(group, *item_store)) ||
          (group.action == RuleAction::Add &&
           hasGroundAddTarget(group, *item_store));
      if (mismatch) {
        row.ground_mismatch = true;
        row.flags |= RuleDiagnosticFlags::GroundMismatch;
      }
    }
  }

  for (const auto &[src_id, rows] : rows_by_source) {
    (void)src_id;
    if (rows.size() < 2u) continue;
    std::optional<size_t> last_complete;
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
      if (row_complete[*it]) {
        last_complete = *it;
        break;
      }
    }
    for (size_t i = 0; i < rows.size(); ++i) {
      RuleRowTelemetry &row = telemetry[rows[i]];
      row.flags |= RuleDiagnosticFlags::DuplicateSource;
      if (last_complete && rows[i] < *last_complete) {
        row.flags |= RuleDiagnosticFlags::ShadowedSource;
        if (!row.duplicate_with_row.has_value()) {
          row.duplicate_with_row = *last_complete;
        }
      } else if (!row.duplicate_with_row.has_value()) {
        row.duplicate_with_row = (i > 0u ? rows[i - 1u] : rows[1u]);
      }
    }
  }
  return telemetry;
}

void RuleModel::eraseRowIfEmpty(size_t row) {
  if (row < rules_.size() && rules_[row].sources.empty() &&
      rules_[row].targets.empty()) {
    rules_.erase(rules_.begin() + static_cast<ptrdiff_t>(row));
  }
}

} // namespace MapEditor::Services::Replace
