#include "HouseBrush.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/HouseMetrics.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {
namespace {

const Domain::ItemType *
resolveItemType(const Domain::Item *item,
                const Services::ClientDataService *clientData) noexcept {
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

  if (ctx.brushSettings && ctx.brushSettings->getHouseBrushRemoveItems()) {
    tile->removeItemsIf([&](const Domain::Item *item) {
      const auto *type = resolveItemType(item, ctx.clientData);
      return type && type->isMoveable();
    });
  }

  if (ctx.brushSettings && ctx.brushSettings->getAutoAssignDoorId()) {
    if (const auto *house = map.getHouse(houseId_)) {
      const bool transferredHouse = (oldHouseId != 0 && oldHouseId != houseId_);
      if (transferredHouse) {
        for (const auto &item : tile->getItems()) {
          if (!item) {
            continue;
          }
          const auto *type = resolveItemType(item.get(), ctx.clientData);
          if (type && type->isDoor() && item->getDoorId() != 0) {
            item->setDoorId(0);
          }
        }
      }
      for (const auto &item : tile->getItems()) {
        if (!item) {
          continue;
        }
        const auto *type = resolveItemType(item.get(), ctx.clientData);
        if (!type || !type->isDoor() || item->getDoorId() != 0) {
          continue;
        }
        if (ctx.brushRegistry) {
          if (const auto *wb = WallBrush::resolveWallBrushForItem(
                  *item, const_cast<BrushRegistry &>(*ctx.brushRegistry))) {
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
      }
    }
  }

  map.markChanged();

  spdlog::trace("[HouseBrush] Set house ID {} at ({},{},{})", houseId_,
                pos.x, pos.y, pos.z);
}

void HouseBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  undraw(map, tile, DrawContext{});
}

void HouseBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                        const DrawContext &ctx) {
  if (!tile) {
    return;
  }

  const Domain::Position pos = tile->getPosition();
  const uint32_t tileHouseId = tile->getHouseId();
  bool modified = false;

  if (tileHouseId != 0) {
    map.removeHouseTile(tileHouseId, pos);
    tile->setHouseId(0);
    tile->setHouseBrushId(InvalidBrushId);
    tile->removeFlag(Domain::TileFlag::ProtectionZone);
    modified = true;
  }

  if (ctx.brushSettings && ctx.brushSettings->getAutoAssignDoorId()) {
    for (const auto &item : tile->getItems()) {
      if (!item || item->getDoorId() == 0) {
        continue;
      }
      const auto *type = resolveItemType(item.get(), ctx.clientData);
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
}

} // namespace MapEditor::Brushes
