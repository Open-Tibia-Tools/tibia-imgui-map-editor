#include "HouseExitBrush.h"

#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Tile.h"

namespace MapEditor::Brushes {

HouseExitBrush::HouseExitBrush()
    : BrushBase("House Exit", 0, false) {}

bool HouseExitBrush::canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const {
  if (houseId_ == 0) {
    return false;
  }
  const Domain::Tile *tile = map.getTile(pos);
  return tile && tile->hasGround() && !tile->isHouseTile();
}

void HouseExitBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                          const DrawContext &ctx) {
  if (!tile || !tile->hasGround() || tile->isHouseTile() || houseId_ == 0) {
    return;
  }

  if (auto *house = map.getHouse(houseId_)) {
    if (house->entry_position.x > 0 && house->entry_position.y > 0 &&
        house->entry_position != tile->getPosition()) {
      if (auto *previousTile = map.getTile(house->entry_position)) {
        previousTile->setHouseExitBrushId(InvalidBrushId);
        previousTile->setHouseExitHouseId(0);
      }
    }
    house->entry_position = tile->getPosition();
    tile->setHouseExitBrushId(ctx.ownerBrushId);
    tile->setHouseExitHouseId(houseId_);
    map.markChanged();
  }
}

void HouseExitBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return;
  }
  const uint32_t targetHouseId =
      (houseId_ != 0) ? houseId_ : tile->getHouseExitHouseId();
  if (targetHouseId == 0) {
    return;
  }

  if (auto *house = map.getHouse(targetHouseId)) {
    if (house->entry_position == tile->getPosition()) {
      house->entry_position = {};
      tile->setHouseExitBrushId(InvalidBrushId);
      tile->setHouseExitHouseId(0);
      map.markChanged();
    }
  }
}

} // namespace MapEditor::Brushes
