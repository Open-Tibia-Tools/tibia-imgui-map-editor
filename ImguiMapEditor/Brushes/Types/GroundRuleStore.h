#pragma once

#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

class BrushRegistry;
class IBrush;

struct GroundBorderRule {
  BorderBlock block;
  bool outer = false;
  bool superBorder = false;
  std::string targetName;
  std::string normalizedTargetName;
  bool targetNone = false;
};

/**
 * Owns ground item tables, border rules, optional border configuration,
 * owned item membership, and friend/enemy connectivity for a GroundBrush.
 */
class GroundRuleStore {
public:
  static std::string normalizeName(const std::string &value);

  void addGroundItem(uint16_t itemId, uint32_t chance, BrushRegistry &registry,
                     IBrush *owner);
  void addFriend(const std::string &name);
  void addEnemy(const std::string &name);
  void clearFriends();
  void addBorderRule(GroundBorderRule rule, BrushRegistry &registry,
                     IBrush *owner);
  void clearBorderRules(BrushRegistry &registry, IBrush *owner);
  void setOptionalBorder(BorderBlock border, bool soloOptional,
                         BrushRegistry &registry, IBrush *owner);
  void setSoloOptionalBorder(bool soloOptional) noexcept {
    soloOptionalBorder_ = soloOptional;
  }
  void setRandomize(bool randomize) noexcept { randomize_ = randomize; }

  [[nodiscard]] bool ownsItemId(uint16_t itemId) const noexcept {
    return ownedItemIds_.contains(itemId);
  }
  void collectOwnedItemIds(std::vector<uint16_t> &out) const;
  [[nodiscard]] bool hasGroundItem(uint16_t itemId) const noexcept;
  [[nodiscard]] bool hasDrawableGroundItem(uint16_t itemId) const noexcept;
  [[nodiscard]] bool hasAnyDrawableGroundItem() const noexcept;
  [[nodiscard]] bool isReRandomizable() const noexcept;
  [[nodiscard]] bool isBorderItem(uint16_t itemId) const noexcept;
  [[nodiscard]] bool hasOuterZilchBorderRule() const noexcept;
  [[nodiscard]] bool hasBorderRule(bool outerRule) const noexcept;
  [[nodiscard]] bool hasZilchBorderRule(bool outerRule) const noexcept;
  [[nodiscard]] const GroundBorderRule *
  findBorderRule(bool outerRule,
                 const std::string *otherNormalizedName) const noexcept;
  [[nodiscard]] bool ownsBorderTemplate(uint32_t borderId) const noexcept;
  [[nodiscard]] bool
  isEnemyOf(const std::string &otherNormalizedName) const noexcept;
  [[nodiscard]] bool
  connectsTo(const std::string &otherNormalizedName) const noexcept;
  [[nodiscard]] std::optional<uint16_t>
  findBorderGroupForItem(uint16_t itemId, EdgeType alignment) const noexcept;
  [[nodiscard]] uint16_t selectWeightedGroundItem(std::mt19937 &rng) const;
  [[nodiscard]] uint16_t getPrimaryGroundItemId() const noexcept {
    return groundItems_.empty() ? 0 : groundItems_.front().first;
  }

  [[nodiscard]] bool hasOptionalBorder() const noexcept {
    return optionalBorder_.has_value();
  }
  [[nodiscard]] bool usesSoloOptionalBorder() const noexcept {
    return soloOptionalBorder_;
  }
  [[nodiscard]] const std::vector<std::pair<uint16_t, uint32_t>> &
  getGroundItems() const noexcept {
    return groundItems_;
  }
  [[nodiscard]] const std::vector<GroundBorderRule> &
  getBorderRules() const noexcept {
    return borderRules_;
  }
  [[nodiscard]] const std::optional<BorderBlock> &
  getOptionalBorder() const noexcept {
    return optionalBorder_;
  }

private:
  void unregisterUnusedBorderItems(
      const std::unordered_set<uint16_t> &candidateItemIds,
      BrushRegistry &registry, IBrush *owner);

  std::vector<std::pair<uint16_t, uint32_t>> groundItems_;
  std::vector<GroundBorderRule> borderRules_;
  std::optional<BorderBlock> optionalBorder_;
  bool soloOptionalBorder_ = false;
  bool randomize_ = true;
  std::unordered_set<uint16_t> ownedItemIds_;
  std::unordered_set<std::string> friendNames_;
  std::unordered_set<std::string> enemyNames_;
  bool allFriends_ = false;
  bool allEnemies_ = false;
};

} // namespace MapEditor::Brushes
