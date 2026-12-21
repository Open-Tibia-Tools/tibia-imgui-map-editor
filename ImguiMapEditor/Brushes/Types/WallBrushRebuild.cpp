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

namespace MapEditor::Brushes {

extern const std::array<std::tuple<int, int, WallNeighbor>, 4> kWallNeighbors;

void WallBrush::updateConsecutiveDecorations(
    Domain::Tile &tile, Domain::Item *baseItem,
    const std::function<std::optional<uint16_t>(const WallBrush &,
                                                const Domain::Item &)>
        &resolveItemId) const {
  if (!baseItem) {
    return;
  }

  size_t baseIndex = tile.getItemCount();
  for (size_t index = 0; index < tile.getItemCount(); ++index) {
    if (tile.getItem(index) == baseItem) {
      baseIndex = index;
      break;
    }
  }
  if (baseIndex == tile.getItemCount()) {
    return;
  }

  std::vector<const Domain::Item *> itemsToRemove;
  for (size_t index = baseIndex + 1; index < tile.getItemCount(); ++index) {
    auto *item = tile.getItem(index);
    if (!item) {
      continue;
    }
    const auto *decorationBrush =
        WallBrush::resolveWallBrushForItem(*item, registry_);
    if (!decorationBrush ||
        decorationBrush->getType() != BrushType::WallDecoration) {
      break;
    }
    const auto itemId = resolveItemId(*decorationBrush, *item);
    if (!itemId.has_value()) {
      continue;
    }
    if (*itemId != 0) {
      const auto ownerBrushId = item->getOwnerBrushId() != InvalidBrushId
                                    ? item->getOwnerBrushId()
                                    : registry_.getBrushId(decorationBrush);
      Types::updateItemVisuals(*item, registry_, *itemId, ownerBrushId);
      continue;
    }
    itemsToRemove.push_back(item);
  }

  if (!itemsToRemove.empty()) {
    tile.removeItemsIf([&itemsToRemove](const Domain::Item *item) {
      return std::find(itemsToRemove.begin(), itemsToRemove.end(), item) !=
             itemsToRemove.end();
    });
  }
}

void WallBrush::rebuildTile(Domain::ChunkedMap &map,
                            const Domain::Position &pos,
                            std::mt19937 *rng) const {
  if (getType() == BrushType::WallDecoration) {
    return;
  }

  auto *tile = map.getTile(pos);
  if (!tile || !tileHasWallGroup(tile)) {
    return;
  }

  struct BaseWallEntry {
    Domain::Item *item = nullptr;
    const WallBrush *brush = nullptr;
    DoorType doorType = DoorType::Undefined;
    bool isOpen = false;
    bool isLocked = false;
    std::optional<WallAlign> alignment;
    BrushId ownerBrushId = InvalidBrushId;
  };

  std::vector<BaseWallEntry> baseWalls;
  for (const auto &item : tile->getItems()) {
    if (!item || isWallHateMeItem(static_cast<uint16_t>(item->getServerId()))) {
      continue;
    }

    const auto *itemBrush = resolveWallBrushForItem(*item, registry_);
    if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration ||
        !connectsTo(itemBrush)) {
      continue;
    }

    const auto itemId = static_cast<uint16_t>(item->getServerId());
    auto align = itemBrush->findAlignmentForItem(itemId);
    if (!align.has_value()) {
      align = findAlignmentForItem(itemId);
    }
    if (align == WallAlign::Untouchable) {
      continue;
    }

    BaseWallEntry entry;
    entry.item = item.get();
    entry.brush = itemBrush;
    entry.alignment = align;
    entry.ownerBrushId = item->getOwnerBrushId() != InvalidBrushId
                             ? item->getOwnerBrushId()
                             : registry_.getBrushId(itemBrush);

    auto door = itemBrush->findDoorForItem(itemId);
    if (!door.has_value()) {
      door = findDoorForItem(itemId);
    }
    if (door.has_value()) {
      entry.doorType = door->type;
      entry.isOpen = door->isOpen;
      entry.isLocked = door->isLocked;
      entry.alignment = door->alignment;
    }
    baseWalls.push_back(entry);
  }

  if (baseWalls.empty()) {
    return;
  }

