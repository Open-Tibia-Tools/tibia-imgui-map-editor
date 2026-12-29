#include "WallDoorHandler.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallConnectivityRebuilder.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/HouseMetrics.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <type_traits>
#include <vector>

namespace MapEditor::Brushes {

namespace {

bool isRealDoorType(DoorType type) noexcept {
  return type == DoorType::Normal || type == DoorType::NormalAlt ||
         type == DoorType::Locked || type == DoorType::Quest ||
         type == DoorType::Magic;
}

Domain::Item *resolveDoorItem(Domain::Tile &tile,
                              const Domain::Item *preferredItem,
                              const WallDoorHandler &handler,
                              const WallBrush &brush) {
  if (preferredItem) {
    for (const auto &item : tile.getItems()) {
      if (item.get() == preferredItem &&
          handler
              .findDoorForItem(brush, static_cast<uint16_t>(item->getServerId()))
              .has_value()) {
        return item.get();
      }
    }
  }

  for (auto it = tile.getItems().rbegin(); it != tile.getItems().rend(); ++it) {
    if (*it &&
        handler
            .findDoorForItem(brush, static_cast<uint16_t>((*it)->getServerId()))
            .has_value()) {
      return it->get();
    }
  }

  return nullptr;
}

template <typename TileT>
auto findBaseWallItemForDoor(const WallDoorHandler &handler,
                             const BrushRegistry &registry,
                             const WallBrush &brush, TileT &tile, DoorType type,
                             bool open, bool preferLocked)
    -> std::conditional_t<std::is_const_v<TileT>, const Domain::Item *,
                          Domain::Item *> {
  using ItemPtr = std::conditional_t<std::is_const_v<TileT>,
                                     const Domain::Item *, Domain::Item *>;
  ItemPtr fallback = nullptr;
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }

    const auto *itemBrush = WallBrush::resolveWallBrushForItem(*item, registry);
    if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration ||
        !brush.connectsTo(itemBrush)) {
      continue;
    }

    const auto itemId = static_cast<uint16_t>(item->getServerId());
    const auto alignment = brush.getAlignmentForItem(itemId);
    if (!alignment ||
        !handler.selectDoorItem(brush, *alignment, type, open, preferLocked)
             .has_value()) {
      continue;
    }

    if (handler.findDoorForItem(brush, itemId).has_value()) {
      fallback = item.get();
    } else {
      return item.get();
    }
  }
  return fallback;
}

bool updateDoorDecorations(const BrushRegistry &registry, Domain::Tile &tile,
                           Domain::Item *baseItem, WallAlign alignment,
                           DoorType type, bool open, bool preferLocked) {
  return WallConnectivityRebuilder::updateConsecutiveDecorations(
      registry, tile, baseItem,
      [alignment, type, open, preferLocked](const WallBrush &decorationBrush,
                                            const Domain::Item &)
          -> std::optional<uint16_t> {
        if (const auto decorationDoor = decorationBrush.getDoorItemForAlign(
                alignment, type, open, preferLocked);
            decorationDoor.has_value()) {
          return static_cast<uint16_t>(decorationDoor->getItem());
        }
        return std::nullopt;
      });
}

} // namespace

WallDoorHandler::WallDoorHandler(BrushRegistry &registry) noexcept
    : registry_(registry) {}

std::optional<DoorNode>
WallDoorHandler::findDoorForItem(const WallBrush &brush,
                                 uint16_t itemId) const {
  std::optional<DoorNode> foundDoor;
  brush.visitRedirectChain([&](const WallBrush &candidate) {
    if (const auto ownDoor = candidate.findOwnDoorForItem(itemId)) {
      foundDoor = ownDoor;
      return true;
    }
    return false;
  });
  return foundDoor;
}

