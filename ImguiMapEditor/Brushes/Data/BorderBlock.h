#pragma once
/**
 * @file BorderBlock.h
 * @brief Data structures for border item storage and specific case handling.
 */

#include "Brushes/Enums/BrushEnums.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <random>


namespace MapEditor::Brushes {

/**
 * Specific case block for complex border conditions.
 * Used by GroundBrush to handle special border situations.
 */
class SpecificCaseBlock {
public:
  struct GroupCondition {
    uint32_t group = 0;
    EdgeType alignment = EdgeType::None;
  };

  struct ItemCondition {
    std::vector<uint32_t> candidateIds;
  };

  struct ReplaceAction {
    std::vector<uint32_t> toReplaceIds;
    uint32_t withId = 0;
  };

  void addMatchItem(uint32_t itemId);
  void addMatchBorderVariants(std::vector<uint32_t> candidateIds);
  void addMatchGroup(uint32_t matchGroup, EdgeType alignment);
  void setMatchGroup(uint32_t matchGroup, EdgeType alignment);
  void addReplaceAction(uint32_t toReplaceId, uint32_t withId);
  void addReplaceBorderAction(std::vector<uint32_t> toReplaceIds,
                              uint32_t withId);
  void setReplaceAction(uint32_t toReplaceId, uint32_t withId);
  void setDeleteAll(bool value) { deleteAll_ = value; }
  void setKeepBorder(bool value) { keepBorder_ = value; }

  const std::vector<uint32_t> &getItemsToMatch() const { return itemsToMatch_; }
  const std::vector<ItemCondition> &getItemConditions() const {
    return itemConditions_;
  }
  const std::vector<GroupCondition> &getGroupConditions() const {
    return groupConditions_;
  }
  const std::vector<ReplaceAction> &getReplaceActions() const {
    return replaceActions_;
  }
  uint32_t getMatchGroup() const {
    return groupConditions_.empty() ? 0u : groupConditions_.front().group;
  }
  EdgeType getGroupMatchAlignment() const {
    return groupConditions_.empty() ? EdgeType::None
                                    : groupConditions_.front().alignment;
  }
  size_t getRequiredMatchCount() const {
    return itemConditions_.size() + groupConditions_.size();
  }
  uint32_t getToReplaceId() const {
    if (replaceActions_.empty() ||
        replaceActions_.front().toReplaceIds.empty()) {
      return 0;
    }
    return replaceActions_.front().toReplaceIds.front();
  }
  uint32_t getWithId() const {
    return replaceActions_.empty() ? 0u : replaceActions_.front().withId;
  }
  bool isDeleteAll() const { return deleteAll_; }
  bool keepBorder() const { return keepBorder_; }

private:
  std::vector<uint32_t> itemsToMatch_;
  std::vector<ItemCondition> itemConditions_;
  std::vector<GroupCondition> groupConditions_;
  std::vector<ReplaceAction> replaceActions_;
  bool deleteAll_ = false;
  bool keepBorder_ = false;
};

/**
 * Stores border items for each edge type.
 * Used by GroundBrush for border generation.
 */
class BorderBlock {
public:
  static constexpr size_t kEdgeTypeCount =
      14; // EdgeType::None through EdgeType::Center

  /**
   * Add an item for a specific edge type.
   * @param edge The edge type
   * @param itemId The item ID to place
   * @param chance Weight for random selection (higher = more likely)
   */
  void addItem(EdgeType edge, uint32_t itemId, uint32_t chance);

  /**
   * Check if this block has items for a specific edge type.
   */
  bool hasItemsFor(EdgeType edge) const;

  /**
   * Get a random item for a specific edge type using weighted selection.
   * @param edge The edge type
   * @param rng The random number generator
   * @return Item ID, or 0 if no items available
   */
  uint32_t getRandomItem(EdgeType edge, std::mt19937 &rng) const;

  /**
   * Get the canonical item for a specific edge type.
   * Used by reference-style specific-case matching where edge identity must be
   * stable and not depend on weighted placement selection.
   */
  uint32_t getPrimaryItem(EdgeType edge) const;

  /**
   * Get all items for a specific edge type.
   */
  const std::vector<std::pair<uint32_t, uint32_t>> &
  getItems(EdgeType edge) const;

  /**
   * Set the owner brush name (for z-order comparison).
   */
  void setOwnerBrush(const std::string &name) { ownerBrush_ = name; }
  const std::string &getOwnerBrush() const { return ownerBrush_; }

  /**
   * Set ground equivalent ID for optional borders.
   */
  void setGroundEquivalent(uint32_t id) { groundEquivalent_ = id; }
  uint32_t getGroundEquivalent() const { return groundEquivalent_; }
  void setGroup(uint16_t group) { group_ = group; }
  uint16_t getGroup() const { return group_; }
  void setTemplateId(uint32_t id) { templateId_ = id; }
  [[nodiscard]] uint32_t getTemplateId() const noexcept { return templateId_; }
  void setOptional(bool optional) { isOptional_ = optional; }
  [[nodiscard]] bool isOptional() const noexcept { return isOptional_; }
  [[nodiscard]] uint32_t getFirstItemId() const noexcept { return firstItemId_; }

  void addSpecificCase(SpecificCaseBlock specificCase);
  const std::vector<SpecificCaseBlock> &getSpecificCases() const {
    return specificCases_;
  }

private:
  // Items for each of 14 edge types: vector of (itemId, chance)
  std::array<std::vector<std::pair<uint32_t, uint32_t>>, kEdgeTypeCount> items_;

  // Reference to owner brush (for z-order comparison)
  std::string ownerBrush_;

  // Ground equivalent for optional borders
  uint32_t groundEquivalent_ = 0;
  uint16_t group_ = 0;
  uint32_t templateId_ = 0;
  uint32_t firstItemId_ = 0;
  bool isOptional_ = false;

  std::vector<SpecificCaseBlock> specificCases_;

};
} // namespace MapEditor::Brushes