  // Compute neighbor bitmask (same encoding as RME: N=1, W=2, E=4, S=8)
  WallNeighbor neighbors = WallNeighbor::None;
  for (const auto &[dx, dy, bit] : kWallNeighbors) {
    const auto *neighborTile = map.getTile(pos.x + dx, pos.y + dy, pos.z);
    if (tileHasWallGroup(neighborTile)) {
      neighbors |= bit;
    }
  }

  // Two-pass alignment: try full table first, then half table (RME parity)
  const Services::Brushes::WallLookupService lookupService;
  const auto fullAlign = lookupService.getFullType(neighbors);
  const auto halfAlign = lookupService.getHalfType(neighbors);

  bool anyDirty = false;
  for (const auto &entry : baseWalls) {
    const WallBrush *targetBrush = entry.brush ? entry.brush : this;
    auto resolvedAlignment = fullAlign;
    uint16_t replacementId = 0;

    if (entry.doorType != DoorType::Undefined) {
      if (entry.alignment &&
          (*entry.alignment == fullAlign || *entry.alignment == halfAlign)) {
        replacementId = static_cast<uint16_t>(entry.item->getServerId());
        resolvedAlignment = *entry.alignment;
      } else {
        if (entry.alignment) {
          if (const auto door = targetBrush->selectDoorItem(
                  *entry.alignment, entry.doorType, entry.isOpen,
                  entry.isLocked)) {
            replacementId = static_cast<uint16_t>(door->getItem());
            resolvedAlignment = *entry.alignment;
          }
        }
        if (replacementId == 0) {
          if (const auto door = targetBrush->selectDoorItem(
                  fullAlign, entry.doorType, entry.isOpen, entry.isLocked)) {
            replacementId = static_cast<uint16_t>(door->getItem());
            resolvedAlignment = fullAlign;
          }
        }
        if (replacementId == 0 && halfAlign != fullAlign) {
          if (const auto door = targetBrush->selectDoorItem(
                  halfAlign, entry.doorType, entry.isOpen, entry.isLocked)) {
            replacementId = static_cast<uint16_t>(door->getItem());
            resolvedAlignment = halfAlign;
          }
        }
      }
    }

    if (replacementId == 0) {
      replacementId = targetBrush->selectWallItem(fullAlign, rng);
      resolvedAlignment = fullAlign;
    }
    if (replacementId == 0 && halfAlign != fullAlign) {
      replacementId = targetBrush->selectWallItem(halfAlign, rng);
      resolvedAlignment = halfAlign;
    }
    if (replacementId == 0) {
      replacementId = targetBrush->selectWallItem(WallAlign::Horizontal, rng);
      resolvedAlignment = WallAlign::Horizontal;
    }

    if (replacementId == 0) {
      continue;
    }

    if (entry.item->getServerId() != replacementId ||
        entry.item->getOwnerBrushId() != entry.ownerBrushId) {
      Types::updateItemVisuals(*entry.item, registry_, replacementId,
                               entry.ownerBrushId);
      anyDirty = true;
    }

    targetBrush->updateConsecutiveDecorations(
        *tile, entry.item,
        [resolvedAlignment, doorType = entry.doorType, isOpen = entry.isOpen,
         isLocked = entry.isLocked](const WallBrush &decorationBrush,
                                    const Domain::Item &)
            -> std::optional<uint16_t> {
          if (doorType != DoorType::Undefined) {
            if (const auto decorationDoor =
                    decorationBrush.getDoorItemForAlign(
                        resolvedAlignment, doorType, isOpen, isLocked);
                decorationDoor.has_value()) {
              return static_cast<uint16_t>(decorationDoor->getItem());
            }
            return std::nullopt;
          }
          return decorationBrush.getWallItemForAlign(resolvedAlignment);
        });
  }

  if (anyDirty) {
    tile->markDirty();
  }
}

bool WallBrush::connectsTo(const IBrush *brush) const {
  if (brush == this) {
    return true;
  }

  const auto *wallBrush = dynamic_cast<const WallBrush *>(brush);
  if (!wallBrush) {
    return false;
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

  bool found = false;
  for (const auto &item : tile->getItems()) {
    if (!item) {
      continue;
    }
    const auto itemId = static_cast<uint16_t>(item->getServerId());
    // WallHateMe items break wall connections across the whole tile
    if (isWallHateMeItem(itemId)) {
      return false;
    }
    if (isWallGroupItem(itemId)) {
      found = true;
    }
  }
  return found;
}

} // namespace MapEditor::Brushes
