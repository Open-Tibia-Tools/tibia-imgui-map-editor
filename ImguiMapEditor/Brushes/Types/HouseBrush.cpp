#include "HouseBrush.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/HouseMetrics.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Domain/IClientDataProvider.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {
namespace {

const Domain::ItemType *
resolveHouseItemType(const Domain::Item *item,
                const Domain::IClientDataProvider *clientData) noexcept {
  if (!item) {
    return nullptr;
  }
  if (const auto *type = item->getType()) {
    return type;
  }
  return clientData ? clientData->getItemTypeByServerId(item->getServerId())
                    : nullptr;
}

} // namespace

HouseBrush::HouseBrush() noexcept = default;

bool HouseBrush::canDraw(const Domain::ChunkedMap & /*map*/,
                         const Domain::Position & /*pos*/) const {
  return houseId_ != 0;
}

bool HouseBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                      const DrawContext &ctx) {
  return applyToTile(map, tile, ctx);
}

bool HouseBrush::applyToTile(Domain::ChunkedMap &map, Domain::Tile *tile,
                             const DrawContext &ctx) const {
  if (!tile || houseId_ == 0) {
    return false;
  }

  const Domain::Position pos = tile->getPosition();
  const uint32_t oldHouseId = tile->getHouseId();
  const bool hadConflictingFlags =
      tile->hasFlag(Domain::TileFlag::NoPvp) ||
      tile->hasFlag(Domain::TileFlag::PvpZone) ||
      tile->hasFlag(Domain::TileFlag::Refresh);
  bool mutated = (oldHouseId != houseId_) ||
                 (tile->getHouseBrushId() != ctx.ownerBrushId) ||
                 !tile->hasFlag(Domain::TileFlag::ProtectionZone) ||
                 hadConflictingFlags;
  if (oldHouseId != 0 && oldHouseId != houseId_) {
    map.removeHouseTile(oldHouseId, pos);
  }

  if (!map.getHouse(houseId_)) {
    auto house = std::make_unique<Domain::House>(houseId_);
    house->name = "House " + std::to_string(houseId_);
    map.addHouse(std::move(house));
    mutated = true;
  }

  map.addHouseTile(houseId_, pos);
  tile->setHouseId(houseId_);
  tile->setHouseBrushId(ctx.ownerBrushId);
  tile->addFlag(Domain::TileFlag::ProtectionZone);
  tile->setZoneBrushId(Domain::TileFlag::NoPvp, InvalidBrushId);
  tile->setZoneBrushId(Domain::TileFlag::PvpZone, InvalidBrushId);
  if (tile->hasFlag(Domain::TileFlag::Refresh)) {
    tile->removeFlag(Domain::TileFlag::Refresh);
  }
  tile->setZoneBrushId(Domain::TileFlag::Refresh, InvalidBrushId);

  if (ctx.brushSettings && ctx.brushSettings->getHouseBrushRemoveItems()) {
    if (tile->removeItemsIf([&](const Domain::Item *item) {
          const auto *type = resolveHouseItemType(item, ctx.clientData);
          return type && type->isMoveable();
        }) > 0) {
      mutated = true;
    }
  }

  if (ctx.brushSettings && ctx.brushSettings->getAutoAssignDoorId()) {
    if (const auto *house = map.getHouse(houseId_)) {
      const bool transferredHouse = (oldHouseId != 0 && oldHouseId != houseId_);
      if (transferredHouse) {
        for (const auto &item : tile->getItems()) {
          if (!item) {
            continue;
          }
          const auto *type = resolveHouseItemType(item.get(), ctx.clientData);
          if (type && type->isDoor() && item->getDoorId() != 0) {
            item->setDoorId(0);
            mutated = true;
          }
        }
      }
      for (const auto &item : tile->getItems()) {
        if (!item) {
          continue;
        }
        const auto *type = resolveHouseItemType(item.get(), ctx.clientData);
        if (!type || !type->isDoor() || item->getDoorId() != 0) {
          continue;
        }
        if (ctx.brushRegistry) {
          if (const auto *wb =
                  WallBrush::resolveWallBrushForItem(*item, *ctx.brushRegistry)) {
            if (wb->getType() == BrushType::WallDecoration) {
              continue;
            }
            if (const auto door = wb->findDoorForItem(
                    static_cast<uint16_t>(item->getServerId()))) {
              const DoorType dt = door->type;
              const bool isReal =
                  dt == DoorType::Normal || dt == DoorType::NormalAlt ||
                  dt == DoorType::Locked || dt == DoorType::Quest ||
                  dt == DoorType::Magic;
              if (!isReal) {
                continue;
              }
            }
          }
        }
        item->setDoorId(Domain::findEmptyHouseDoorId(map, *house));
        tile->markDirty();
        mutated = true;
      }
    }
  }

  if (mutated) {
    map.markChanged();
    spdlog::trace("[HouseBrush] Set house ID {} at ({},{},{})", houseId_,
                  pos.x, pos.y, pos.z);
  }
  return mutated;
}

bool HouseBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  return eraseFromTile(map, tile, DrawContext{});
}

bool HouseBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                        const DrawContext &ctx) {
  return eraseFromTile(map, tile, ctx);
}

bool HouseBrush::eraseFromTile(Domain::ChunkedMap &map, Domain::Tile *tile,
                               const DrawContext &ctx) const {
  if (!tile) {
    return false;
  }

  const Domain::Position pos = tile->getPosition();
  const uint32_t tileHouseId = tile->getHouseId();
  bool modified = false;

  if (tileHouseId != 0) {
    map.removeHouseTile(tileHouseId, pos);
    tile->setHouseId(0);
    tile->setHouseBrushId(InvalidBrushId);
    tile->removeFlag(Domain::TileFlag::ProtectionZone);
    tile->setZoneBrushId(Domain::TileFlag::ProtectionZone, InvalidBrushId);
    modified = true;
  }

  if (ctx.brushSettings && ctx.brushSettings->getAutoAssignDoorId()) {
    for (const auto &item : tile->getItems()) {
      if (!item || item->getDoorId() == 0) {
        continue;
      }
      const auto *type = resolveHouseItemType(item.get(), ctx.clientData);
      if (type && type->isDoor()) {
        item->setDoorId(0);
        tile->markDirty();
        modified = true;
      }
    }
  }

  if (modified) {
    map.markChanged();
    spdlog::trace("[HouseBrush] Cleared house {} from ({},{},{})", tileHouseId,
                  pos.x, pos.y, pos.z);
  }
  return modified;
}

} // namespace MapEditor::Brushes
