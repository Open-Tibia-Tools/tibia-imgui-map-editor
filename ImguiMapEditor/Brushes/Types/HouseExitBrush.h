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
  HouseExitBrush();

  BrushType getType() const override { return BrushType::HouseExit; }
  bool isDraggable() const override { return false; }
  [[nodiscard]] bool oneSizeFitsAll() const override { return true; }
  [[nodiscard]] bool canSmear() const override { return false; }
  [[nodiscard]] HouseExitRejectReason
  diagnoseDraw(const Domain::ChunkedMap &map,
               const Domain::Position &pos) const;
  [[nodiscard]] static const char *
  rejectReasonMessage(HouseExitRejectReason reason) noexcept;
  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const override;

  void draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  void undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;

  void setHouseId(uint32_t houseId) { houseId_ = houseId; }
  uint32_t getHouseId() const { return houseId_; }

private:
  uint32_t houseId_ = 0;
};

} // namespace MapEditor::Brushes
