#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Services::Replace {

class RuleModel;

struct BrushAutoMatchContext {
  const Domain::ItemDefinitionStore *item_store = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
};

class BrushAutoMatcher {
public:
  /**
   * Deduplicate weighted (item_id, weight) pairs by summing weights in
   * first-seen order and normalize to integer percentages summing to
   * `Domain::Replace::kChanceMax` (100) using largest-remainder (Hamilton)
   * rounding.
   */
  [[nodiscard]] static std::vector<Domain::Replace::ReplacementTarget>
  normalizeWeightsToPercent(
      std::span<const std::pair<uint16_t, uint32_t>> weighted_items);

  /**
   * Match a single source item ID against a target brush, returning normalized
   * replacement targets (or empty when incompatible / missing equivalent).
   */
  [[nodiscard]] static std::vector<Domain::Replace::ReplacementTarget>
  matchItemToBrush(
      uint16_t source_id, const Brushes::IBrush &target_brush,
      const BrushAutoMatchContext &ctx,
      const Domain::Replace::AutoMatchOptions &options = {},
      std::vector<Domain::Replace::AutoMatchDiagnostic> *diagnostics = nullptr,
      size_t row_index = 0);

  /**
   * Fill all unmatched, non-removed rules in `model` that are compatible with
   * `target_brush`. All matched rules are applied atomically under a single
   * `RuleModel::pushUndoSnapshot()` call.
   */
  static Domain::Replace::AutoMatchReport autoMatchUnmatchedRules(
      RuleModel &model, const Brushes::IBrush &target_brush,
      const BrushAutoMatchContext &ctx,
      const Domain::Replace::AutoMatchOptions &options = {});

  /**
   * Read-only helper for rule chance editors: if every item in `target_ids`
   * belongs to the same weighted brush bucket (ground variants, border edge,
   * wall alignment, carpet edge, table alignment, or doodad singles), return
   * their normalized XML weights aligned 1-to-1 with `target_ids`.
   */
  [[nodiscard]] static std::optional<std::vector<int32_t>>
  extractBrushWeightsForTargets(std::span<const uint16_t> target_ids,
                                const BrushAutoMatchContext &ctx);
};

} // namespace MapEditor::Services::Replace
