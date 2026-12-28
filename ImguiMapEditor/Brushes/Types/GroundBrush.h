#pragma once

#include "Brushes/Core/BrushBase.h"
#include "Brushes/Data/BorderBlock.h"
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
}

namespace MapEditor::Brushes {

class BrushRegistry;

class GroundBrush : public BrushBase {
public:
  struct BorderRule {
    BorderBlock block;
    bool outer = false;
    bool superBorder = false;
    std::string targetName;
    std::string normalizedTargetName;
    bool targetNone = false;
  };

  static constexpr BrushType kStaticType = BrushType::Ground;

  GroundBrush(std::string name, uint32_t lookId, BrushRegistry &registry);

  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::GroundLike,
            .singleTileHistory = false,
            .supportsGeometricDrag = true,
            .canSmear = true,
            .previewKind = CanvasPreviewKind::Autoborder,
            .supportsStructureProtection = true};
  }
  bool needsBorderUpdate() const override { return true; }
  bool needBorders() const override { return true; }

  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;
  bool ownsItem(const Domain::Item *item) const override;
  void collectOwnedItemIds(std::vector<uint16_t> &out) const override;

  void addGroundItem(uint16_t itemId, uint32_t chance);
  void addFriend(const std::string &name);
  void addEnemy(const std::string &name);
  void clearFriends();
  void addBorderRule(BorderRule rule);
  void clearBorderRules();
  void setOptionalBorder(BorderBlock border, bool soloOptional);
  void setSoloOptionalBorder(bool soloOptional) noexcept {
    soloOptionalBorder_ = soloOptional;
  }
  void setRandomize(bool randomize) noexcept { randomize_ = randomize; }
  void setLookId(uint32_t lookId) noexcept { lookId_ = lookId; }
  void setZOrder(int zOrder) { zOrder_ = zOrder; }

  int getZOrder() const { return zOrder_; }
  bool hasOptionalBorderRule() const { return optionalBorder_.has_value(); }
  bool usesSoloOptionalBorder() const { return soloOptionalBorder_; }
  [[nodiscard]] bool isReRandomizable() const noexcept;
  [[nodiscard]] const std::string &getNormalizedName() const noexcept {
    return normalizedName_;
  }
  [[nodiscard]] const std::vector<std::pair<uint16_t, uint32_t>> &
  getGroundItems() const noexcept {
    return groundItems_;
  }
  [[nodiscard]] const std::vector<BorderRule> &
  getBorderRules() const noexcept {
    return borderRules_;
  }
  [[nodiscard]] const std::optional<BorderBlock> &
  getOptionalBorder() const noexcept {
    return optionalBorder_;
  }

  uint16_t getPreviewItemId() const override;
  void rebuildAround(Domain::ChunkedMap &map, const Domain::Position &center,
                     const DrawContext *ctx = nullptr) const;
  void rebuildTile(Domain::ChunkedMap &map, const Domain::Position &pos,
                   std::mt19937 *rng = nullptr,
                   const DrawContext *ctx = nullptr) const;
  void rebuildTile(Domain::ChunkedMap &map, const Domain::Position &pos,
                   const DrawContext &ctx) const;
  bool placeGroundTile(Domain::Tile &tile, const DrawContext &ctx) const;
  bool eraseFromTile(Domain::Tile &tile) const;
  bool isBorderItem(uint16_t itemId) const;
  [[nodiscard]] bool connectsTo(const GroundBrush *other) const;
  [[nodiscard]] bool isEnemyOf(const GroundBrush *other) const noexcept;
  [[nodiscard]] std::optional<uint16_t>
  findBorderGroupForItem(uint16_t itemId, EdgeType alignment) const;

  static const GroundBrush *resolveGroundBrush(const BrushRegistry &registry,
                                                const Domain::Tile &tile);
  [[nodiscard]] static bool
  isStandaloneGroundBorder(const BrushRegistry &registry,
                           const Domain::Item *item);
  [[nodiscard]] static bool hasEffectiveGround(const BrushRegistry &registry,
                                               const Domain::Tile &tile);
  static uint16_t resolveBorderBaseGroundId(const BrushRegistry &registry,
                                            uint16_t itemId,
                                            const Domain::ItemType *type = nullptr);
  static uint16_t resolveBorderBaseGroundId(const BrushRegistry &registry,
                                            const Domain::Item *item);
  static std::string normalizeName(const std::string &value);

private:
  struct SpecificCaseWorkItem {
    const SpecificCaseBlock *specificCase = nullptr;
    const GroundBrush *ownerBrush = nullptr;
  };

  bool hasDrawableGroundItem(uint16_t itemId) const;
  bool hasAnyDrawableGroundItem() const noexcept;
  uint16_t selectWeightedItem(
      const std::vector<std::pair<uint16_t, uint32_t>> &items,
      std::mt19937 *rng = nullptr) const;
  void updateBorderItems(Domain::ChunkedMap &map, Domain::Tile &tile,
                         std::mt19937 *rng = nullptr,
                         const DrawContext *ctx = nullptr) const;
  void applySpecificCases(
      Domain::Tile &tile,
      const std::vector<SpecificCaseWorkItem> &specificCases) const;
  bool hasOuterZilchBorderRule() const;
  void unregisterUnusedBorderItems(
      const std::unordered_set<uint16_t> &candidateItemIds);

  BrushRegistry &registry_;
  std::string normalizedName_;
  int zOrder_ = 0;
  std::vector<std::pair<uint16_t, uint32_t>> groundItems_;
  std::vector<BorderRule> borderRules_;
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
