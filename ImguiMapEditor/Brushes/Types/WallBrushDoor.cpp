#include "WallBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <array>
#include <functional>

namespace MapEditor::Brushes {

namespace {

bool isRealDoorType(DoorType type) noexcept {
  return type == DoorType::Normal || type == DoorType::NormalAlt ||
         type == DoorType::Locked || type == DoorType::Quest ||
         type == DoorType::Magic;
}

uint8_t findEmptyDoorId(const Domain::ChunkedMap &map,
                        const Domain::House &house) {
  std::array<bool, 256> used{};
  used[0] = true;
  for (const auto &pos : house.tiles) {
    const auto *t = map.getTile(pos);
    if (!t) {
      continue;
    }
    for (const auto &item : t->getItems()) {
      if (item) {
        const uint32_t did = item->getDoorId();
        if (did > 0 && did < used.size()) {
          used[did] = true;
        }
      }
    }
  }
  for (size_t id = 1; id < used.size(); ++id) {
    if (!used[id]) {
      return static_cast<uint8_t>(id);
    }
  }
  return 0;
}

Domain::Item *resolveDoorItem(Domain::Tile &tile,
                              const Domain::Item *preferredItem,
                              const WallBrush &brush) {
  if (preferredItem) {
    for (const auto &item : tile.getItems()) {
      if (item.get() == preferredItem &&
          brush.findDoorForItem(item->getServerId()).has_value()) {
        return item.get();
      }
    }
  }

  for (auto it = tile.getItems().rbegin(); it != tile.getItems().rend(); ++it) {
    if (*it && brush.findDoorForItem((*it)->getServerId()).has_value()) {
      return it->get();
    }
  }

  return nullptr;
}

} // namespace

std::optional<uint16_t> WallBrush::previewDoorItem(const Domain::Tile &tile,
                                                    DoorType type, bool open,
                                                    bool preferLocked) const {
  const Domain::Item *fallback = nullptr;
  const Domain::Item *baseWallItem = nullptr;
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }

    const auto *itemBrush = resolveWallBrushForItem(*item, registry_);
    if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration ||
        !connectsTo(itemBrush)) {
      continue;
    }

    const auto alignment = findAlignmentForItem(item->getServerId());
    if (!alignment ||
        !selectDoorItem(*alignment, type, open, preferLocked).has_value()) {
      continue;
    }

    if (findDoorForItem(item->getServerId()).has_value()) {
      fallback = item.get();
    } else {
      baseWallItem = item.get();
      break;
    }
  }

  const Domain::Item *target = baseWallItem ? baseWallItem : fallback;
  if (!target) {
    return std::nullopt;
  }

  const auto alignment = findAlignmentForItem(target->getServerId());
  if (!alignment) {
    return std::nullopt;
  }

  const auto door = selectDoorItem(*alignment, type, open, preferLocked);
  if (!door || door->getItem() == 0) {
    return std::nullopt;
  }
  return static_cast<uint16_t>(door->getItem());
}

bool WallBrush::canApplyDoor(const Domain::Tile &tile, DoorType type, bool open,
                             bool preferLocked) const {
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }

    const auto *itemBrush = resolveWallBrushForItem(*item, registry_);
    if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration ||
        !connectsTo(itemBrush)) {
      continue;
    }

    const auto alignment = findAlignmentForItem(item->getServerId());
    if (!alignment.has_value()) {
      continue;
    }

    if (selectDoorItem(*alignment, type, open, preferLocked).has_value()) {
      return true;
    }
  }

  return false;
}

