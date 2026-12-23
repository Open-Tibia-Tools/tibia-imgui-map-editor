#include "BrushController.h"
#include "BrushRegistry.h"
#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ItemRotationUtils.h"
#include "Types/DoorBrush.h"
#include "Types/WallBrush.h"

namespace MapEditor::Brushes {

void BrushController::activateNormalDoorBrush() {
  if (normalDoorBrush_) {
    setBrush(normalDoorBrush_.get());
  }
}

void BrushController::activateNormalAltDoorBrush() {
  if (normalAltDoorBrush_) {
    setBrush(normalAltDoorBrush_.get());
  } else {
    activateNormalDoorBrush();
  }
}

void BrushController::activateLockedDoorBrush() {
  if (lockedDoorBrush_) {
    setBrush(lockedDoorBrush_.get());
  }
}

void BrushController::activateQuestDoorBrush() {
  if (questDoorBrush_) {
    setBrush(questDoorBrush_.get());
  }
}

void BrushController::activateMagicDoorBrush() {
  if (magicDoorBrush_) {
    setBrush(magicDoorBrush_.get());
  }
}

void BrushController::activateArchwayBrush() {
  if (archwayBrush_) {
    setBrush(archwayBrush_.get());
  }
}

void BrushController::activateWindowBrush() {
  if (windowBrush_) {
    setBrush(windowBrush_.get());
  }
}

void BrushController::activateHatchWindowBrush() {
  if (hatchWindowBrush_) {
    setBrush(hatchWindowBrush_.get());
  } else {
    activateWindowBrush();
  }
}

bool BrushController::canSwitchDoorAt(const Domain::Position &pos,
                                      const Domain::Item *preferredItem) const {
  if (!map_ || !registry_) {
    return false;
  }

  auto *tile = map_->getTile(pos);
  const auto resolved = resolveDoorTarget(tile, registry_, preferredItem);
  if (!resolved.wallBrush || !resolved.item) {
    return false;
  }
  const auto itemId = static_cast<uint16_t>(resolved.item->getServerId());
  const auto currentDoor = resolved.wallBrush->findDoorForItem(itemId);
  if (!currentDoor) {
    return false;
  }
  const auto align =
      resolved.wallBrush->getAlignmentForItem(itemId).value_or(
          currentDoor->alignment);
  const bool preferLocked =
      brushSettingsService_ && brushSettingsService_->getLockDoors();
  const auto replacement = resolved.wallBrush->getDoorItemForAlign(
      align, currentDoor->type, !currentDoor->isOpen, preferLocked);
  return replacement.has_value() && replacement->isOpen != currentDoor->isOpen &&
         replacement->getItem() != 0 && replacement->getItem() != itemId;
}

bool BrushController::switchDoorAt(const Domain::Position &pos,
                                   const Domain::Item *preferredItem) {
  if (!map_ || !historyManager_ || !registry_) {
    return false;
  }

  auto *tile = map_->getTile(pos);
  const auto resolved = resolveDoorTarget(tile, registry_, preferredItem);
  if (!tile || !resolved.wallBrush || !resolved.item) {
    return false;
  }

  historyManager_->beginOperation("Switch door",
                                  Domain::History::ActionType::Other, nullptr);
  historyManager_->recordTileAndNeighborsBefore(map_, pos);

  const bool preferLocked =
      brushSettingsService_ && brushSettingsService_->getLockDoors();
  if (!resolved.wallBrush->switchDoor(*map_, *tile, resolved.item,
                                      preferLocked)) {
    historyManager_->cancelOperation();
    return false;
  }

  historyManager_->endOperation(map_, nullptr);
  notifyTilesMutated({pos});
  return true;
}

std::optional<bool>
BrushController::getDoorOpenStateAt(const Domain::Position &pos,
                                    const Domain::Item *preferredItem) const {
  if (!map_ || !registry_) {
    return std::nullopt;
  }

  const auto *tile = map_->getTile(pos);
  const auto resolved = resolveDoorTarget(tile, registry_, preferredItem);
  if (!resolved.wallBrush || !resolved.item) {
    return std::nullopt;
  }

  if (const auto door = resolved.wallBrush->findDoorForItem(
          static_cast<uint16_t>(resolved.item->getServerId()))) {
    return door->isOpen;
  }

  return std::nullopt;
}

bool BrushController::canRotateItemAt(const Domain::Position &pos,
                                      const Domain::Item *preferredItem) const {
  if (!map_) {
    return false;
  }

  const auto *tile = map_->getTile(pos);
  if (canSwitchDoorAt(pos, preferredItem)) {
    return true;
  }
  const auto *item = resolveTileItem(tile, preferredItem);
  const auto *type = item ? item->getType() : nullptr;
  return type && type->rotateTo != 0;
}

bool BrushController::rotateItemAt(const Domain::Position &pos,
                                   const Domain::Item *preferredItem,
                                   bool backwards) {
  if (!map_ || !historyManager_) {
    return false;
  }

  auto *tile = map_->getTile(pos);
  if (!tile) {
    return false;
  }

  auto resolveItemType = [this](const Domain::Item *item)
      -> const Domain::ItemType * {
    if (!item) {
      return nullptr;
    }
    if (const auto *t = item->getType()) {
      return t;
    }
    return clientData_ ? clientData_->getItemTypeByServerId(
                             static_cast<uint16_t>(item->getServerId()))
                       : nullptr;
  };

  auto applyItemRotate = [this, &pos, tile, backwards, &resolveItemType](
                             Domain::Item *item, const char *desc) -> bool {
    const auto *type = resolveItemType(item);
    if (!type) {
      return false;
    }
    const uint16_t rotatedId = Services::resolveRotateTarget(
        clientData_, *type, static_cast<uint16_t>(item->getServerId()),
        backwards);
    if (rotatedId == 0) {
      return false;
    }
    const Domain::ItemType *rotatedType = nullptr;
    if (clientData_) {
      rotatedType = clientData_->getItemTypeByServerId(rotatedId);
      if (!rotatedType) {
        return false;
      }
    }

    historyManager_->beginOperation(desc, Domain::History::ActionType::Other,
                                    nullptr);
    historyManager_->recordTileAndNeighborsBefore(map_, pos);

    item->setServerId(rotatedId);
    if (rotatedType) {
      item->setType(rotatedType);
      item->setClientId(rotatedType->client_id);
    }

    tile->markDirty();
    historyManager_->endOperation(map_, nullptr);
    notifyTilesMutated({pos});
    return true;
  };

  if (preferredItem) {
    if (canSwitchDoorAt(pos, preferredItem)) {
      return switchDoorAt(pos, preferredItem);
    }
    auto *item = resolveMutableTileItem(tile, preferredItem);
    return item && applyItemRotate(item, "Rotate item");
  }

  for (auto it = tile->getItems().rbegin(); it != tile->getItems().rend();
       ++it) {
    if (!*it) {
      continue;
    }
    if (canSwitchDoorAt(pos, it->get())) {
      return switchDoorAt(pos, it->get());
    }
    if (applyItemRotate(it->get(), "Rotate item")) {
      return true;
    }
  }

  if (auto *ground = tile->getGround()) {
    if (applyItemRotate(ground, "Rotate ground")) {
      return true;
    }
  }

  if (auto *creature = tile->getCreature()) {
    const int32_t oldDir = ((creature->direction % 4) + 4) % 4;
    const int32_t newDir = (oldDir + (backwards ? 3 : 1)) % 4;
    if (newDir == oldDir) {
      return false;
    }
    historyManager_->beginOperation("Rotate creature",
                                    Domain::History::ActionType::Other,
                                    nullptr);
    historyManager_->recordTileBefore(pos, tile);
    creature->direction = newDir;
    tile->markDirty();
    historyManager_->endOperation(map_, nullptr);
    notifyTilesMutated({pos});
    return true;
  }

  return false;
}

DoorBrush *BrushController::getDoorBrushForType(DoorType type) const {
  switch (type) {
    case DoorType::Normal:
      return normalDoorBrush_.get();
    case DoorType::NormalAlt:
      return normalAltDoorBrush_ ? normalAltDoorBrush_.get()
                                 : normalDoorBrush_.get();
    case DoorType::Locked:
      return lockedDoorBrush_.get();
    case DoorType::Quest:
      return questDoorBrush_.get();
    case DoorType::Magic:
      return magicDoorBrush_.get();
    case DoorType::Archway:
      return archwayBrush_.get();
    case DoorType::Window:
      return windowBrush_.get();
    case DoorType::HatchWindow:
      return hatchWindowBrush_ ? hatchWindowBrush_.get() : windowBrush_.get();
    case DoorType::Undefined:
      return nullptr;
    }
  return nullptr;
}

} // namespace MapEditor::Brushes
