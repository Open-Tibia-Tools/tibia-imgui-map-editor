#include "HouseExitBrush.h"

#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Tile.h"

namespace MapEditor::Brushes {

HouseExitBrush::HouseExitBrush()
    : BrushBase("House Exit", 0, false) {}

HouseExitRejectReason
HouseExitBrush::diagnoseDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const {
  if (houseId_ == 0) {
    return HouseExitRejectReason::NoHouseSelected;
  }
  if (!map.getHouse(houseId_)) {
    return HouseExitRejectReason::HouseNotFound;
  }
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile || !tile->hasGround()) {
    return HouseExitRejectReason::NoGround;
  }
  if (tile->isHouseTile()) {
    return HouseExitRejectReason::InsideHouse;
  }
  if (tile->isBlocking()) {
    return HouseExitRejectReason::BlockingTile;
  }
  return HouseExitRejectReason::None;
}

const char *
HouseExitBrush::rejectReasonMessage(HouseExitRejectReason reason) noexcept {
  switch (reason) {
  case HouseExitRejectReason::NoHouseSelected:
    return "Select a house before setting its exit.";
  case HouseExitRejectReason::HouseNotFound:
    return "Selected house does not exist on this map.";
  case HouseExitRejectReason::NoGround:
    return "House exit requires a ground tile.";
  case HouseExitRejectReason::InsideHouse:
    return "House exit cannot be placed inside a house.";
  case HouseExitRejectReason::BlockingTile:
    return "House exit cannot be placed on a blocking tile.";
  case HouseExitRejectReason::None:
  default:
    return "";
  }
}

bool HouseExitBrush::canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const {
  return diagnoseDraw(map, pos) == HouseExitRejectReason::None;
}

bool HouseExitBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                          const DrawContext &ctx) {
  if (!tile || !tile->hasGround() || tile->isHouseTile() ||
      tile->isBlocking() || houseId_ == 0) {
    return false;
  }

  const auto *existing = map.getHouse(houseId_);
  if (!existing) {
    return false;
  }

  if (existing->entry_position == tile->getPosition() &&
      tile->hasHouseExit(houseId_) &&
      tile->getHouseExitBrushId() == ctx.ownerBrushId) {
    return false;
  }

  auto *house = map.getMutableHouse(houseId_);
  if (!house) {
    return false;
  }

  if (house->entry_position.x > 0 && house->entry_position.y > 0 &&
      house->entry_position != tile->getPosition()) {
    if (auto *previousTile = map.getTile(house->entry_position)) {
      if (previousTile->removeHouseExitId(houseId_) &&
          !previousTile->isHouseExit()) {
        previousTile->setHouseExitBrushId(InvalidBrushId);
      }
    }
  }
  house->entry_position = tile->getPosition();
  tile->setHouseExitBrushId(ctx.ownerBrushId);
  tile->addHouseExitId(houseId_);
  map.markChanged();
  return true;
}

bool HouseExitBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return false;
  }
  const uint32_t targetHouseId =
      (houseId_ != 0) ? houseId_ : tile->getHouseExitHouseId();
  if (targetHouseId == 0) {
    return false;
  }

  bool modified = false;
  if (const auto *existing = map.getHouse(targetHouseId);
      existing && existing->entry_position == tile->getPosition()) {
    if (auto *house = map.getMutableHouse(targetHouseId)) {
      house->entry_position = {};
      modified = true;
    }
  }
  if (tile->hasHouseExit(targetHouseId)) {
    if (tile->removeHouseExitId(targetHouseId)) {
      if (!tile->isHouseExit()) {
        tile->setHouseExitBrushId(InvalidBrushId);
      }
      modified = true;
    }
  }
  if (modified) {
    map.markChanged();
  }
  return modified;
}

} // namespace MapEditor::Brushes
