#pragma once

#include "Brushes/Core/BrushBase.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Types/DoodadRedoBorderPlanner.h"
#include "Services/Preview/PreviewTypes.h"
#include "Utils/PositionUtils.h"
#include <cstdint>
#include <optional>
#include <random>
#include <vector>

namespace MapEditor::Brushes {

class BrushRegistry;
class DoodadPlacementPlanner;

class DoodadBrush : public BrushBase {
public:
  struct EraseOptions {
    bool matchingBrushOnly = false;
    bool preserveComplexItems = true;
  };

  using DoodadLayout = std::vector<Services::Preview::PreviewTileData>;
  enum class PlacementSkipReason {
    OccupiedInPlan,
    BlockingTile,
    DuplicateOwnItem,
    OutOfBounds,
  };
  struct PlacementSkip {
    Domain::Position position;
    PlacementSkipReason reason = PlacementSkipReason::OccupiedInPlan;
  };
  struct PlacementPlan {
    DoodadLayout layout;
    std::vector<DoodadRedoBorderTouch> redoTouches;
    std::vector<PlacementSkip> skipped;
    std::vector<Domain::Position> affectedPositions;
  };
  struct ErasePlan {
    std::vector<Domain::Position> positions;
    std::vector<DoodadRedoBorderTouch> redoTouches;
    std::vector<Domain::Position> affectedPositions;
  };

  static constexpr BrushType kStaticType = BrushType::Doodad;

  DoodadBrush(std::string name, uint32_t lookId, BrushRegistry &registry,
              bool draggable);

  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::DoodadLike,
            .singleTileHistory = false,
            .supportsGeometricDrag = false,
            .canSmear = isDraggable(),
            .previewKind = CanvasPreviewKind::Doodad};
  }
  bool needsBorderUpdate() const override { return redoBorders_; }
  [[nodiscard]] bool oneSizeFitsAll() const override { return oneSize_; }
  [[nodiscard]] bool supportsUnboundedVariation() const override {
    return true;
  }
  size_t getMaxVariation() const override {
    return getTotalVariants();
  }
  [[nodiscard]] size_t getAlternativeCount() const noexcept {
    return alternatives_.size();
  }
  [[nodiscard]] size_t getTotalVariants() const noexcept;
  [[nodiscard]] size_t getScatterVariantCount() const noexcept;
  [[nodiscard]] DoodadLayout buildVariantLayout(size_t variantIndex,
                                                int anchorX = 0,
                                                int anchorY = 0) const;
  [[nodiscard]] std::optional<size_t>
  selectWeightedVariantIndex(std::mt19937 &rng) const;
  [[nodiscard]] std::optional<size_t>
  findVariantIndexForItem(uint16_t serverId) const;
  void setVariation(size_t index) override { activeVariation_ = index; }

  [[nodiscard]] const DoodadAlternative *getAlternative(size_t index) const {
    if (index >= alternatives_.size()) return nullptr;
    return &alternatives_[index];
  }
  [[nodiscard]] const std::vector<DoodadAlternative> &
  getAlternatives() const noexcept {
    return alternatives_;
  }

  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              EraseOptions options, bool autoBorder = true);
  bool applyErasePlan(Domain::ChunkedMap &map, const ErasePlan &plan,
                      EraseOptions options, bool autoBorder = true) const;
  bool ownsItem(const Domain::Item *item) const override;
  void collectOwnedItemIds(std::vector<uint16_t> &out) const override;

  void addAlternative(DoodadAlternative alternative);
  void setOnBlocking(bool value) { onBlocking_ = value; }
  void setOnDuplicate(bool value) { onDuplicate_ = value; }
  void setRedoBorders(bool value) { redoBorders_ = value; }
  void setOneSize(bool value) { oneSize_ = value; }
  void setRemoveOptionalBorder(bool value) { removeOptionalBorder_ = value; }
  void setThickness(float value);
  void setThicknessRatio(int32_t numerator, int32_t denominator);
  [[nodiscard]] float getThickness() const { return thickness_; }
  [[nodiscard]] int32_t getThicknessNumerator() const noexcept {
    return thicknessNumerator_;
  }
  [[nodiscard]] int32_t getThicknessDenominator() const noexcept {
    return thicknessDenominator_;
  }
  [[nodiscard]] bool isOneSize() const { return oneSize_; }
  [[nodiscard]] bool isOnBlocking() const noexcept { return onBlocking_; }
  [[nodiscard]] bool removesOptionalBorder() const {
    return removeOptionalBorder_;
  }
  [[nodiscard]] size_t getVariation() const override { return activeVariation_; }
  [[nodiscard]] bool tileHasOwnItem(const Domain::Tile *tile) const;
  [[nodiscard]] bool shouldEraseDoodadItem(const Domain::Item *item,
                                           EraseOptions options) const;

  uint16_t getPreviewItemId() const override;
  DoodadLayout buildPlacementLayout(const Domain::Position &center,
                                    const Services::BrushSettingsService *brushSettings,
                                    size_t preferredVariation,
                                    const Domain::ChunkedMap *map = nullptr,
                                    bool forcePlace = false,
                                    std::optional<uint32_t> seed = std::nullopt) const;
  PlacementPlan buildPlacementPlan(const Domain::Position &center,
                                   const Services::BrushSettingsService *brushSettings,
                                   size_t preferredVariation,
                                   const Domain::ChunkedMap *map = nullptr,
                                   bool forcePlace = false,
                                   std::optional<uint32_t> seed = std::nullopt) const;
  ErasePlan buildErasePlan(const Domain::Position &center,
                           const Services::BrushSettingsService *brushSettings,
                           size_t preferredVariation,
                           const Domain::ChunkedMap *map,
                           bool forcePlace,
                           std::optional<uint32_t> seed,
                           EraseOptions options) const;
  std::vector<Domain::Position>
  getPlacementPositions(const Domain::Position &center,
                       const Services::BrushSettingsService *brushSettings,
                       size_t preferredVariation,
                       const Domain::ChunkedMap *map = nullptr,
                       bool forcePlace = false,
                       std::optional<uint32_t> seed = std::nullopt) const;
  bool applyPlacementLayout(Domain::ChunkedMap &map,
                            const Domain::Position &center,
                            const DoodadLayout &layout,
                            const DrawContext &ctx) const;
  bool applyPlacementPlan(Domain::ChunkedMap &map,
                          const Domain::Position &center,
                          const PlacementPlan &plan,
                          const DrawContext &ctx) const;

private:
  friend class DoodadPlacementPlanner;

  const DoodadAlternative *selectAlternative(size_t preferredIndex) const;

  BrushRegistry &registry_;
  std::vector<DoodadAlternative> alternatives_;
  std::unordered_set<uint16_t> ownedItemIds_;
  size_t activeVariation_ = 0;
  float thickness_ = 0.0f;
  int32_t thicknessNumerator_ = 0;
  int32_t thicknessDenominator_ = 0;
  bool onBlocking_ = false;
  bool onDuplicate_ = false;
  bool redoBorders_ = false;
  bool oneSize_ = false;
  bool removeOptionalBorder_ = false;
};

} // namespace MapEditor::Brushes
