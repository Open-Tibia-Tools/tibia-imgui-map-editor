#pragma once

#include "Brushes/Core/BrushBase.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Types/DoodadRedoBorderPlanner.h"
#include "Services/Preview/PreviewTypes.h"
#include "Utils/PositionUtils.h"
#include <cstdint>
#include <optional>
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

  DoodadBrush(std::string name, uint32_t lookId, BrushRegistry &registry,
              bool draggable);

  BrushType getType() const override { return BrushType::Doodad; }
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
  [[nodiscard]] DoodadLayout buildVariantLayout(size_t variantIndex,
                                                int anchorX = 0,
                                                int anchorY = 0) const;
  void setVariation(size_t index) override { activeVariation_ = index; }

  [[nodiscard]] const DoodadAlternative *getAlternative(size_t index) const {
    if (index >= alternatives_.size()) return nullptr;
    return &alternatives_[index];
  }
  [[nodiscard]] const std::vector<DoodadAlternative> &
  getAlternatives() const noexcept {
    return alternatives_;
  }

  void draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  void undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  void undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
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
  void setThickness(float value) { thickness_ = value; }
  [[nodiscard]] float getThickness() const { return thickness_; }
  [[nodiscard]] bool isOneSize() const { return oneSize_; }
  [[nodiscard]] bool isOnBlocking() const noexcept { return onBlocking_; }
  [[nodiscard]] bool removesOptionalBorder() const {
    return removeOptionalBorder_;
  }
  [[nodiscard]] size_t getVariation() const override { return activeVariation_; }

  uint16_t getPreviewItemId() const override;
  DoodadLayout buildPreviewTiles(const Domain::Position &anchor,
                                 const Services::BrushSettingsService *brushSettings,
                                 const Domain::ChunkedMap *map = nullptr,
                                 std::optional<uint32_t> seed = std::nullopt,
                                 bool forcePlace = false) const;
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
  void applyPlacementLayout(Domain::ChunkedMap &map,
                            const Domain::Position &center,
                            const DoodadLayout &layout,
                            const DrawContext &ctx) const;
  void applyPlacementPlan(Domain::ChunkedMap &map,
                          const Domain::Position &center,
                          const PlacementPlan &plan,
                          const DrawContext &ctx) const;

private:
  friend class DoodadPlacementPlanner;

  const DoodadAlternative *selectAlternative(size_t preferredIndex) const;
  bool tileHasOwnItem(const Domain::Tile *tile) const;
  bool shouldEraseDoodadItem(const Domain::Item *item,
                             EraseOptions options) const;

  BrushRegistry &registry_;
  std::vector<DoodadAlternative> alternatives_;
  std::unordered_set<uint16_t> ownedItemIds_;
  size_t activeVariation_ = 0;
  float thickness_ = 0.0f;
  bool onBlocking_ = false;
  bool onDuplicate_ = false;
  bool redoBorders_ = false;
  bool oneSize_ = false;
  bool removeOptionalBorder_ = false;
};

inline int64_t encodeDoodadPosition(const Domain::Position &position) {
  const uint64_t ux = static_cast<uint16_t>(static_cast<int16_t>(position.x));
  const uint64_t uy = static_cast<uint16_t>(static_cast<int16_t>(position.y));
  const uint64_t uz = static_cast<uint16_t>(position.z);
  return static_cast<int64_t>((ux << 48) | (uy << 32) | uz);
}

} // namespace MapEditor::Brushes
