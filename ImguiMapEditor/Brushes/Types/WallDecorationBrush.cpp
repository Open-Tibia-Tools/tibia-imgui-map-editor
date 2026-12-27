#include "WallDecorationBrush.h"
#include "BrushUtils.h"
#include "Domain/Tile.h"
#include "Domain/Item.h"
#include "Domain/ChunkedMap.h"

namespace MapEditor::Brushes {

uint16_t WallDecorationBrush::getPreviewItemId() const {
  if (const auto id = getWallItemForAlign(WallAlign::Horizontal); id != 0) {
    return id;
  }
  for (size_t i = 0; i < kWallAlignCount; ++i) {
    if (const auto id = getWallItemForAlign(static_cast<WallAlign>(i));
        id != 0) {
      return id;
    }
  }
  return getLookId();
}

bool WallDecorationBrush::applyToTile(Domain::Tile &tile,
                                      const DrawContext &ctx) const {
  bool hasMatchingBase = false;
  for (size_t index = 0; index < tile.getItemCount(); ++index) {
    const auto *item = tile.getItem(index);
    if (!item) {
      continue;
    }
    const auto *baseBrush =
        WallBrush::resolveWallBrushForItem(*item, getBrushRegistry());
    if (baseBrush && baseBrush->getType() != BrushType::WallDecoration &&
        baseBrush->getAlignmentForItem(static_cast<uint16_t>(item->getServerId()))
            .has_value()) {
      hasMatchingBase = true;
      break;
    }
  }

  const bool removedExisting =
      tile.removeItemsIf([this](const Domain::Item *item) {
        return ownsItem(item);
      }) > 0;
  if (!hasMatchingBase) {
    if (removedExisting) {
      tile.markDirty();
    }
    return removedExisting;
  }

  bool insertedAny = false;
  for (size_t index = 0; index < tile.getItemCount(); ++index) {
    auto *item = tile.getItem(index);
    if (!item) {
      continue;
    }

    const auto *baseBrush =
        WallBrush::resolveWallBrushForItem(*item, getBrushRegistry());
    if (!baseBrush || baseBrush->getType() == BrushType::WallDecoration) {
      continue;
    }

    const auto alignment =
        baseBrush->getAlignmentForItem(static_cast<uint16_t>(item->getServerId()));
    if (!alignment.has_value()) {
      continue;
    }

    uint16_t decorationId = 0;
    if (const auto door =
            baseBrush->findDoorForItem(static_cast<uint16_t>(item->getServerId()));
        door.has_value()) {
      if (const auto decorationDoor = getDoorItemForAlign(
              *alignment, door->type, door->isOpen, door->isLocked);
          decorationDoor.has_value()) {
        decorationId = static_cast<uint16_t>(decorationDoor->getItem());
      }
    } else {
      decorationId = getWallItemForAlign(*alignment, ctx.rng);
    }

    if (decorationId == 0) {
      continue;
    }

    auto decoration = Types::createTypedItem(ctx, decorationId);
    const Domain::Item *baseItem = item;
    const Domain::Item *decorationPtr = decoration.get();
    tile.insertAfterMaintainingTier(index, std::move(decoration));
    insertedAny = true;
    if (tile.getItem(index) != baseItem ||
        (index + 1u < tile.getItemCount() &&
         tile.getItem(index + 1u) == decorationPtr)) {
      ++index;
    }
  }

  if (removedExisting || insertedAny) {
    tile.markDirty();
    return true;
  }
  return false;
}

bool WallDecorationBrush::removeFromTile(Domain::Tile &tile) const {
  const bool removed =
      tile.removeItemsIf([this](const Domain::Item *item) {
        return ownsItem(item);
      }) > 0;
  if (removed) {
    tile.markDirty();
  }
  return removed;
}

bool WallDecorationBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                               const DrawContext &ctx) {
  if (!tile || !applyToTile(*tile, ctx)) {
    return false;
  }
  map.markChanged();
  return true;
}

bool WallDecorationBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile || !removeFromTile(*tile)) {
    return false;
  }
  map.markChanged();
  return true;
}

bool WallDecorationBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                                 const DrawContext &) {
  return undraw(map, tile);
}

} // namespace MapEditor::Brushes
