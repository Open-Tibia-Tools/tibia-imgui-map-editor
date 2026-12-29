#include "WallConnectivityRebuilder.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Brushes/WallLookupService.h"
#include <algorithm>
#include <array>
#include <memory>
#include <tuple>
#include <vector>

namespace MapEditor::Brushes {

namespace {

constexpr std::array<std::tuple<int, int, WallNeighbor>, 4> kWallNeighbors{{
    {0, -1, WallNeighbor::North},
    {-1, 0, WallNeighbor::West},
    {1, 0, WallNeighbor::East},
    {0, 1, WallNeighbor::South},
}};

struct BaseWallEntry {
  Domain::Item *item = nullptr;
  const WallBrush *brush = nullptr;
  DoorType doorType = DoorType::Undefined;
  bool isOpen = false;
  bool isLocked = false;
  std::optional<WallAlign> alignment;
  BrushId ownerBrushId = InvalidBrushId;
};

struct ResolvedWallReplacement {
  uint16_t itemId = 0;
  WallAlign alignment = WallAlign::Pole;
};

std::vector<BaseWallEntry> collectBaseWallEntries(const BrushRegistry &registry,
                                                  const WallBrush &brush,
                                                  Domain::Tile &tile) {
  std::vector<BaseWallEntry> baseWalls;
  for (const auto &item : tile.getItems()) {
    if (!item ||
        brush.isWallHateMeItem(static_cast<uint16_t>(item->getServerId()))) {
      continue;
    }

    const auto *itemBrush = WallBrush::resolveWallBrushForItem(*item, registry);
    if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration ||
        !brush.connectsTo(itemBrush)) {
      continue;
    }

    const auto itemId = static_cast<uint16_t>(item->getServerId());
    auto align = itemBrush->getAlignmentForItem(itemId);
    if (!align.has_value()) {
      align = brush.getAlignmentForItem(itemId);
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
                             : registry.getBrushId(itemBrush);

    auto door = itemBrush->findDoorForItem(itemId);
    if (!door.has_value()) {
      door = brush.findDoorForItem(itemId);
    }
    if (door.has_value()) {
      entry.doorType = door->type;
      entry.isOpen = door->isOpen;
      entry.isLocked = door->isLocked;
      entry.alignment = door->alignment;
    }
    baseWalls.push_back(entry);
  }
  return baseWalls;
}

WallNeighbor computeNeighborMask(const WallConnectivityRebuilder &rebuilder,
                                 const WallBrush &targetBrush,
                                 const Domain::ChunkedMap &map,
                                 const Domain::Position &pos) {
  WallNeighbor neighbors = WallNeighbor::None;
  for (const auto &[dx, dy, bit] : kWallNeighbors) {
    const auto *neighborTile = map.getTile(pos.x + dx, pos.y + dy, pos.z);
    if (rebuilder.tileHasWallGroup(targetBrush, neighborTile)) {
      neighbors |= bit;
    }
  }
  return neighbors;
}

ResolvedWallReplacement resolveWallReplacement(
    const BaseWallEntry &entry, const WallBrush &targetBrush,
    WallNeighbor neighbors,
    const Services::Brushes::WallLookupService &lookupService,
    std::mt19937 *rng) {
  const auto fullAlign = lookupService.getFullType(neighbors);
  const auto halfAlign = lookupService.getHalfType(neighbors);
  ResolvedWallReplacement resolved{.itemId = 0, .alignment = fullAlign};

  // Two-pass alignment matching Redux wall_border_calculator.cpp:
  // Pass 0 tries fullAlign strictly before Pass 1 falls back to halfAlign,
  // so e.g. Pole (halfAlign) upgrades to WestEnd (fullAlign) when available.
  const std::array<WallAlign, 2> passes{fullAlign, halfAlign};
  for (size_t pass = 0; pass < passes.size() && resolved.itemId == 0; ++pass) {
    if (pass == 1 && halfAlign == fullAlign) {
      break;
    }
    const WallAlign bt = passes[pass];
    if (entry.alignment && *entry.alignment == bt) {
      resolved.itemId = static_cast<uint16_t>(entry.item->getServerId());
      resolved.alignment = bt;
      break;
    }
    if (entry.doorType != DoorType::Undefined) {
      if (const auto door = targetBrush.getDoorItemForAlign(
              bt, entry.doorType, entry.isOpen, entry.isLocked)) {
        resolved.itemId = static_cast<uint16_t>(door->getItem());
        resolved.alignment = bt;
      }
    } else {
      const uint16_t wallId = targetBrush.getWallItemForAlign(bt, rng);
      if (wallId != 0) {
        resolved.itemId = wallId;
        resolved.alignment = bt;
      }
    }
  }

  if (resolved.itemId == 0 && entry.alignment.has_value()) {
    // Preserve existing door / 2nd archway pillar / Pole-only wall.
    resolved.itemId = static_cast<uint16_t>(entry.item->getServerId());
    resolved.alignment = *entry.alignment;
  }
  return resolved;
}

bool syncEntryDecorations(const BrushRegistry &registry, Domain::Tile &tile,
                          const BaseWallEntry &entry,
                          WallAlign resolvedAlignment, std::mt19937 *rng) {
  return WallConnectivityRebuilder::updateConsecutiveDecorations(
      registry, tile, entry.item,
      [resolvedAlignment, doorType = entry.doorType, isOpen = entry.isOpen,
       isLocked = entry.isLocked, rng](const WallBrush &decorationBrush,
                                       const Domain::Item &decoItem)
          -> std::optional<uint16_t> {
        if (doorType != DoorType::Undefined) {
          if (const auto decorationDoor = decorationBrush.getDoorItemForAlign(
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
}

} // namespace

WallConnectivityRebuilder::WallConnectivityRebuilder(
    BrushRegistry &registry) noexcept
    : registry_(registry) {}

void WallConnectivityRebuilder::rebuildAround(
    const WallBrush &brush, Domain::ChunkedMap &map,
    const Domain::Position &center) const {
  if (brush.getType() == BrushType::WallDecoration) {
    return;
  }
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      rebuildTile(brush, map, {center.x + dx, center.y + dy, center.z});
    }
  }
}

void WallConnectivityRebuilder::rebuildTiles(
    const WallBrush &brush, Domain::ChunkedMap &map,
    std::span<const Domain::Position> positions, std::mt19937 *rng) const {
  for (const auto &pos : positions) {
    rebuildTile(brush, map, pos, rng);
  }
}

void WallConnectivityRebuilder::rebuildTile(const WallBrush &brush,
                                            Domain::ChunkedMap &map,
                                            const Domain::Position &pos,
                                            std::mt19937 *rng) const {
  if (brush.getType() == BrushType::WallDecoration) {
    return;
  }

  auto *tile = map.getTile(pos);
  if (!tile) {
    return;
  }

  const auto baseWalls = collectBaseWallEntries(registry_, brush, *tile);
  if (baseWalls.empty()) {
    return;
  }

  const Services::Brushes::WallLookupService lookupService;
  bool anyDirty = false;
  for (const auto &entry : baseWalls) {
    const WallBrush *targetBrush = entry.brush ? entry.brush : &brush;

    // Compute neighbor bitmask per targetBrush so non-transitive friend chains
    // (A-B-C) preserve B's own connections when A triggers a rebuild.
    const WallNeighbor neighbors =
        computeNeighborMask(*this, *targetBrush, map, pos);
    const auto resolved = resolveWallReplacement(
        entry, *targetBrush, neighbors, lookupService, rng);
    if (resolved.itemId == 0) {
      continue;
    }

    if (entry.item->getServerId() != resolved.itemId ||
        entry.item->getOwnerBrushId() != entry.ownerBrushId) {
      updateWallItemVisualsKeepingOrder(*tile, entry.item, registry_,
                                        resolved.itemId, entry.ownerBrushId);
      anyDirty = true;
    }

    if (syncEntryDecorations(registry_, *tile, entry, resolved.alignment, rng)) {
      anyDirty = true;
    }
  }

  if (anyDirty) {
    tile->markDirty();
  }
}

bool WallConnectivityRebuilder::isWallGroupItem(const WallBrush &brush,
                                                uint16_t itemId) const {
  for (auto *candidate : registry_.getBrushesForItem(itemId)) {
    const auto *wallBrush = asBrush<WallBrush>(candidate);
    if (wallBrush && wallBrush->getType() != BrushType::WallDecoration &&
        brush.connectsTo(wallBrush)) {
      return true;
    }
  }

  return brush.getAlignmentForItem(itemId).has_value();
}

bool WallConnectivityRebuilder::isHateItemForGroup(const WallBrush &brush,
                                                   uint16_t itemId) const {
  if (!brush.isWallHateMeItem(itemId)) {
    return false;
  }
  if (isWallGroupItem(brush, itemId) ||
      brush.getWallHateMeItems().contains(itemId)) {
    return true;
  }
  for (const auto *candidate : registry_.getAllBrushes()) {
    const auto *wb = asBrush<WallBrush>(candidate);
    if (wb && wb != &brush && wb->getType() != BrushType::WallDecoration &&
        brush.connectsTo(wb) && wb->getWallHateMeItems().contains(itemId)) {
      return true;
    }
  }
  return false;
}

bool WallConnectivityRebuilder::tileHasWallGroup(
    const WallBrush &brush, const Domain::Tile *tile) const {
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
    if (isHateItemForGroup(brush, itemId)) {
      return false;
    }
    if (isWallGroupItem(brush, itemId)) {
      found = true;
    }
  }
  return found;
}

void WallConnectivityRebuilder::updateWallItemVisualsKeepingOrder(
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

bool WallConnectivityRebuilder::updateConsecutiveDecorations(
    const BrushRegistry &registry, Domain::Tile &tile, Domain::Item *baseItem,
    const std::function<std::optional<uint16_t>(const WallBrush &,
                                                const Domain::Item &)>
        &resolveItemId) {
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
        WallBrush::resolveWallBrushForItem(*item, registry);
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
                                    : registry.getBrushId(decorationBrush);
      if (item->getServerId() != *itemId ||
          item->getOwnerBrushId() != ownerBrushId) {
        Types::updateItemVisuals(*item, registry, *itemId, ownerBrushId);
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

} // namespace MapEditor::Brushes
