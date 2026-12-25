#pragma once

#include "Brushes/Core/BrushBase.h"

namespace MapEditor::Brushes {

enum class HouseExitRejectReason : uint8_t {
  None,
  NoHouseSelected,
  HouseNotFound,
  NoGround,
  InsideHouse,
  BlockingTile,
};

class HouseExitBrush : public BrushBase {
public:
  static constexpr BrushType kStaticType = BrushType::HouseExit;

  HouseExitBrush();

  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::PointLike,
            .singleTileHistory = false,
            .supportsGeometricDrag = false,
            .canSmear = false,
            .previewKind = CanvasPreviewKind::HouseExit,
            .mapScoped = true,
            .requiresCanDrawGate = true};
  }
  bool isDraggable() const override { return false; }
  [[nodiscard]] bool oneSizeFitsAll() const override { return true; }
  [[nodiscard]] HouseExitRejectReason
  diagnoseDraw(const Domain::ChunkedMap &map,
               const Domain::Position &pos) const;
  [[nodiscard]] static const char *
  rejectReasonMessage(HouseExitRejectReason reason) noexcept;
  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const override;

  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;

  void setHouseId(uint32_t houseId) { houseId_ = houseId; }
  uint32_t getHouseId() const { return houseId_; }

private:
  uint32_t houseId_ = 0;
};

} // namespace MapEditor::Brushes
