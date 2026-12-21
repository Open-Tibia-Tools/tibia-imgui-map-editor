#include "WallBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/BrushSettingsService.h"
#include "Services/Brushes/WallLookupService.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <unordered_set>
#include <iostream>

namespace MapEditor::Brushes {

extern const std::array<std::tuple<int, int, WallNeighbor>, 4> kWallNeighbors;

void WallBrush::rebuildTile(Domain::ChunkedMap &map,
                            const Domain::Position &pos,
                            std::mt19937 *rng) const {
  auto *tile = map.getTile(pos);
  if (!tile || !tileHasWallGroup(tile)) {
    return;
  }

  DoorType currentDoorType = DoorType::Undefined;
  bool isOpen = false;
  bool isLocked = false;
  std::optional<WallAlign> currentAlignment;
  BrushId currentOwnerBrushId = registry_.getBrushId(this);
  Domain::Item *baseItem = nullptr;
  std::vector<Domain::Item *> duplicateBaseItems;
  for (const auto &item : tile->getItems()) {
    if (!item) {
      continue;
    }

    const auto *itemBrush = resolveWallBrushForItem(*item, registry_);
    if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration ||
        !connectsTo(itemBrush)) {
      continue;
    }

    if (!baseItem) {
      baseItem = item.get();
      currentAlignment = findAlignmentForItem(item->getServerId());
    } else {
      duplicateBaseItems.push_back(item.get());
    }

    if (const auto door = findDoorForItem(item->getServerId())) {
      currentDoorType = door->type;
      isOpen = door->isOpen;
      isLocked = door->isLocked;
      currentAlignment = door->alignment;
      if (item->getOwnerBrushId() != InvalidBrushId) {
        currentOwnerBrushId = item->getOwnerBrushId();
      }
    }
  }

  if (!baseItem) {
    return;
  }

  if (pos == Domain::Position{118, 27, 7}) {
    std::cout << "[DEBUG] rebuildTile called on (118, 27, 7)\n";
  }

  // Compute neighbor bitmask (same encoding as RME: N=1, W=2, E=4, S=8)
  WallNeighbor neighbors = WallNeighbor::None;
  for (const auto &[dx, dy, bit] : kWallNeighbors) {
    const auto *neighborTile = map.getTile(pos.x + dx, pos.y + dy, pos.z);
    const bool hasWall = tileHasWallGroup(neighborTile);
    if (pos == Domain::Position{118, 27, 7}) {
      std::cout << "  Neighbor dx=" << dx << " dy=" << dy << " hasWall=" << hasWall << "\n";
    }
    if (hasWall) {
      neighbors |= bit;
    }
  }

  // Two-pass alignment: try full table first, then half table (RME parity)
  static const Services::Brushes::WallLookupService lookupService;
  const auto fullAlign = lookupService.getFullType(neighbors);
  const auto halfAlign = lookupService.getHalfType(neighbors);

  auto resolvedAlignment = fullAlign;
  uint16_t replacementId = 0;

  if (currentDoorType != DoorType::Undefined) {
    if (currentAlignment && (*currentAlignment == fullAlign || *currentAlignment == halfAlign) && baseItem) {
      replacementId = baseItem->getServerId();
      resolvedAlignment = *currentAlignment;
    } else {
      if (currentAlignment) {
        if (const auto door =
                selectDoorItem(*currentAlignment, currentDoorType, isOpen, isLocked)) {
          replacementId = static_cast<uint16_t>(door->getItem());
          resolvedAlignment = *currentAlignment;
        }
      }

      if (replacementId == 0) {
        if (const auto door =
                selectDoorItem(fullAlign, currentDoorType, isOpen, isLocked)) {
          replacementId = static_cast<uint16_t>(door->getItem());
          resolvedAlignment = fullAlign;
        }
      }

      // Half table fallback for doors
      if (replacementId == 0 && halfAlign != fullAlign) {
        if (const auto door =
                selectDoorItem(halfAlign, currentDoorType, isOpen, isLocked)) {
          replacementId = static_cast<uint16_t>(door->getItem());
          resolvedAlignment = halfAlign;
        }
      }
    }
  }

  // Wall item selection with two-pass fallback
  if (replacementId == 0) {
    replacementId = selectWallItem(fullAlign, rng);
    resolvedAlignment = fullAlign;
  }
  if (replacementId == 0 && halfAlign != fullAlign) {
    replacementId = selectWallItem(halfAlign, rng);
    resolvedAlignment = halfAlign;
  }
  if (replacementId == 0) {
    replacementId = selectWallItem(WallAlign::Horizontal, rng);
    resolvedAlignment = WallAlign::Horizontal;
  }

  if (replacementId == 0) {
    return;
  }

  Types::updateItemVisuals(*baseItem, registry_, replacementId,
                           currentOwnerBrushId);

  updateConsecutiveDecorations(
      *tile, baseItem,
      [resolvedAlignment, currentDoorType, isOpen, isLocked](
          const WallBrush &decorationBrush, const Domain::Item &) -> uint16_t {
        if (currentDoorType != DoorType::Undefined) {
          if (const auto decorationDoor =
                  decorationBrush.getDoorItemForAlign(resolvedAlignment,
                                                      currentDoorType, isOpen,
                                                      isLocked);
              decorationDoor.has_value()) {
            return static_cast<uint16_t>(decorationDoor->getItem());
          }

          return 0;
        }

        return decorationBrush.getWallItemForAlign(resolvedAlignment);
      });

  if (!duplicateBaseItems.empty()) {
    tile->removeItemsIf([&duplicateBaseItems](const Domain::Item *item) {
      return std::find(duplicateBaseItems.begin(), duplicateBaseItems.end(),
                       item) != duplicateBaseItems.end();
    });
  }

  tile->markDirty();
}

bool WallBrush::connectsTo(const IBrush *brush) const {
  if (brush == this) {
    return true;
  }

  const auto *wallBrush = dynamic_cast<const WallBrush *>(brush);
  if (!wallBrush) {
    return false;
  }

  // Wall decoration brushes connect to any wall brush
  if (getType() == BrushType::WallDecoration || wallBrush->getType() == BrushType::WallDecoration) {
    return true;
  }

  // Redirect friends (bidirectional)
  if (redirectNames_.contains(wallBrush->normalizedName_) ||
      wallBrush->redirectNames_.contains(normalizedName_)) {
    return true;
  }
  // Non-redirect friends (bidirectional)
  if (friendNames_.contains(wallBrush->normalizedName_) ||
      wallBrush->friendNames_.contains(normalizedName_)) {
    return true;
  }
  return false;
}

bool WallBrush::tileHasWallGroup(const Domain::Tile *tile) const {
  if (!tile) {
    return false;
  }

  for (const auto &item : tile->getItems()) {
    if (!item) {
      continue;
    }
    // WallHateMe items break wall connections
    if (wallHateMeItems_.contains(item->getServerId())) {
      continue;
    }
    if (isWallGroupItem(item->getServerId())) {
      return true;
    }
  }
  return false;
}

} // namespace MapEditor::Brushes
