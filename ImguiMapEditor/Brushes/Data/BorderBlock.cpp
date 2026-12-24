/**
 * @file BorderBlock.cpp
 * @brief Implementation of BorderBlock weighted selection.
 */

#include "BorderBlock.h"

#include "Brushes/Behaviors/WeightedSelection.h"

namespace MapEditor::Brushes {

void BorderBlock::addItem(EdgeType edge, uint32_t itemId, uint32_t chance) {
  auto idx = static_cast<size_t>(edge);
  if (idx < kEdgeTypeCount) {
    items_[idx].emplace_back(itemId, chance);
    if (firstItemId_ == 0 && itemId != 0) {
      firstItemId_ = itemId;
    }
  }
}

bool BorderBlock::hasItemsFor(EdgeType edge) const {
  auto idx = static_cast<size_t>(edge);
  return idx < kEdgeTypeCount && !items_[idx].empty();
}

uint32_t BorderBlock::getRandomItem(EdgeType edge, std::mt19937 &rng) const {
  auto idx = static_cast<size_t>(edge);
  if (idx >= kEdgeTypeCount || items_[idx].empty()) {
    return 0;
  }

  const auto &edgeItems = items_[idx];

  // Calculate total weight
  uint32_t totalWeight = 0;
  for (const auto &[itemId, chance] : edgeItems) {
    totalWeight += chance;
  }

  if (totalWeight == 0) {
    return edgeItems.front().first;
  }

  std::vector<uint32_t> weights;
  weights.reserve(edgeItems.size());
  for (const auto &[_, chance] : edgeItems) {
    weights.push_back(chance);
  }

  const auto selected = WeightedSelection::select(rng, weights);
  return selected ? edgeItems[*selected].first : edgeItems.front().first;
}

uint32_t BorderBlock::getPrimaryItem(EdgeType edge) const {
  auto idx = static_cast<size_t>(edge);
  if (idx >= kEdgeTypeCount || items_[idx].empty()) {
    return 0;
  }

  return items_[idx].front().first;
}

const std::vector<std::pair<uint32_t, uint32_t>> &
BorderBlock::getItems(EdgeType edge) const {
  static const std::vector<std::pair<uint32_t, uint32_t>> empty;
  auto idx = static_cast<size_t>(edge);
  return idx < kEdgeTypeCount ? items_[idx] : empty;
}

void BorderBlock::addSpecificCase(SpecificCaseBlock specificCase) {
  specificCases_.push_back(std::move(specificCase));
}

void SpecificCaseBlock::addMatchItem(uint32_t itemId) {
  if (itemId != 0) {
    itemsToMatch_.push_back(itemId);
    itemConditions_.push_back(ItemCondition{{itemId}});
  }
}

void SpecificCaseBlock::addMatchBorderVariants(
    std::vector<uint32_t> candidateIds) {
  std::erase(candidateIds, 0u);
  if (candidateIds.empty()) {
    return;
  }
  for (uint32_t id : candidateIds) {
    itemsToMatch_.push_back(id);
  }
  itemConditions_.push_back(ItemCondition{std::move(candidateIds)});
}

void SpecificCaseBlock::addMatchGroup(uint32_t matchGroup, EdgeType alignment) {
  if (matchGroup != 0 && alignment != EdgeType::None) {
    groupConditions_.push_back(GroupCondition{matchGroup, alignment});
  }
}

void SpecificCaseBlock::setMatchGroup(uint32_t matchGroup, EdgeType alignment) {
  groupConditions_.clear();
  addMatchGroup(matchGroup, alignment);
}

void SpecificCaseBlock::addReplaceAction(uint32_t toReplaceId,
                                         uint32_t withId) {
  if (toReplaceId != 0 && withId != 0) {
    replaceActions_.push_back(ReplaceAction{{toReplaceId}, withId});
  }
}

void SpecificCaseBlock::addReplaceBorderAction(
    std::vector<uint32_t> toReplaceIds, uint32_t withId) {
  std::erase(toReplaceIds, 0u);
  if (!toReplaceIds.empty() && withId != 0) {
    replaceActions_.push_back(ReplaceAction{std::move(toReplaceIds), withId});
  }
}

void SpecificCaseBlock::setReplaceAction(uint32_t toReplaceId,
                                         uint32_t withId) {
  replaceActions_.clear();
  addReplaceAction(toReplaceId, withId);
}

} // namespace MapEditor::Brushes
