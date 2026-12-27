#pragma once

#include "Services/Replace/RuleModel.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Services::Replace {

/**
 * Pure stateless probability distribution and lock-aware rebalancing helpers
 * shared across RuleModel, BrushAutoMatcher, BrushWeightExtractor, and Replace
 * Tool chance editors.
 */
class RuleProbabilityMath {
public:
  RuleProbabilityMath() = delete;

  [[nodiscard]] static std::vector<int32_t>
  distributeBudgetEvenly(size_t count, int32_t budget);

  [[nodiscard]] static std::vector<int32_t>
  distributeBudgetByWeights(std::span<const uint64_t> weights, int32_t budget);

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
};

} // namespace MapEditor::Services::Replace
