#include "GroundBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/Item.h"
#include <algorithm>
#include <cctype>
#include <limits>
#include <optional>
#include <ranges>
#include <unordered_set>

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

bool blockContainsItem(const BorderBlock &block, uint16_t itemId) {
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
                        EdgeType alignment) {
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

std::string GroundBrush::normalizeName(const std::string &value) {
  std::string normalized = value;
  std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                 [](unsigned char ch) {
                   return static_cast<char>(std::tolower(ch));
                 });
  return normalized;
}

bool GroundBrush::ownsItem(const Domain::Item *item) const {
  return item && ownedItemIds_.contains(static_cast<uint16_t>(item->getServerId()));
}

void GroundBrush::collectOwnedItemIds(std::vector<uint16_t> &out) const {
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

void GroundBrush::addGroundItem(uint16_t itemId, uint32_t chance) {
  groundItems_.emplace_back(itemId, chance);
  ownedItemIds_.insert(itemId);
  registry_.registerItemBinding(itemId, this);
  if (lookId_ == 0) {
    lookId_ = itemId;
  }
}

void GroundBrush::addFriend(const std::string &name) {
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

void GroundBrush::addEnemy(const std::string &name) {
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

void GroundBrush::clearFriends() {
  friendNames_.clear();
  enemyNames_.clear();
  allFriends_ = false;
  allEnemies_ = false;
}

void GroundBrush::addBorderRule(BorderRule rule) {
  rule.normalizedTargetName = normalizeName(rule.targetName);
  if (!rule.targetNone && rule.normalizedTargetName == "none") {
    rule.targetNone = true;
  }

  registry_.registerBorderBlockMetadata(rule.block);

  std::unordered_set<uint16_t> itemIds;
  collectBlockOwnedItemIds(rule.block, itemIds);
  for (uint16_t ownedItemId : itemIds) {
    ownedItemIds_.insert(ownedItemId);
    registry_.registerItemBinding(ownedItemId, this);
  }

  borderRules_.push_back(std::move(rule));
}

void GroundBrush::unregisterUnusedBorderItems(
    const std::unordered_set<uint16_t> &candidateItemIds) {
  for (const uint16_t itemId : candidateItemIds) {
    const bool isGroundItem = std::ranges::any_of(
        groundItems_,
        [itemId](const auto &entry) { return entry.first == itemId; });
    if (isGroundItem) {
      continue;
    }

    const bool inOptional =
        optionalBorder_ && blockContainsItem(*optionalBorder_, itemId);
    if (inOptional) {
      continue;
    }

    const bool inBorderRules = std::ranges::any_of(
        borderRules_, [itemId](const BorderRule &rule) {
          return blockContainsItem(rule.block, itemId);
        });
    if (inBorderRules) {
      continue;
    }

    ownedItemIds_.erase(itemId);
    registry_.unregisterItemBinding(itemId, this);
  }
}

void GroundBrush::clearBorderRules() {
  std::unordered_set<uint16_t> clearedItemIds;
  for (const auto &rule : borderRules_) {
    collectBlockOwnedItemIds(rule.block, clearedItemIds);
  }

  borderRules_.clear();
  unregisterUnusedBorderItems(clearedItemIds);
}

void GroundBrush::setOptionalBorder(BorderBlock border, bool soloOptional) {
  std::unordered_set<uint16_t> previousOptionalIds;
  if (optionalBorder_) {
    collectBlockOwnedItemIds(*optionalBorder_, previousOptionalIds);
  }

  soloOptionalBorder_ = soloOptional;
  border.setOptional(true);
  registry_.registerBorderBlockMetadata(border);

  std::unordered_set<uint16_t> newIds;
  collectBlockOwnedItemIds(border, newIds);
  for (uint16_t ownedItemId : newIds) {
    ownedItemIds_.insert(ownedItemId);
    registry_.registerItemBinding(ownedItemId, this);
  }

  optionalBorder_ = std::move(border);
  if (!previousOptionalIds.empty()) {
    unregisterUnusedBorderItems(previousOptionalIds);
  }
}

bool GroundBrush::isEnemyOf(const GroundBrush *other) const noexcept {
  if (other == nullptr || other == this) {
    return false;
  }
  const auto &otherName = other->getNormalizedName();
  if (enemyNames_.contains(otherName)) {
    return true;
  }
  if (friendNames_.contains(otherName)) {
    return false;
  }
  return allEnemies_;
}

bool GroundBrush::connectsTo(const GroundBrush *other) const {
  if (other == nullptr) {
    return false;
  }
  if (other == this) {
    return true;
  }
  if (isEnemyOf(other)) {
    return false;
  }
  if (allFriends_ || friendNames_.contains(other->getNormalizedName())) {
    return true;
  }
  // RME compatibility: an enemy-only brush (with specific named enemies and no
  // friend declarations) treats unlisted brushes as friends.
  if (friendNames_.empty() && !allFriends_ && !enemyNames_.empty() &&
      !allEnemies_) {
    return true;
  }
  return false;
}

bool GroundBrush::hasDrawableGroundItem(uint16_t itemId) const {
  return std::ranges::any_of(groundItems_, [itemId](const auto &entry) {
    return entry.first == itemId && entry.second > 0;
  });
}

bool GroundBrush::hasAnyDrawableGroundItem() const noexcept {
  return std::ranges::any_of(groundItems_, [](const auto &entry) {
    return entry.first != 0 && entry.second > 0;
  });
}

bool GroundBrush::isReRandomizable() const noexcept {
  return randomize_ && hasAnyDrawableGroundItem();
}

bool GroundBrush::hasOuterZilchBorderRule() const {
  return optionalBorder_.has_value() ||
         std::ranges::any_of(borderRules_, [](const BorderRule &rule) {
           return rule.outer && rule.targetNone;
         });
}

bool GroundBrush::isBorderItem(uint16_t itemId) const {
  return ownedItemIds_.contains(itemId) && !hasDrawableGroundItem(itemId);
}

std::optional<uint16_t>
GroundBrush::findBorderGroupForItem(uint16_t itemId, EdgeType alignment) const {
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

} // namespace MapEditor::Brushes