bool WallBrush::applyDoor(Domain::ChunkedMap &map, Domain::Tile &tile,
                          DoorType type, bool open, bool preferLocked,
                          BrushId ownerBrushId,
                          bool autoAssignDoorId) const {
  auto *baseWallItem = [&]() -> Domain::Item * {
    Domain::Item *fallback = nullptr;
    for (const auto &item : tile.getItems()) {
      if (!item) {
        continue;
      }

      const auto *itemBrush = resolveWallBrushForItem(*item, registry_);
      if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration ||
          !connectsTo(itemBrush)) {
        continue;
      }

      if (const auto alignment = findAlignmentForItem(item->getServerId());
          alignment && selectDoorItem(*alignment, type, open, preferLocked).has_value()) {
        const bool isAlreadyDoor = findDoorForItem(item->getServerId()).has_value();
        if (isAlreadyDoor) {
          fallback = item.get();
        } else {
          return item.get();
        }
      }
    }

    return fallback;
  }();

  if (!baseWallItem) {
    return false;
  }

  const auto alignment = findAlignmentForItem(baseWallItem->getServerId());
  if (!alignment.has_value()) {
    return false;
  }

  auto baseDoor = selectDoorItem(*alignment, type, open, preferLocked);
  if (!baseDoor.has_value()) {
    return false;
  }

  if (type == DoorType::Archway) {
    std::vector<DoorNode> archways;
    visitWallRedirectChain([&](const WallBrush &brush) {
      const auto &doors = brush.doorNodes_[static_cast<size_t>(*alignment)];
      for (const auto &door : doors) {
        if (door.type == DoorType::Archway) {
          archways.push_back(door);
        }
      }
      return false;
    });

    if (archways.size() >= 2) {
      const auto firstArch = archways[0];
      const auto secondArch = archways[1];
      const auto &pos = tile.getPosition();

      baseDoor = firstArch;

      if (*alignment == WallAlign::Horizontal) {
        const auto *westTile = map.getTile(pos.x - 1, pos.y, pos.z);
        bool westIsFirst = false;
        if (westTile) {
          for (const auto &item : westTile->getItems()) {
            if (item && std::find(firstArch.items.begin(), firstArch.items.end(), item->getServerId()) != firstArch.items.end()) {
              westIsFirst = true;
              break;
            }
          }
        }
        if (westIsFirst) {
          baseDoor = secondArch;
        } else {
          const auto *eastTile = map.getTile(pos.x + 1, pos.y, pos.z);
          bool eastIsSecond = false;
          if (eastTile) {
            for (const auto &item : eastTile->getItems()) {
              if (item && std::find(secondArch.items.begin(), secondArch.items.end(), item->getServerId()) != secondArch.items.end()) {
                eastIsSecond = true;
                break;
              }
            }
          }
          if (eastIsSecond) {
            baseDoor = firstArch;
          }
        }
      } else if (*alignment == WallAlign::Vertical) {
        const auto *northTile = map.getTile(pos.x, pos.y - 1, pos.z);
        bool northIsFirst = false;
        if (northTile) {
          for (const auto &item : northTile->getItems()) {
            if (item && std::find(firstArch.items.begin(), firstArch.items.end(), item->getServerId()) != firstArch.items.end()) {
              northIsFirst = true;
              break;
            }
          }
        }
        if (northIsFirst) {
          baseDoor = secondArch;
        } else {
          const auto *southTile = map.getTile(pos.x, pos.y + 1, pos.z);
          bool southIsSecond = false;
          if (southTile) {
            for (const auto &item : southTile->getItems()) {
              if (item && std::find(secondArch.items.begin(), secondArch.items.end(), item->getServerId()) != secondArch.items.end()) {
                southIsSecond = true;
                break;
              }
            }
          }
          if (southIsSecond) {
            baseDoor = firstArch;
          }
        }
      }
    }
  }

  const auto targetBrushId =
      ownerBrushId != InvalidBrushId
          ? ownerBrushId
          : (baseWallItem->getOwnerBrushId() != InvalidBrushId
                 ? baseWallItem->getOwnerBrushId()
                 : registry_.getBrushId(this));
  const auto newDoorItemId = static_cast<uint16_t>(baseDoor->getItem());
  const bool itemChanged =
      baseWallItem->getServerId() != newDoorItemId ||
      baseWallItem->getOwnerBrushId() != targetBrushId;
  if (itemChanged) {
    Types::updateItemVisuals(*baseWallItem, registry_, newDoorItemId,
                             targetBrushId);
  }

  bool doorIdAssigned = false;
  if (autoAssignDoorId && tile.isHouseTile() && isRealDoorType(type) &&
      baseWallItem->getDoorId() == 0) {
    if (auto *house = const_cast<Domain::ChunkedMap &>(map).getHouse(
            tile.getHouseId())) {
      if (const uint8_t freeDoorId = findEmptyDoorId(map, *house);
          freeDoorId != 0) {
        baseWallItem->setDoorId(freeDoorId);
        doorIdAssigned = true;
      }
    }
  }

  updateConsecutiveDecorations(
      tile, baseWallItem,
      [alignment = *alignment, type, open, preferLocked](
          const WallBrush &decorationBrush, const Domain::Item &)
          -> std::optional<uint16_t> {
        if (const auto decorationDoor =
                decorationBrush.getDoorItemForAlign(alignment, type, open,
                                                    preferLocked);
            decorationDoor.has_value()) {
          return static_cast<uint16_t>(decorationDoor->getItem());
        }

        return std::nullopt;
      });

  if (itemChanged || doorIdAssigned) {
    tile.markDirty();
    map.markChanged();
    return true;
  }
  return false;
}

