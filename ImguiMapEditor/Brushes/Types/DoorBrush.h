#pragma once

#include "Brushes/Core/BrushBase.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Core/TileIndicatorTypes.h"

namespace MapEditor::Brushes {

class BrushRegistry;
class WallBrush;

[[nodiscard]] constexpr Core::TileIndicatorType
doorTypeToTileIndicator(DoorType doorType) noexcept {
  using TI = Core::TileIndicatorType;
  switch (doorType) {
  case DoorType::Normal:
    return TI::DoorNormal;
  case DoorType::NormalAlt:
    return TI::DoorNormalAlt;
  case DoorType::Locked:
    return TI::DoorLocked;
  case DoorType::Quest:
    return TI::DoorQuest;
  case DoorType::Magic:
    return TI::DoorMagic;
  case DoorType::Archway:
    return TI::DoorArchway;
  case DoorType::Window:
    return TI::DoorWindow;
  case DoorType::HatchWindow:
    return TI::DoorHatchWindow;
  case DoorType::Undefined:
    return TI::None;
  }
  return TI::None;
}

class DoorBrush : public BrushBase {
public:
  static constexpr BrushType kStaticType = BrushType::Door;

  DoorBrush(std::string name, uint32_t lookId, DoorType doorType,
            BrushRegistry &registry);

  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::DoorLike,
            .singleTileHistory = false,
            .supportsGeometricDrag = false,
            .canSmear = false,
            .previewKind = CanvasPreviewKind::Door,
            .requiresCanDrawGate = true};
  }
  [[nodiscard]] bool oneSizeFitsAll() const override { return true; }
  [[nodiscard]] uint16_t getPreviewItemId() const override {
    return getFallbackItemId();
  }
  [[nodiscard]] BrushPreviewDescriptor getPreviewDescriptor() const override {
    if (previewDescriptor_.isExplicit()) {
      return previewDescriptor_;
    }
    if (const uint16_t fallback = getFallbackItemId(); fallback != 0) {
      return BrushPreviewDescriptor::serverItem(fallback);
    }
    return IBrush::getPreviewDescriptor();
  }
  bool canDraw(const Domain::ChunkedMap &map,
               const Domain::Position &pos) const override;
  [[nodiscard]] bool canUndraw(const Domain::ChunkedMap &map,
                               const Domain::Position &pos) const;

  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;
  void collectOwnedItemIds(std::vector<uint16_t> &out) const override;

  void setOpen(bool open) { open_ = open; }
  [[nodiscard]] DoorType getDoorType() const noexcept { return doorType_; }
  [[nodiscard]] bool isOpen() const noexcept { return open_; }
  [[nodiscard]] uint16_t resolvePreviewItemId(const Domain::ChunkedMap &map,
                                                const Domain::Tile &tile,
                                                bool forceOpen,
                                                bool preferLocked) const;
  [[nodiscard]] uint16_t getFallbackItemId() const;

private:
  WallBrush *findWallBrush(const Domain::Tile *tile) const;
  WallBrush *findWallBrushWithDoor(const Domain::Tile *tile,
                                   bool *outWasHateMe = nullptr) const;

  DoorType doorType_;
  BrushRegistry &registry_;
  bool open_ = false;
};

} // namespace MapEditor::Brushes
