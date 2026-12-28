#include "WallBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/Brushes/WallLookupService.h"
#include <algorithm>
#include <array>
#include <functional>
#include <tuple>

namespace MapEditor::Brushes {

extern const std::array<std::tuple<int, int, WallNeighbor>, 4> kWallNeighbors;

void WallBrush::updateWallItemVisualsKeepingOrder(
    Domain::Tile &tile, Domain::Item *wallItem, const BrushRegistry &registry,
    uint16_t newId, BrushId ownerBrushId) {
  if (!wallItem) {
    return;
  }

  const auto oldTier = Domain::getItemStackTier(wallItem->getType());
  Types::updateItemVisuals(*wallItem, registry, newId, ownerBrushId);
  const auto newTier = Domain::getItemStackTier(wallItem->getType());

  if (oldTier == newTier) {
    tile.markDirty();
    return;
  }

  size_t baseIndex = tile.getItemCount();
  for (size_t i = 0; i < tile.getItemCount(); ++i) {
    if (tile.getItem(i) == wallItem) {
      baseIndex = i;
      break;
    }
  }
  if (baseIndex >= tile.getItemCount()) {
    tile.markDirty();
    return;
  }

  auto extractedBase = tile.removeItem(baseIndex);
  std::vector<std::unique_ptr<Domain::Item>> extractedDecos;
  while (baseIndex < tile.getItemCount()) {
    const auto *nextItem = tile.getItem(baseIndex);
    if (!nextItem) {
      break;
    }
    const auto *decoBrush =
        WallBrush::resolveWallBrushForItem(*nextItem, registry);
    if (!decoBrush || decoBrush->getType() != BrushType::WallDecoration) {
      break;
    }
    extractedDecos.push_back(tile.removeItem(baseIndex));
  }

  const Domain::Item *basePtr = extractedBase.get();
  tile.addStackedItem(std::move(extractedBase));

  size_t anchorIdx = tile.getItemCount();
  for (size_t i = 0; i < tile.getItemCount(); ++i) {
    if (tile.getItem(i) == basePtr) {
      anchorIdx = i;
      break;
    }
  }
  const Domain::Item *anchorPtr = basePtr;
  for (auto &deco : extractedDecos) {
    const Domain::Item *decoPtr = deco.get();
    tile.insertAfterMaintainingTier(anchorIdx, std::move(deco));
    if (anchorIdx + 1u < tile.getItemCount() &&
        tile.getItem(anchorIdx + 1u) == decoPtr) {
      ++anchorIdx;
      anchorPtr = decoPtr;
    } else if (anchorIdx < tile.getItemCount() &&
               tile.getItem(anchorIdx) != anchorPtr) {
      ++anchorIdx;
    }
  }
  tile.markDirty();
}

bool WallBrush::updateConsecutiveDecorations(
    Domain::Tile &tile, Domain::Item *baseItem,
    const std::function<std::optional<uint16_t>(const WallBrush &,
                                                const Domain::Item &)>
        &resolveItemId) const {
  if (!baseItem) {
    return false;
  }

  size_t baseIndex = tile.getItemCount();
  for (size_t index = 0; index < tile.getItemCount(); ++index) {
    if (tile.getItem(index) == baseItem) {
      baseIndex = index;
      break;
    }
  }
  if (baseIndex == tile.getItemCount()) {
    return false;
  }

  bool changed = false;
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
      if (item->getServerId() != *itemId ||
          item->getOwnerBrushId() != ownerBrushId) {
        Types::updateItemVisuals(*item, registry_, *itemId, ownerBrushId);
        changed = true;
      }
      continue;
    }
    itemsToRemove.push_back(item);
  }

  if (!itemsToRemove.empty()) {
    const size_t removed =
        tile.removeItemsIf([&itemsToRemove](const Domain::Item *item) {
          return std::find(itemsToRemove.begin(), itemsToRemove.end(), item) !=
                 itemsToRemove.end();
        });
    if (removed > 0) {
      changed = true;
    }
  }
  return changed;
}