bool WallBrush::removeDoor(Domain::ChunkedMap &map, Domain::Tile &tile,
                           const Domain::Item *preferredItem) const {
  auto *targetItem = resolveDoorItem(tile, preferredItem, *this);
  if (!targetItem) {
    return false;
  }

  const auto currentDoor = findDoorForItem(targetItem->getServerId());
  if (!currentDoor) {
    return false;
  }

  const auto alignment =
      findAlignmentForItem(targetItem->getServerId()).value_or(currentDoor->alignment);
  const auto replacementId = selectWallItem(alignment);
  if (replacementId == 0) {
    return false;
  }

  const auto ownerBrushId = targetItem->getOwnerBrushId() != InvalidBrushId
                                ? targetItem->getOwnerBrushId()
                                : registry_.getBrushId(this);
  Types::updateItemVisuals(*targetItem, registry_, replacementId, ownerBrushId);

  updateConsecutiveDecorations(
      tile, targetItem,
      [alignment](const WallBrush &decorationBrush,
                  const Domain::Item &) -> std::optional<uint16_t> {
        const auto id = decorationBrush.getWallItemForAlign(alignment);
        return id != 0 ? std::optional<uint16_t>(id) : std::nullopt;
      });

  tile.markDirty();
  map.markChanged();
  return true;
}

bool WallBrush::switchDoor(Domain::ChunkedMap &map, Domain::Tile &tile,
                           const Domain::Item *preferredItem,
                           bool preferLocked) const {
  auto *targetItem = resolveDoorItem(tile, preferredItem, *this);

  if (!targetItem) {
    return false;
  }

  const auto currentDoor = findDoorForItem(targetItem->getServerId());
  if (!currentDoor) {
    return false;
  }

  const auto alignment =
      findAlignmentForItem(targetItem->getServerId()).value_or(currentDoor->alignment);
  const auto replacement =
      selectDoorItem(alignment, currentDoor->type, !currentDoor->isOpen, preferLocked);
  if (!replacement || replacement->getItem() == 0) {
    return false;
  }

  const auto replacementId = static_cast<uint16_t>(replacement->getItem());
  Types::updateItemVisuals(*targetItem, registry_, replacementId,
                           targetItem->getOwnerBrushId());

  updateConsecutiveDecorations(
      tile, targetItem,
      [alignment, replacement, preferLocked](const WallBrush &decorationBrush,
                                             const Domain::Item &)
          -> std::optional<uint16_t> {
        if (const auto decorationDoor =
                decorationBrush.getDoorItemForAlign(alignment, replacement->type,
                                                    replacement->isOpen,
                                                    preferLocked);
            decorationDoor.has_value()) {
          return static_cast<uint16_t>(decorationDoor->getItem());
        }

        return std::nullopt;
      });

  tile.markDirty();
  map.markChanged();
  return true;
}

std::optional<DoorNode> WallBrush::findDoorForItem(uint16_t itemId) const {
  std::optional<DoorNode> foundDoor;
  visitWallRedirectChain([&](const WallBrush &brush) {
    if (const auto it = brush.doorNodesByItemId_.find(itemId);
        it != brush.doorNodesByItemId_.end()) {
      foundDoor = it->second;
      return true;
    }
    return false;
  });
  return foundDoor;
}

std::optional<DoorNode> WallBrush::getDoorItemForAlign(WallAlign align,
                                                       DoorType type, bool open,
                                                       bool preferLocked) const {
  return selectDoorItem(align, type, open, preferLocked);
}

std::optional<DoorNode> WallBrush::selectDoorItem(WallAlign align,
                                                  DoorType type, bool open,
                                                  bool preferLocked) const {
  std::optional<DoorNode> bestMatch;
  int bestRank = -1;

  visitWallRedirectChain([&](const WallBrush &brush) {
    const auto &doors = brush.doorNodes_[static_cast<size_t>(align)];

    for (const auto &door : doors) {
      if (door.type != type) {
        continue;
      }

      const int rank = (door.isOpen == open)
                           ? ((open || door.isLocked == preferLocked) ? 3 : 2)
                           : 1;
      if (rank > bestRank) {
        bestMatch = door;
        bestRank = rank;
        if (bestRank == 3) {
          return true;
        }
      }
    }

    return false;
  });

  return bestMatch;
}

} // namespace MapEditor::Brushes
