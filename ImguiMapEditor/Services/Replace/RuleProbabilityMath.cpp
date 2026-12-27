#include "Services/Replace/RuleProbabilityMath.h"

#include "Domain/Replace/ReplaceTypes.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Services::Replace {
namespace {

using Domain::Replace::kChanceMax;

[[nodiscard]] bool isSlotLocked(std::span<const uint8_t> locked_flags,
                                size_t idx) noexcept {
  return idx < locked_flags.size() && locked_flags[idx] != 0u;
}

} // namespace

std::vector<int32_t>
RuleProbabilityMath::distributeBudgetEvenly(size_t count, int32_t budget) {
  if (count == 0u) {
    return {};
  }
  const int32_t safe_budget = std::max<int32_t>(0, budget);
  std::vector<int32_t> result(count, 0);
  if (safe_budget == 0) {
    return result;
  }
  const double step =
      static_cast<double>(safe_budget) / static_cast<double>(count);
  int32_t prev = 0;
  for (size_t i = 0u; i < count; ++i) {
    const int32_t curr =
        static_cast<int32_t>(std::lround(static_cast<double>(i + 1u) * step));
    result[i] = std::max<int32_t>(0, curr - prev);
    prev = curr;
  }
  return result;
}

std::vector<int32_t>
RuleProbabilityMath::distributeBudgetByWeights(std::span<const uint64_t> weights,
                                               int32_t budget) {
  const size_t n = weights.size();
  if (n == 0u) {
    return {};
  }
  const int32_t safe_budget = std::max<int32_t>(0, budget);
  if (safe_budget == 0) {
    return std::vector<int32_t>(n, 0);
  }
  if (n == 1u) {
    return {safe_budget};
  }

  uint64_t total = 0u;
  for (const uint64_t w : weights) {
    total += w;
  }
  const bool all_zero = (total == 0u);
  const uint64_t denom = all_zero ? static_cast<uint64_t>(n) : total;

  // Largest-remainder (Hamilton) distribution guarantees exact sum == budget
  // and ensures zero-weight slots never absorb rounding remainder when
  // positive weights exist.
  std::vector<int32_t> result(n, 0);
  std::vector<uint64_t> remainders(n, 0u);
  std::vector<size_t> rem_indices;
  rem_indices.reserve(n);

  int32_t assigned = 0;
  for (size_t i = 0u; i < n; ++i) {
    const uint64_t w = all_zero ? 1u : weights[i];
    if (w == 0u) {
      continue;
    }
    const uint64_t scaled = w * static_cast<uint64_t>(safe_budget);
    result[i] = static_cast<int32_t>(scaled / denom);
    remainders[i] = scaled % denom;
    assigned += result[i];
    if (remainders[i] > 0u) {
      rem_indices.push_back(i);
    }
  }

  if (const int32_t leftover = safe_budget - assigned; leftover > 0) {
    std::stable_sort(rem_indices.begin(), rem_indices.end(),
                     [&](size_t a, size_t b) noexcept {
                       return remainders[a] > remainders[b];
                     });
    const size_t extra =
        std::min(static_cast<size_t>(leftover), rem_indices.size());
    for (size_t i = 0u; i < extra; ++i) {
      result[rem_indices[i]] += 1;
    }
  }
  return result;
}

std::vector<int32_t> RuleProbabilityMath::computeHamiltonPercentages(
    std::span<const uint64_t> weights) {
  return distributeBudgetByWeights(weights, kChanceMax);
}

std::vector<int32_t>
RuleProbabilityMath::computeEvenProbabilities(size_t count) {
  return distributeBudgetEvenly(count, kChanceMax);
}

std::vector<int32_t> RuleProbabilityMath::distributeEvenlyWithLocks(
    size_t count, std::span<const uint8_t> locked_flags,
    std::span<const int32_t> current_probs) {
  if (count == 0u) {
    return {};
  }

  std::vector<int32_t> result(count, 0);
  std::vector<size_t> unlocked_indices;
  unlocked_indices.reserve(count);

  int32_t locked_sum = 0;
  for (size_t i = 0u; i < count; ++i) {
    if (isSlotLocked(locked_flags, i)) {
      const int32_t raw =
          (i < current_probs.size()) ? current_probs[i] : int32_t{0};
      const int32_t clamped = std::clamp<int32_t>(
          raw, 0, std::max<int32_t>(0, kChanceMax - locked_sum));
      result[i] = clamped;
      locked_sum += clamped;
    } else {
      unlocked_indices.push_back(i);
    }
  }

  if (unlocked_indices.empty()) {
    return result;
  }

  const int32_t budget = std::max<int32_t>(0, kChanceMax - locked_sum);
  const int32_t m = static_cast<int32_t>(unlocked_indices.size());
  const int32_t base = budget / m;
  const int32_t rem = budget % m;
  for (size_t k = 0u; k < unlocked_indices.size(); ++k) {
    result[unlocked_indices[k]] =
        base + (static_cast<int32_t>(k) < rem ? 1 : 0);
  }
  return result;
}