void WallBrush::rebuildTile(Domain::ChunkedMap &map,
                            const Domain::Position &pos,
                            std::mt19937 *rng) const {
  if (getType() == BrushType::WallDecoration) {
    return;
  }

  auto *tile = map.getTile(pos);
  if (!tile) {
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

  const Services::Brushes::WallLookupService lookupService;
  bool anyDirty = false;
  for (const auto &entry : baseWalls) {
    const WallBrush *targetBrush = entry.brush ? entry.brush : this;

    // Compute neighbor bitmask per targetBrush so non-transitive friend chains
    // (A-B-C) preserve B's own connections when A triggers a rebuild.
    WallNeighbor neighbors = WallNeighbor::None;
    for (const auto &[dx, dy, bit] : kWallNeighbors) {
      const auto *neighborTile = map.getTile(pos.x + dx, pos.y + dy, pos.z);
      if (targetBrush->tileHasWallGroup(neighborTile)) {
        neighbors |= bit;
      }
    }

    const auto fullAlign = lookupService.getFullType(neighbors);
    const auto halfAlign = lookupService.getHalfType(neighbors);
    auto resolvedAlignment = fullAlign;
    uint16_t replacementId = 0;

    // Two-pass alignment matching Redux wall_border_calculator.cpp:
    // Pass 0 tries fullAlign strictly before Pass 1 falls back to halfAlign,
    // so e.g. Pole (halfAlign) upgrades to WestEnd (fullAlign) when available.
    const std::array<WallAlign, 2> passes{fullAlign, halfAlign};
    for (size_t pass = 0; pass < passes.size() && replacementId == 0; ++pass) {
      if (pass == 1 && halfAlign == fullAlign) {
        break;
      }
      const WallAlign bt = passes[pass];
      if (entry.alignment && *entry.alignment == bt) {
        replacementId = static_cast<uint16_t>(entry.item->getServerId());
        resolvedAlignment = bt;
        break;
      }
      if (entry.doorType != DoorType::Undefined) {
        if (const auto door = targetBrush->selectDoorItem(
                bt, entry.doorType, entry.isOpen, entry.isLocked)) {
          replacementId = static_cast<uint16_t>(door->getItem());
          resolvedAlignment = bt;
        }
      } else {
        const uint16_t wallId = targetBrush->selectWallItem(bt, rng);
        if (wallId != 0) {
          replacementId = wallId;
          resolvedAlignment = bt;
        }
      }
    }

    if (replacementId == 0 && entry.alignment.has_value()) {
      // Preserve existing door / 2nd archway pillar / Pole-only wall.
      replacementId = static_cast<uint16_t>(entry.item->getServerId());
      resolvedAlignment = *entry.alignment;
    }

    if (replacementId == 0) {
      continue;
    }

    if (entry.item->getServerId() != replacementId ||
        entry.item->getOwnerBrushId() != entry.ownerBrushId) {
      updateWallItemVisualsKeepingOrder(*tile, entry.item, registry_,
                                        replacementId, entry.ownerBrushId);
      anyDirty = true;
    }

    const bool decoChanged = targetBrush->updateConsecutiveDecorations(
        *tile, entry.item,
        [resolvedAlignment, doorType = entry.doorType, isOpen = entry.isOpen,
         isLocked = entry.isLocked, rng](const WallBrush &decorationBrush,
                                         const Domain::Item &decoItem)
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
          if (const auto currentDecoAlign = decorationBrush.getAlignmentForItem(
                  static_cast<uint16_t>(decoItem.getServerId()));
              currentDecoAlign.has_value() &&
              *currentDecoAlign == resolvedAlignment) {
            return std::nullopt;
          }
          return decorationBrush.getWallItemForAlign(resolvedAlignment, rng);
        });
    anyDirty = anyDirty || decoChanged;
  }

  if (anyDirty) {
    tile->markDirty();
  }
}

bool WallBrush::connectsTo(const IBrush *brush) const {
  if (brush == this) {
    return true;
  }

  const auto *wallBrush = asBrush<WallBrush>(brush);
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

bool WallBrush::isHateItemForGroup(uint16_t itemId) const {
  if (!isWallHateMeItem(itemId)) {
    return false;
  }
  if (isWallGroupItem(itemId) || wallHateMeItems_.contains(itemId)) {
    return true;
  }
  for (const auto *brush : registry_.getAllBrushes()) {
    const auto *wb = asBrush<WallBrush>(brush);
    if (wb && wb != this && wb->getType() != BrushType::WallDecoration &&
        connectsTo(wb) && wb->wallHateMeItems_.contains(itemId)) {
      return true;
    }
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
    // WallHateMe items belonging to this wall group break connections.
    if (isHateItemForGroup(itemId)) {
      return false;
    }
    if (isWallGroupItem(itemId)) {
      found = true;
    }
  }
  return found;
}

} // namespace MapEditor::Brushes