std::optional<DoorNode>
WallDoorHandler::selectDoorItem(const WallBrush &brush, WallAlign align,
                                DoorType type, bool open,
                                bool preferLocked) const {
  std::optional<DoorNode> bestMatch;
  int bestRank = -1;

  brush.visitRedirectChain([&](const WallBrush &candidate) {
    const auto &doors = candidate.getDoorNodes()[static_cast<size_t>(align)];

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

std::optional<DoorNode>
WallDoorHandler::selectArchwayDoor(const WallBrush &brush, WallAlign align,
                                   const Domain::Position &pos,
                                   const Domain::ChunkedMap *map) const {
  if (!map) {
    return std::nullopt;
  }

  std::vector<DoorNode> archways;
  brush.visitRedirectChain([&](const WallBrush &candidate) {
    const auto &doors = candidate.getDoorNodes()[static_cast<size_t>(align)];
    for (const auto &door : doors) {
      if (door.type == DoorType::Archway) {
        archways.push_back(door);
      }
    }
    return false;
  });

  if (archways.size() < 2) {
    return std::nullopt;
  }

  const auto &firstArch = archways[0];
  const auto &secondArch = archways[1];
  auto tileHasArch = [](const Domain::Tile *t, const DoorNode &arch) -> bool {
    if (!t) {
      return false;
    }
    for (const auto &item : t->getItems()) {
      if (item && std::find(arch.items.begin(), arch.items.end(),
                            item->getServerId()) != arch.items.end()) {
        return true;
      }
    }
    return false;
  };

  if (align == WallAlign::Horizontal) {
    if (tileHasArch(map->getTile(pos.x - 1, pos.y, pos.z), firstArch)) {
      return secondArch;
    }
    if (tileHasArch(map->getTile(pos.x + 1, pos.y, pos.z), secondArch)) {
      return firstArch;
    }
    return firstArch;
  }

  if (align == WallAlign::Vertical) {
    if (tileHasArch(map->getTile(pos.x, pos.y - 1, pos.z), firstArch)) {
      return secondArch;
    }
    if (tileHasArch(map->getTile(pos.x, pos.y + 1, pos.z), secondArch)) {
      return firstArch;
    }
    return firstArch;
  }

  return firstArch;
}

std::optional<uint16_t> WallDoorHandler::previewDoorItem(
    const WallBrush &brush, const Domain::Tile &tile, DoorType type, bool open,
    bool preferLocked, const Domain::ChunkedMap *map) const {
  const Domain::Item *target = findBaseWallItemForDoor(
      *this, registry_, brush, tile, type, open, preferLocked);
  if (!target) {
    return std::nullopt;
  }

  const auto alignment =
      brush.getAlignmentForItem(static_cast<uint16_t>(target->getServerId()));
  if (!alignment) {
    return std::nullopt;
  }

  auto door = selectDoorItem(brush, *alignment, type, open, preferLocked);
  if (type == DoorType::Archway && map) {
    if (const auto arch =
            selectArchwayDoor(brush, *alignment, tile.getPosition(), map)) {
      door = arch;
    }
  }
  if (!door || door->getItem() == 0) {
    return std::nullopt;
  }
  return static_cast<uint16_t>(door->getItem());
}

bool WallDoorHandler::canApplyDoor(const WallBrush &brush,
                                   const Domain::Tile &tile, DoorType type,
                                   bool open, bool preferLocked) const {
  return findBaseWallItemForDoor(*this, registry_, brush, tile, type, open,
                                 preferLocked) != nullptr;
}

bool WallDoorHandler::applyDoor(const WallBrush &brush, Domain::ChunkedMap &map,
                                Domain::Tile &tile, DoorType type, bool open,
                                bool preferLocked, BrushId ownerBrushId,
                                bool autoAssignDoorId) const {
  auto *baseWallItem = findBaseWallItemForDoor(*this, registry_, brush, tile,
                                               type, open, preferLocked);
  if (!baseWallItem) {
    return false;
  }

  const auto alignment = brush.getAlignmentForItem(
      static_cast<uint16_t>(baseWallItem->getServerId()));
  if (!alignment.has_value()) {
    return false;
  }

  auto baseDoor = selectDoorItem(brush, *alignment, type, open, preferLocked);
  if (!baseDoor.has_value()) {
    return false;
  }

  if (type == DoorType::Archway) {
    if (const auto arch =
            selectArchwayDoor(brush, *alignment, tile.getPosition(), &map)) {
      baseDoor = arch;
    }
  }

  const auto targetBrushId =
      ownerBrushId != InvalidBrushId
          ? ownerBrushId
          : (baseWallItem->getOwnerBrushId() != InvalidBrushId
                 ? baseWallItem->getOwnerBrushId()
                 : registry_.getBrushId(&brush));
  const auto newDoorItemId = static_cast<uint16_t>(baseDoor->getItem());
  const bool itemChanged =
      baseWallItem->getServerId() != newDoorItemId ||
      baseWallItem->getOwnerBrushId() != targetBrushId;
  if (itemChanged) {
    WallConnectivityRebuilder::updateWallItemVisualsKeepingOrder(
        tile, baseWallItem, registry_, newDoorItemId, targetBrushId);
  }

  bool doorIdChanged = false;
  if (!isRealDoorType(type)) {
    if (baseWallItem->getDoorId() != 0) {
      baseWallItem->setDoorId(0);
      doorIdChanged = true;
    }
  } else if (autoAssignDoorId && tile.isHouseTile() &&
             baseWallItem->getDoorId() == 0) {
    if (const auto *house = map.getHouse(tile.getHouseId())) {
      const uint8_t freeDoorId = Domain::findEmptyHouseDoorId(map, *house);
      if (freeDoorId != 0) {
        baseWallItem->setDoorId(freeDoorId);
        doorIdChanged = true;
      }
    }
  }

  const bool decoChanged = updateDoorDecorations(
      registry_, tile, baseWallItem, *alignment, type, open, preferLocked);

  if (itemChanged || doorIdChanged || decoChanged) {
    tile.markDirty();
    map.markChanged();
    return true;
  }
  return false;
}

bool WallDoorHandler::removeDoor(const WallBrush &brush,
                                 Domain::ChunkedMap &map, Domain::Tile &tile,
                                 const Domain::Item *preferredItem) const {
  auto *targetItem = resolveDoorItem(tile, preferredItem, *this, brush);
  if (!targetItem) {
    return false;
  }

  const auto itemId = static_cast<uint16_t>(targetItem->getServerId());
  const auto currentDoor = findDoorForItem(brush, itemId);
  if (!currentDoor) {
    return false;
  }

  const auto alignment =
      brush.getAlignmentForItem(itemId).value_or(currentDoor->alignment);
  const auto replacementId = brush.getWallItemForAlign(alignment);
  if (replacementId == 0) {
    return false;
  }

  const auto ownerBrushId = targetItem->getOwnerBrushId() != InvalidBrushId
                                ? targetItem->getOwnerBrushId()
                                : registry_.getBrushId(&brush);
  WallConnectivityRebuilder::updateWallItemVisualsKeepingOrder(
      tile, targetItem, registry_, replacementId, ownerBrushId);
  if (targetItem->getDoorId() != 0) {
    targetItem->setDoorId(0);
  }

  WallConnectivityRebuilder::updateConsecutiveDecorations(
      registry_, tile, targetItem,
      [alignment](const WallBrush &decorationBrush,
                  const Domain::Item &) -> std::optional<uint16_t> {
        const auto id = decorationBrush.getWallItemForAlign(alignment);
        return id != 0 ? std::optional<uint16_t>(id) : std::nullopt;
      });

  tile.markDirty();
  map.markChanged();
  return true;
}

bool WallDoorHandler::switchDoor(const WallBrush &brush,
                                 Domain::ChunkedMap &map, Domain::Tile &tile,
                                 const Domain::Item *preferredItem,
                                 bool preferLocked) const {
  auto *targetItem = resolveDoorItem(tile, preferredItem, *this, brush);
  if (!targetItem) {
    return false;
  }

  const auto itemId = static_cast<uint16_t>(targetItem->getServerId());
  const auto currentDoor = findDoorForItem(brush, itemId);
  if (!currentDoor) {
    return false;
  }

  const auto alignment =
      brush.getAlignmentForItem(itemId).value_or(currentDoor->alignment);
  const auto replacement = selectDoorItem(brush, alignment, currentDoor->type,
                                          !currentDoor->isOpen, preferLocked);
  if (!replacement || replacement->isOpen == currentDoor->isOpen ||
      replacement->getItem() == 0 ||
      replacement->getItem() == targetItem->getServerId()) {
    return false;
  }

  const auto replacementId = static_cast<uint16_t>(replacement->getItem());
  WallConnectivityRebuilder::updateWallItemVisualsKeepingOrder(
      tile, targetItem, registry_, replacementId,
      targetItem->getOwnerBrushId());

  updateDoorDecorations(registry_, tile, targetItem, alignment,
                        replacement->type, replacement->isOpen, preferLocked);

  tile.markDirty();
  map.markChanged();
  return true;
}

WallDoorHandler::TileDoorToggleResult
WallDoorHandler::tryToggleAnyDoorOnTile(Domain::Tile &tile,
                                        bool preferLocked) const {
  TileDoorToggleResult result;
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }
    const auto *itemBrush = WallBrush::resolveWallBrushForItem(*item, registry_);
    if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration) {
      continue;
    }
    const auto itemId = static_cast<uint16_t>(item->getServerId());
    const auto door = findDoorForItem(*itemBrush, itemId);
    if (!door.has_value()) {
      continue;
    }
    result.sawDoor = true;
    const auto align =
        itemBrush->getAlignmentForItem(itemId).value_or(door->alignment);
    const auto toggled = selectDoorItem(*itemBrush, align, door->type,
                                        !door->isOpen, preferLocked);
    if (!toggled || toggled->isOpen == door->isOpen ||
        toggled->getItem() == 0 || toggled->getItem() == itemId) {
      continue;
    }
    const auto ownerId = item->getOwnerBrushId() != InvalidBrushId
                             ? item->getOwnerBrushId()
                             : registry_.getBrushId(itemBrush);
    Domain::Item *targetItem = item.get();
    WallConnectivityRebuilder::updateWallItemVisualsKeepingOrder(
        tile, targetItem, registry_, static_cast<uint16_t>(toggled->getItem()),
        ownerId);
    updateDoorDecorations(registry_, tile, targetItem, align, toggled->type,
                          toggled->isOpen, preferLocked);
    tile.markDirty();
    result.toggled = true;
    return result;
  }
  return result;
}

} // namespace MapEditor::Brushes
