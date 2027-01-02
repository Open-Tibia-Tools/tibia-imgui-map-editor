#pragma once

#include "Brushes/Core/BrushBase.h"
#include "Brushes/Types/GroundRuleStore.h"
#include "Domain/Position.h"
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
}

namespace MapEditor::Brushes {

class BrushRegistry;

class GroundBrush : public BrushBase {
public:
  using BorderRule = GroundBorderRule;

  static constexpr BrushType kStaticType = BrushType::Ground;

  GroundBrush(std::string name, uint32_t lookId, BrushRegistry &registry);
  ~GroundBrush() override;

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
    rules_.setSoloOptionalBorder(soloOptional);
  }
  void setRandomize(bool randomize) noexcept { rules_.setRandomize(randomize); }
  void setLookId(uint32_t lookId) noexcept { lookId_ = lookId; }
  void setZOrder(int zOrder) { zOrder_ = zOrder; }

  int getZOrder() const { return zOrder_; }
  bool hasOptionalBorderRule() const { return rules_.hasOptionalBorder(); }
  bool usesSoloOptionalBorder() const {
    return rules_.usesSoloOptionalBorder();
  }
  [[nodiscard]] bool isReRandomizable() const noexcept {
    return rules_.isReRandomizable();
  }
  [[nodiscard]] const std::string &getNormalizedName() const noexcept {
    return normalizedName_;
  }
  [[nodiscard]] const std::vector<std::pair<uint16_t, uint32_t>> &
  getGroundItems() const noexcept {
    return rules_.getGroundItems();
  }
  [[nodiscard]] const std::vector<BorderRule> &
  getBorderRules() const noexcept {
    return rules_.getBorderRules();
  }
  [[nodiscard]] const std::optional<BorderBlock> &
  getOptionalBorder() const noexcept {
    return rules_.getOptionalBorder();
  }
  [[nodiscard]] const GroundRuleStore &getRules() const noexcept {
    return rules_;
  }

  uint16_t getPreviewItemId() const override;
  void rebuildAround(Domain::ChunkedMap &map, Domain::Position center,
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
  BrushRegistry &registry_;
  std::string normalizedName_;
  int zOrder_ = 0;
  GroundRuleStore rules_;
};

} // namespace MapEditor::Brushes
