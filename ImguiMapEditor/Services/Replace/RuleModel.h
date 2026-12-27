#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Replace {

enum class DropZone : uint8_t {
  NewRule = 0,
  Source = 1,
  Target = 2,
};

enum class CellColumn : uint8_t {
  Source = 0,
  Target = 1,
};

enum class ProbabilityRebalanceMode : uint8_t {
  FillBudget = 0,        // Always redistribute (100 - locked - edited) across unlocked targets
  ClampOverflowOnly = 1, // Only reduce unlocked targets when total would exceed 100
};

struct ExternalDropRequest {
  DropZone zone = DropZone::NewRule;
  size_t row = 0;
  std::optional<size_t> replace_target_index{};
  std::span<const uint16_t> item_ids;
};

struct ExternalDropResult {
  bool mutated = false;
  std::optional<size_t> focus_row{};
};

struct CellMoveRequest {
  size_t from_row = 0;
  CellColumn from_column = CellColumn::Source;
  size_t from_index = 0;
  DropZone to_zone = DropZone::NewRule;
  size_t to_row = 0;
  std::optional<size_t> replace_target_index{};
};

/**
 * Pure headless state machine for the Replace Tool rule table.
 * Manages RuleGroup rows, probability budgets, drag/move edits,
 * bounded Undo/Redo snapshots (kRuleUndoMaxDepth), and row diagnostics.
 */
class RuleModel {
public:
  RuleModel() = default;

  // === Frozen Public Accessors & Undo/Redo ===

  [[nodiscard]] size_t getRuleCount() const noexcept { return rules_.size(); }

  [[nodiscard]] const Domain::Replace::RuleGroup *
  getRule(size_t row) const noexcept {
    return row < rules_.size() ? &rules_[row] : nullptr;
  }

  [[nodiscard]] Domain::Replace::RuleGroup *getRuleMut(size_t row) noexcept {
    return row < rules_.size() ? &rules_[row] : nullptr;
  }

  [[nodiscard]] const std::vector<Domain::Replace::RuleGroup> &
  getRules() const noexcept {
    return rules_;
  }

  [[nodiscard]] uint64_t getRevision() const noexcept { return revision_; }

  void setRules(std::vector<Domain::Replace::RuleGroup> rules);
  void pushUndoSnapshot();

  [[nodiscard]] bool canUndo() const noexcept { return !undo_stack_.empty(); }
  [[nodiscard]] bool canRedo() const noexcept { return !redo_stack_.empty(); }
  bool undo();
  bool redo();

  void markMutated() noexcept { ++revision_; }

  // === Rule Editing Operations ===

  std::optional<size_t> addRuleWithSource(uint16_t source_id);
  std::optional<size_t> addRuleIfNewSource(uint16_t source_id);
  size_t addRulesWithSources(std::span<const uint16_t> source_ids);

  bool removeRule(size_t row);
  std::optional<size_t> duplicateRow(size_t row);
  bool removeSource(size_t row, size_t source_index);
  bool removeTarget(size_t row, size_t target_index);

  bool toggleRuleRemoval(size_t row);
  bool setRuleAction(size_t row, Domain::Replace::RuleAction action,
                     bool remove = false);
  bool cycleRuleAction(size_t row);

  bool setTargetProbabilities(size_t row,
                              std::span<const int32_t> probabilities);
  bool setTargetProbabilitiesWithoutUndo(
      size_t row, std::span<const int32_t> probabilities);

  bool distributeEvenly(size_t row);
  bool distributeEvenly(size_t row, std::span<const uint8_t> locked_flags);
  bool rebalanceWithLocks(size_t row, size_t edited_idx, int32_t new_prob,
                          std::span<const uint8_t> locked_flags,
                          bool push_undo = true);
  bool rebalanceWithLocks(size_t row, size_t edited_idx, int32_t new_prob,
                          uint64_t locked_mask, bool push_undo = true);
  void placeNewTargets(size_t row, size_t new_count);

  ExternalDropResult applyExternalDrop(const ExternalDropRequest &request);
  bool moveCell(const CellMoveRequest &request);
  void clear();

  // === Queries ===

  [[nodiscard]] std::optional<size_t>
  findSourceRow(uint16_t source_id) const noexcept;
  [[nodiscard]] size_t countSource(size_t row,
                                   uint16_t source_id) const noexcept;

  // === Canonical Probability Math & Static Helpers ===

  [[nodiscard]] static std::vector<int32_t>
  computeHamiltonPercentages(std::span<const uint64_t> weights);

  [[nodiscard]] static std::vector<int32_t>
  computeEvenProbabilities(size_t count);

  [[nodiscard]] static std::vector<int32_t> distributeEvenlyWithLocks(
      size_t count, std::span<const uint8_t> locked_flags = {},
      std::span<const int32_t> current_probs = {});

  [[nodiscard]] static std::vector<int32_t> rebalanceWithLocks(
      std::span<const int32_t> current_probs, size_t edited_index,
      int32_t desired_value, std::span<const uint8_t> locked_flags = {},
      ProbabilityRebalanceMode mode = ProbabilityRebalanceMode::FillBudget);

  [[nodiscard]] static std::vector<int32_t> fillRemainingWithLocks(
      std::span<const int32_t> current_probs,
      std::span<const uint8_t> locked_flags = {});

  [[nodiscard]] static std::vector<int32_t>
  normalizeProbabilitiesTo100(std::span<const int32_t> current_probs);

  [[nodiscard]] static std::vector<int32_t>
  clampProbabilitiesToBudget(std::span<const int32_t> current_probs);

  [[nodiscard]] static std::vector<Domain::Replace::ReplacementRule>
  expandRuleGroups(std::span<const Domain::Replace::RuleGroup> groups);

  [[nodiscard]] static std::vector<Domain::Replace::RuleRowTelemetry>
  computeRowDiagnostics(
      std::span<const Domain::Replace::RuleGroup> groups,
      const Domain::ItemDefinitionStore *item_store = nullptr);

private:
  bool applyTargetProbabilitiesImpl(size_t row,
                                    std::span<const int32_t> probabilities,
                                    bool record_undo);
  void eraseRowIfEmpty(size_t row);

  std::vector<Domain::Replace::RuleGroup> rules_;
  std::deque<std::vector<Domain::Replace::RuleGroup>> undo_stack_;
  std::deque<std::vector<Domain::Replace::RuleGroup>> redo_stack_;
  uint64_t revision_ = 0;
};

} // namespace MapEditor::Services::Replace
