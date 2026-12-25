#pragma once
#include "Brushes/Core/IBrush.h"

namespace MapEditor::Brushes {

/**
 * Brush for assigning house IDs to tiles.
 *
 * Setting house ID makes tiles part of a player house.
 */
class HouseBrush : public IBrush {
public:
  static constexpr BrushType kStaticType = BrushType::House;

  HouseBrush() noexcept;
  ~HouseBrush() override = default;

  // IBrush interface
  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const override;
  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;
  bool applyToTile(Domain::ChunkedMap &map, Domain::Tile *tile,
                   const DrawContext &ctx) const;
  bool eraseFromTile(Domain::ChunkedMap &map, Domain::Tile *tile,
                     const DrawContext &ctx) const;

  const std::string &getName() const override { return name_; }
  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::GroundLike,
            .singleTileHistory = true,
            .supportsGeometricDrag = true,
            .canSmear = true,
            .previewKind = CanvasPreviewKind::House,
            .mapScoped = true};
  }
  uint32_t getLookId() const override { return 0; }

  // House ID configuration
  void setHouseId(uint32_t id) { houseId_ = id; }
  uint32_t getHouseId() const { return houseId_; }

private:
  std::string name_ = "House";
  uint32_t houseId_ = 0; // 0 means no house assigned
};

} // namespace MapEditor::Brushes