std::vector<int32_t> RuleProbabilityMath::rebalanceWithLocks(
    std::span<const int32_t> current_probs, size_t edited_index,
    int32_t desired_value, std::span<const uint8_t> locked_flags,
    ProbabilityRebalanceMode mode) {
  const size_t n = current_probs.size();
  std::vector<int32_t> result(n, 0);
  if (n == 0u) {
    return result;
  }

  int32_t locked_sum = 0;
  int32_t unlocked_others_sum = 0;
  std::vector<size_t> unlocked_indices;
  std::vector<uint64_t> unlocked_weights;
  unlocked_indices.reserve(n);
  unlocked_weights.reserve(n);

  for (size_t i = 0u; i < n; ++i) {
    const int32_t p = std::clamp<int32_t>(current_probs[i], 0, kChanceMax);
    result[i] = p;
    if (i == edited_index) {
      continue;
    }
    if (isSlotLocked(locked_flags, i)) {
      const int32_t capped =
          std::min(p, std::max<int32_t>(0, kChanceMax - locked_sum));
      result[i] = capped;
      locked_sum += capped;
    } else {
      unlocked_others_sum += p;
      unlocked_indices.push_back(i);
      unlocked_weights.push_back(static_cast<uint64_t>(p));
    }
  }

  if (edited_index >= n) {
    return result;
  }

  const int32_t clamped_edited = std::clamp<int32_t>(
      desired_value, 0, std::max<int32_t>(0, kChanceMax - locked_sum));
  result[edited_index] = clamped_edited;

  const int32_t avail_unlocked =
      std::max<int32_t>(0, kChanceMax - locked_sum - clamped_edited);
  const bool should_redistribute =
      !unlocked_indices.empty() &&
      (mode == ProbabilityRebalanceMode::FillBudget ||
       unlocked_others_sum > avail_unlocked);
  if (should_redistribute) {
    const auto distributed =
        distributeBudgetByWeights(unlocked_weights, avail_unlocked);
    for (size_t k = 0u; k < unlocked_indices.size(); ++k) {
      result[unlocked_indices[k]] = distributed[k];
    }
  }
  return result;
}

std::vector<int32_t> RuleProbabilityMath::fillRemainingWithLocks(
    std::span<const int32_t> current_probs,
    std::span<const uint8_t> locked_flags) {
  const size_t n = current_probs.size();
  if (n == 0u) {
    return {};
  }

  std::vector<int32_t> result(n, 0);
  std::vector<size_t> unlocked_indices;
  std::vector<uint64_t> unlocked_weights;
  unlocked_indices.reserve(n);
  unlocked_weights.reserve(n);

  int32_t locked_sum = 0;
  for (size_t i = 0u; i < n; ++i) {
    const int32_t p = std::clamp<int32_t>(current_probs[i], 0, kChanceMax);
    if (isSlotLocked(locked_flags, i)) {
      const int32_t capped =
          std::min(p, std::max<int32_t>(0, kChanceMax - locked_sum));
      result[i] = capped;
      locked_sum += capped;
    } else {
      result[i] = p;
      unlocked_indices.push_back(i);
      unlocked_weights.push_back(static_cast<uint64_t>(p));
    }
  }

  if (unlocked_indices.empty()) {
    return result;
  }

  const int32_t budget = std::max<int32_t>(0, kChanceMax - locked_sum);
  const auto distributed = distributeBudgetByWeights(unlocked_weights, budget);
  for (size_t k = 0u; k < unlocked_indices.size(); ++k) {
    result[unlocked_indices[k]] = distributed[k];
  }
  return result;
}

std::vector<int32_t> RuleProbabilityMath::normalizeProbabilitiesTo100(
    std::span<const int32_t> current_probs) {
  if (current_probs.empty()) {
    return {};
  }
  std::vector<uint64_t> weights;
  weights.reserve(current_probs.size());
  for (const int32_t p : current_probs) {
    weights.push_back(static_cast<uint64_t>(std::max<int32_t>(0, p)));
  }
  return computeHamiltonPercentages(weights);
}

std::vector<int32_t> RuleProbabilityMath::clampProbabilitiesToBudget(
    std::span<const int32_t> current_probs) {
  std::vector<int32_t> clamped;
  clamped.reserve(current_probs.size());
  int64_t total = 0;
  for (const int32_t p : current_probs) {
    const int32_t safe = std::max<int32_t>(0, p);
    clamped.push_back(safe);
    total += safe;
  }
  if (total > kChanceMax) {
    return normalizeProbabilitiesTo100(clamped);
  }
  return clamped;
}

} // namespace MapEditor::Services::Replace
