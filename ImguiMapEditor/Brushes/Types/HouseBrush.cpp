#include "HouseBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

HouseBrush::HouseBrush() noexcept = default;

bool HouseBrush::canDraw(const Domain::ChunkedMap & /*map*/,
                         const Domain::Position & /*pos*/) const {
  return houseId_ != 0;
}

void HouseBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                      const DrawContext &ctx) {
  if (!tile || houseId_ == 0) {
    return;
  }

  const Domain::Position pos = tile->getPosition();
  const uint32_t oldHouseId = tile->getHouseId();
  if (oldHouseId != 0 && oldHouseId != houseId_) {
    map.removeHouseTile(oldHouseId, pos);
  }

  if (!map.getHouse(houseId_)) {
    auto house = std::make_unique<Domain::House>(houseId_);
    house->name = "House " + std::to_string(houseId_);
    map.addHouse(std::move(house));
  }

  map.addHouseTile(houseId_, pos);
  tile->setHouseId(houseId_);
  tile->setHouseBrushId(ctx.ownerBrushId);
  tile->addFlag(Domain::TileFlag::ProtectionZone);
  map.markChanged();

  spdlog::trace("[HouseBrush] Set house ID {} at ({},{},{})", houseId_,
                pos.x, pos.y, pos.z);
}

void HouseBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return;
  }
  const uint32_t tileHouseId = tile->getHouseId();
  if (tileHouseId == 0) {
    return;
  }
  if (houseId_ != 0 && tileHouseId != houseId_) {
    return;
  }

  const Domain::Position pos = tile->getPosition();
  map.removeHouseTile(tileHouseId, pos);
  tile->setHouseId(0);
  tile->setHouseBrushId(InvalidBrushId);
  tile->removeFlag(Domain::TileFlag::ProtectionZone);
  map.markChanged();

  spdlog::trace("[HouseBrush] Cleared house {} from ({},{},{})", tileHouseId,
                pos.x, pos.y, pos.z);
}

} // namespace MapEditor::Brushes
