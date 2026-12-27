#include "Services/Replace/BrushWeightExtractor.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Services/Replace/RuleModel.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::Services::Replace {
namespace {

using namespace Brushes;

template <typename IdT>
[[nodiscard]] std::optional<std::vector<int32_t>>
tryExtractBucketWeights(std::span<const uint16_t> target_ids,
                        std::span<const std::pair<IdT, uint32_t>> bucket) {
  if (target_ids.empty() || bucket.empty()) {
    return std::nullopt;
  }

  std::unordered_map<uint16_t, uint64_t> weight_by_id;
  weight_by_id.reserve(bucket.size());
  for (const auto &[raw_id, weight] : bucket) {
    const uint32_t wide_id = static_cast<uint32_t>(raw_id);
    if (wide_id > 0u && wide_id <= 0xFFFFu) {
      weight_by_id[static_cast<uint16_t>(wide_id)] += weight;
    }
  }

  std::vector<uint64_t> matched_weights;
  matched_weights.reserve(target_ids.size());
  for (const uint16_t id : target_ids) {
    const auto it = weight_by_id.find(id);
    if (it == weight_by_id.end()) {
      return std::nullopt;
    }
    matched_weights.push_back(it->second);
  }
  return RuleModel::computeHamiltonPercentages(matched_weights);
}

[[nodiscard]] std::optional<std::vector<int32_t>>
tryExtractBorderBlockWeights(std::span<const uint16_t> target_ids,
                             const BorderBlock &block) {
  for (size_t e = 1u; e < BorderBlock::kEdgeTypeCount; ++e) {
    const auto edge = static_cast<EdgeType>(e);
    if (auto result = tryExtractBucketWeights(target_ids,
                                              std::span(block.getItems(edge)))) {
      return result;
    }
  }
  return std::nullopt;
}

template <typename ArrayT>
[[nodiscard]] std::optional<std::vector<int32_t>>
tryExtractSlotArrayWeights(std::span<const uint16_t> target_ids,
                           const ArrayT &buckets, size_t start_index) {
  for (size_t i = start_index; i < buckets.size(); ++i) {
    if (auto result =
            tryExtractBucketWeights(target_ids, std::span(buckets[i]))) {
      return result;
    }
  }
  return std::nullopt;
}

} // namespace

std::vector<std::pair<uint16_t, uint32_t>>
BrushWeightExtractor::collectDoodadSingles(const DoodadBrush &doodad,
                                           bool *has_composites) {
  std::vector<std::pair<uint16_t, uint32_t>> singles;
  if (has_composites) {
    *has_composites = false;
  }
  for (const auto &alt : doodad.getAlternatives()) {
    if (has_composites && !alt.getComposites().empty()) {
      *has_composites = true;
    }
    for (const auto &single : alt.getSingleItems()) {
      if (single.itemId > 0u && single.itemId <= 0xFFFFu) {
        singles.emplace_back(static_cast<uint16_t>(single.itemId),
                             single.chance);
      }
    }
  }
  return singles;
}

std::optional<std::vector<int32_t>>
BrushWeightExtractor::extractFromBrush(std::span<const uint16_t> target_ids,
                                       const IBrush &brush) {
  if (const auto *ground = asBrush<GroundBrush>(&brush)) {
    if (auto result = tryExtractBucketWeights(
            target_ids, std::span(ground->getGroundItems()))) {
      return result;
    }
    for (const auto &rule : ground->getBorderRules()) {
      if (auto result = tryExtractBorderBlockWeights(target_ids, rule.block)) {
        return result;
      }
    }
    if (const auto &optional_border = ground->getOptionalBorder()) {
      return tryExtractBorderBlockWeights(target_ids, *optional_border);
    }
    return std::nullopt;
  }

  if (const auto *wall = asBrush<WallBrush>(&brush)) {
    for (const auto &node : wall->getWallNodes()) {
      if (auto result =
              tryExtractBucketWeights(target_ids, std::span(node.getItems()))) {
        return result;
      }
    }
    return std::nullopt;
  }

  if (const auto *carpet = asBrush<CarpetBrush>(&brush)) {
    return tryExtractSlotArrayWeights(target_ids, carpet->getItemsByEdge(), 1u);
  }

  if (const auto *table = asBrush<TableBrush>(&brush)) {
    return tryExtractSlotArrayWeights(target_ids, table->getItemsByAlign(), 0u);
  }

  if (const auto *border = asBrush<BorderBrush>(&brush)) {
    return tryExtractSlotArrayWeights(target_ids, border->getItemsByEdge(), 1u);
  }

  if (const auto *doodad = asBrush<DoodadBrush>(&brush)) {
    const auto singles = collectDoodadSingles(*doodad);
    return tryExtractBucketWeights(target_ids, std::span(singles));
  }

  return std::nullopt;
}

std::optional<std::vector<int32_t>>
BrushWeightExtractor::extractForTargets(std::span<const uint16_t> target_ids,
                                        const BrushRegistry *brush_registry) {
  if (target_ids.empty() || !brush_registry) {
    return std::nullopt;
  }
  if (std::ranges::any_of(target_ids,
                          [](uint16_t id) noexcept { return id == 0u; })) {
    return std::nullopt;
  }

  const uint16_t first_id = target_ids.front();
  std::unordered_set<const IBrush *> checked;
  auto tryBrush = [&](const IBrush *brush) -> std::optional<std::vector<int32_t>> {
    if (!brush || !checked.insert(brush).second) {
      return std::nullopt;
    }
    return extractFromBrush(target_ids, *brush);
  };

  for (const IBrush *brush :
       brush_registry->getRegisteredBrushesForItem(first_id)) {
    if (auto weights = tryBrush(brush)) {
      return weights;
    }
  }

  if (const auto *meta = brush_registry->getBorderItemMetadata(first_id);
      meta && meta->primaryTemplateId != 0u) {
    if (auto weights =
            tryBrush(brush_registry->getBorderBrush(meta->primaryTemplateId))) {
      return weights;
    }
  }

  for (const IBrush *brush : brush_registry->getAllBrushes()) {
    if (asBrush<BorderBrush>(brush)) {
      if (auto weights = tryBrush(brush)) {
        return weights;
      }
    }
  }

  return std::nullopt;
}

} // namespace MapEditor::Services::Replace
