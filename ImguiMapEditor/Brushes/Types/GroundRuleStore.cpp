#include "GroundRuleStore.h"

#include "Brushes/BrushRegistry.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <limits>
#include <ranges>

namespace MapEditor::Brushes {

namespace {

void collectBlockOwnedItemIds(const BorderBlock &block,
                              std::unordered_set<uint16_t> &out) {
  auto collect = [&out](uint32_t itemId) {
    if (itemId != 0 && itemId <= std::numeric_limits<uint16_t>::max()) {
      out.insert(static_cast<uint16_t>(itemId));
    }
  };

  for (size_t i = 0; i < BorderBlock::kEdgeTypeCount; ++i) {
    const auto edge = static_cast<EdgeType>(i);
    if (!block.hasItemsFor(edge)) {
      continue;
    }
    for (const auto &[itemId, _] : block.getItems(edge)) {
      collect(itemId);
    }
  }

  // Only register replacement output items (`withId`) as owned by this brush,
  // never foreign `toReplaceIds` that may belong to another GroundBrush.
  for (const auto &specificCase : block.getSpecificCases()) {
    for (const auto &action : specificCase.getReplaceActions()) {
      collect(action.withId);
    }
  }
}

bool blockContainsItem(const BorderBlock &block, uint16_t itemId) noexcept {
  for (size_t i = 0; i < BorderBlock::kEdgeTypeCount; ++i) {
    const auto edge = static_cast<EdgeType>(i);
    if (!block.hasItemsFor(edge)) {
      continue;
    }
    for (const auto &[id, _] : block.getItems(edge)) {
      if (id == itemId) {
        return true;
      }
    }
  }
  for (const auto &specificCase : block.getSpecificCases()) {
    for (const auto &action : specificCase.getReplaceActions()) {
      if (action.withId == itemId) {
        return true;
      }
    }
  }
  return false;
}

bool blockHasItemOnEdge(const BorderBlock &block, uint16_t itemId,
                        EdgeType alignment) noexcept {
  if (!block.hasItemsFor(alignment)) {
    return false;
  }
  for (const auto &[id, _] : block.getItems(alignment)) {
    if (id == itemId) {
      return true;
    }
  }
  return false;
}

} // namespace

std::string GroundRuleStore::normalizeName(const std::string &value) {
  return Utils::toLowerAscii(value);
}

void GroundRuleStore::addGroundItem(uint16_t itemId, uint32_t chance,
                                    BrushRegistry &registry, IBrush *owner) {
  groundItems_.emplace_back(itemId, chance);
  ownedItemIds_.insert(itemId);
  registry.registerItemBinding(itemId, owner);
}

void GroundRuleStore::addFriend(const std::string &name) {
  if (name.empty()) {
    return;
  }
  const auto normalized = normalizeName(name);
  if (normalized == "all") {
    allFriends_ = true;
    return;
  }
  friendNames_.insert(normalized);
}

void GroundRuleStore::addEnemy(const std::string &name) {
  if (name.empty()) {
    return;
  }
  const auto normalized = normalizeName(name);
  if (normalized == "all") {
    allEnemies_ = true;
    return;
  }
  enemyNames_.insert(normalized);
}

void GroundRuleStore::clearFriends() {
  friendNames_.clear();
  enemyNames_.clear();
  allFriends_ = false;
  allEnemies_ = false;
}

void GroundRuleStore::addBorderRule(GroundBorderRule rule,
                                    BrushRegistry &registry, IBrush *owner) {
  rule.normalizedTargetName = normalizeName(rule.targetName);
  if (!rule.targetNone && rule.normalizedTargetName == "none") {
    rule.targetNone = true;
  }

  registry.registerBorderBlockMetadata(rule.block);

  std::unordered_set<uint16_t> itemIds;
  collectBlockOwnedItemIds(rule.block, itemIds);
  for (const uint16_t ownedItemId : itemIds) {
    ownedItemIds_.insert(ownedItemId);
    registry.registerItemBinding(ownedItemId, owner);
  }

  borderRules_.push_back(std::move(rule));
}

void GroundRuleStore::clearBorderRules(BrushRegistry &registry, IBrush *owner) {
  std::unordered_set<uint16_t> clearedItemIds;
  for (const auto &rule : borderRules_) {
    collectBlockOwnedItemIds(rule.block, clearedItemIds);
  }

  borderRules_.clear();
  unregisterUnusedBorderItems(clearedItemIds, registry, owner);
}

void GroundRuleStore::setOptionalBorder(BorderBlock border, bool soloOptional,
                                        BrushRegistry &registry,
                                        IBrush *owner) {
  std::unordered_set<uint16_t> previousOptionalIds;
  if (optionalBorder_) {
    collectBlockOwnedItemIds(*optionalBorder_, previousOptionalIds);
  }

  soloOptionalBorder_ = soloOptional;
  border.setOptional(true);
  registry.registerBorderBlockMetadata(border);

  std::unordered_set<uint16_t> newIds;
  collectBlockOwnedItemIds(border, newIds);
  for (const uint16_t ownedItemId : newIds) {
    ownedItemIds_.insert(ownedItemId);
    registry.registerItemBinding(ownedItemId, owner);
  }

  optionalBorder_ = std::move(border);
  if (!previousOptionalIds.empty()) {
    unregisterUnusedBorderItems(previousOptionalIds, registry, owner);
  }
}

void GroundRuleStore::unregisterUnusedBorderItems(
    const std::unordered_set<uint16_t> &candidateItemIds,
    BrushRegistry &registry, IBrush *owner) {
  for (const uint16_t itemId : candidateItemIds) {
    if (hasGroundItem(itemId)) {
      continue;
    }

    if (optionalBorder_ && blockContainsItem(*optionalBorder_, itemId)) {
      continue;
    }

    const bool inBorderRules = std::ranges::any_of(
        borderRules_, [itemId](const GroundBorderRule &rule) {
          return blockContainsItem(rule.block, itemId);
        });
    if (inBorderRules) {
      continue;
    }

    ownedItemIds_.erase(itemId);
    registry.unregisterItemBinding(itemId, owner);
  }
}

void GroundRuleStore::collectOwnedItemIds(std::vector<uint16_t> &out) const {
  out.reserve(out.size() + ownedItemIds_.size());
  std::unordered_set<uint16_t> seen;
  for (const auto &[itemId, _] : groundItems_) {
    if (itemId != 0 && seen.insert(itemId).second) {
      out.push_back(itemId);
    }
  }
  const size_t borderStart = out.size();
  for (const auto itemId : ownedItemIds_) {
    if (itemId != 0 && seen.insert(itemId).second) {
      out.push_back(itemId);
    }
  }
  std::sort(
      out.begin() +
          static_cast<std::vector<uint16_t>::difference_type>(borderStart),
      out.end());
}

bool GroundRuleStore::hasGroundItem(uint16_t itemId) const noexcept {
  return std::ranges::any_of(groundItems_, [itemId](const auto &entry) {
    return entry.first == itemId;
  });
}

bool GroundRuleStore::hasDrawableGroundItem(uint16_t itemId) const noexcept {
  return std::ranges::any_of(groundItems_, [itemId](const auto &entry) {
    return entry.first == itemId && entry.second > 0;
  });
}

bool GroundRuleStore::hasAnyDrawableGroundItem() const noexcept {
  return std::ranges::any_of(groundItems_, [](const auto &entry) {
    return entry.first != 0 && entry.second > 0;
  });
}

bool GroundRuleStore::isReRandomizable() const noexcept {
  return randomize_ && hasAnyDrawableGroundItem();
}

bool GroundRuleStore::isBorderItem(uint16_t itemId) const noexcept {
  return ownedItemIds_.contains(itemId) && !hasDrawableGroundItem(itemId);
}

bool GroundRuleStore::hasOuterZilchBorderRule() const noexcept {
  return optionalBorder_.has_value() ||
         std::ranges::any_of(borderRules_, [](const GroundBorderRule &rule) {
           return rule.outer && rule.targetNone;
         });
}

bool GroundRuleStore::hasBorderRule(bool outerRule) const noexcept {
  return std::ranges::any_of(borderRules_,
                             [outerRule](const GroundBorderRule &rule) {
                               return rule.outer == outerRule;
                             });
}

bool GroundRuleStore::hasZilchBorderRule(bool outerRule) const noexcept {
  return std::ranges::any_of(borderRules_,
                             [outerRule](const GroundBorderRule &rule) {
                               return rule.outer == outerRule &&
                                      rule.targetNone;
                             });
}

const GroundBorderRule *GroundRuleStore::findBorderRule(
    bool outerRule, const std::string *otherNormalizedName) const noexcept {
  for (const auto &rule : borderRules_) {
    if (rule.outer != outerRule) {
      continue;
    }
    if (!otherNormalizedName) {
      if (rule.targetNone) {
        return &rule;
      }
      continue;
    }
    if (rule.targetNone) {
      continue;
    }
    const auto &targetName = rule.normalizedTargetName;
    if (targetName.empty() || targetName == *otherNormalizedName ||
        targetName == "all") {
      return &rule;
    }
  }
  return nullptr;
}

bool GroundRuleStore::ownsBorderTemplate(uint32_t borderId) const noexcept {
  if (borderId == 0) {
    return false;
  }
  for (const auto &rule : borderRules_) {
    if (rule.block.getTemplateId() == borderId) {
      return true;
    }
  }
  return optionalBorder_.has_value() &&
         optionalBorder_->getTemplateId() == borderId;
}

bool GroundRuleStore::isEnemyOf(
    const std::string &otherNormalizedName) const noexcept {
  if (enemyNames_.contains(otherNormalizedName)) {
    return true;
  }
  if (friendNames_.contains(otherNormalizedName)) {
    return false;
  }
  return allEnemies_;
}

bool GroundRuleStore::connectsTo(
    const std::string &otherNormalizedName) const noexcept {
  if (isEnemyOf(otherNormalizedName)) {
    return false;
  }
  if (allFriends_ || friendNames_.contains(otherNormalizedName)) {
    return true;
  }
  // RME compatibility: an enemy-only brush (with specific named enemies and no
  // friend declarations) treats unlisted brushes as friends.
  return friendNames_.empty() && !allFriends_ && !enemyNames_.empty() &&
         !allEnemies_;
}

std::optional<uint16_t> GroundRuleStore::findBorderGroupForItem(
    uint16_t itemId, EdgeType alignment) const noexcept {
  if (itemId == 0 || alignment == EdgeType::None) {
    return std::nullopt;
  }

  std::optional<uint16_t> foundGroup;
  auto inspect = [&](const BorderBlock &block) {
    if (!blockHasItemOnEdge(block, itemId, alignment)) {
      return;
    }
    const uint16_t grp = block.getGroup();
    if (!foundGroup.has_value() || (*foundGroup == 0 && grp != 0)) {
      foundGroup = grp;
    }
  };

  for (const auto &rule : borderRules_) {
    inspect(rule.block);
  }
  if (optionalBorder_) {
    inspect(*optionalBorder_);
  }
  return foundGroup;
}

uint16_t GroundRuleStore::selectWeightedGroundItem(std::mt19937 &rng) const {
  if (groundItems_.empty()) {
    return 0;
  }

  uint64_t totalWeight = 0;
  uint16_t firstNonZeroId = 0;
  for (const auto &[id, chance] : groundItems_) {
    if (chance == 0) {
      continue;
    }
    if (firstNonZeroId == 0) {
      firstNonZeroId = id;
    }
    totalWeight += static_cast<uint64_t>(chance);
  }

  if (totalWeight == 0) {
    return 0;
  }

  std::uniform_int_distribution<uint64_t> dist(0, totalWeight - 1);
  const uint64_t roll = dist(rng);
  uint64_t cumulative = 0;
  for (const auto &[id, chance] : groundItems_) {
    if (chance == 0) {
      continue;
    }
    cumulative += static_cast<uint64_t>(chance);
    if (roll < cumulative) {
      return id;
    }
  }
  return firstNonZeroId;
}

} // namespace MapEditor::Brushes
