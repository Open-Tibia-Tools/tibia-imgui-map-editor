#include "DoodadBrush.h"

#include "BrushUtils.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/DoodadPlacementPlanner.h"
#include "Brushes/Types/DoodadRedoBorderPlanner.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/BrushSettingsService.h"
#include "Services/TileMetadataTransfer.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::Brushes {

namespace {

std::vector<WallBrush *> collectNonDecoWallBrushes(const BrushRegistry &registry,
                                                   uint16_t serverId) {
  std::vector<WallBrush *> result;
  if (serverId == 0) {
    return result;
  }
  for (auto *b : registry.getBrushesForItem(serverId)) {
    if (auto *wb = asBrush<WallBrush>(b);
        wb && wb->getType() != BrushType::WallDecoration) {
      if (std::find(result.begin(), result.end(), wb) == result.end()) {
        result.push_back(wb);
      }
    }
  }
  return result;
}

void addGroundBrushesForItem(const BrushRegistry &registry,
                             const Domain::Item *item,
                             std::unordered_set<const IBrush *> &seen,
                             std::vector<GroundBrush *> &out) {
  if (!item) {
    return;
  }
  if (const auto ownerId = item->getOwnerBrushId(); ownerId != InvalidBrushId) {
    if (auto *gb = asBrush<GroundBrush>(registry.getBrushById(ownerId))) {
      if (seen.insert(gb).second) {
        out.push_back(gb);
      }
    }
  }
  for (auto *b :
       registry.getBrushesForItem(static_cast<uint16_t>(item->getServerId()))) {
    if (auto *gb = asBrush<GroundBrush>(b)) {
      if (seen.insert(gb).second) {
        out.push_back(gb);
      }
    }
  }
}

void addWallBrushesForItem(const BrushRegistry &registry,
                           const Domain::Item *item,
                           std::unordered_set<const IBrush *> &seen,
                           std::vector<WallBrush *> &out) {
  if (!item) {
    return;
  }
  if (const auto ownerId = item->getOwnerBrushId(); ownerId != InvalidBrushId) {
    if (auto *wb = asBrush<WallBrush>(registry.getBrushById(ownerId));
        wb && wb->getType() != BrushType::WallDecoration) {
      if (seen.insert(wb).second) {
        out.push_back(wb);
      }
    }
  }
  for (auto *wb : collectNonDecoWallBrushes(
           registry, static_cast<uint16_t>(item->getServerId()))) {
    if (seen.insert(wb).second) {
      out.push_back(wb);
    }
  }
}

// Snapshot-safe two-phase rebuild: never holds a Tile* or iterates tile->items_
// across GroundBrush/WallBrush rebuilds that may reallocate items_ or remove tile.
void rebuildBrushesAtPosition(Domain::ChunkedMap &map, BrushRegistry &registry,
                              const Domain::Position &position,
                              std::mt19937 *rng) {
  if (!isDoodadPositionInBounds(position, &map)) {
    return;
  }

  std::unordered_set<const IBrush *> seenGround;
  std::vector<GroundBrush *> groundBrushes;
  bool tileHasGround = false;

  if (const auto *tile = map.getTile(position)) {
    tileHasGround = tile->hasGround();
    if (tileHasGround) {
      addGroundBrushesForItem(registry, tile->getGround(), seenGround,
                              groundBrushes);
    }
    for (const auto &item : tile->getItems()) {
      addGroundBrushesForItem(registry, item.get(), seenGround, groundBrushes);
    }
  }

  // On void or groundless tiles, collect surrounding ground brushes so outer
  // borders toward void are generated and stale borders are cleaned up.
  if (!tileHasGround) {
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) {
          continue;
        }
        const Domain::Position neighborPos{position.x + dx, position.y + dy,
                                           position.z};
        if (!isDoodadPositionInBounds(neighborPos, &map)) {
          continue;
        }
        if (const auto *neighbor = map.getTile(neighborPos);
            neighbor && neighbor->hasGround()) {
          addGroundBrushesForItem(registry, neighbor->getGround(), seenGround,
                                  groundBrushes);
        }
      }
    }
  }

  for (auto *gb : groundBrushes) {
    gb->rebuildTile(map, position, rng);
  }

  std::unordered_set<const IBrush *> seenWalls;
  std::vector<WallBrush *> wallBrushes;
  if (const auto *tile = map.getTile(position)) {
    for (const auto &item : tile->getItems()) {
      addWallBrushesForItem(registry, item.get(), seenWalls, wallBrushes);
    }
  }

  for (auto *wb : wallBrushes) {
    wb->rebuildTile(map, position, rng);
  }
}

void recordRedoBorderTouch(
    const BrushRegistry &registry,
    std::vector<DoodadRedoBorderTouch> &touches,
    std::unordered_map<Domain::Position, size_t> &touchIndexes,
    const Domain::Position &position, uint16_t serverId,
    const Domain::ItemType *itemType) {
  const auto [it, inserted] = touchIndexes.emplace(position, touches.size());
  if (inserted) {
    touches.push_back({.position = position});
  }

  auto &touch = touches[it->second];
  if (itemType && itemType->isGround()) {
    touch.placedGround = true;
  } else if (isNonDecoWallBrushItem(registry, serverId)) {
    touch.placedWall = true;
  }
}

bool itemOwnerNeedsRedoBorders(const BrushRegistry &registry,
                               const Domain::Item *item) {
  if (!item) {
    return false;
  }
  if (const auto ownerId = item->getOwnerBrushId(); ownerId != InvalidBrushId) {
    if (const auto *owner = registry.getBrushById(ownerId)) {
      return owner->getType() == BrushType::Doodad &&
             owner->needsBorderUpdate();
    }
    return false;
  }
  for (const auto *b :
       registry.getBrushesForItem(static_cast<uint16_t>(item->getServerId()))) {
    if (b && b->getType() == BrushType::Doodad && b->needsBorderUpdate()) {
      return true;
    }
  }
  return false;
}

} // namespace

bool DoodadBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  return undraw(map, tile, EraseOptions{}, true);
}

bool DoodadBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  const EraseOptions options{
      .matchingBrushOnly =
          ctx.brushSettings && ctx.brushSettings->getDoodadBrushEraseLike(),
      .preserveComplexItems =
          !ctx.brushSettings || ctx.brushSettings->getEraserLeaveUniqueItems(),
  };
  const bool autoBorder =
      !ctx.brushSettings || ctx.brushSettings->getAutoBorder();
  return undraw(map, tile, options, autoBorder);
}

bool DoodadBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         EraseOptions options, bool autoBorder) {
  if (!tile) {
    return false;
  }

  const Domain::Position pos = tile->getPosition();
  bool removedAny = false;
  bool needsRedo = redoBorders_;
  DoodadRedoBorderTouch redoTouch{.position = pos};

  if (tile->getGround() && shouldEraseDoodadItem(tile->getGround(), options)) {
    redoTouch.placedGround = true;
    if (!needsRedo && itemOwnerNeedsRedoBorders(registry_, tile->getGround())) {
      needsRedo = true;
    }
    tile->removeGround();
    Services::TileMetadata::clearGroundMetadata(*tile);
    removedAny = true;
  }

  removedAny =
      tile->removeItemsIf(
          [this, &redoTouch, &needsRedo, options](const Domain::Item *item) {
            if (!shouldEraseDoodadItem(item, options)) {
              return false;
            }
            if (isNonDecoWallBrushItem(
                    registry_, static_cast<uint16_t>(item->getServerId()))) {
              redoTouch.placedWall = true;
            }
            if (!needsRedo && itemOwnerNeedsRedoBorders(registry_, item)) {
              needsRedo = true;
            }
            return true;
          }) > 0 ||
      removedAny;

  if (!removedAny) {
    return false;
  }

  if (Domain::canPruneEmptyTile(map, *tile)) {
    map.removeTile(pos);
  }
  map.markChanged();

  if (!needsRedo || !autoBorder) {
    return true;
  }

  const auto redoPositions = buildDoodadRedoBorderPositions(
      std::span<const DoodadRedoBorderTouch>(&redoTouch, 1), &map);
  for (const auto &position : redoPositions) {
    rebuildBrushesAtPosition(map, registry_, position, nullptr);
  }
  return true;
}

bool DoodadBrush::applyErasePlan(Domain::ChunkedMap &map, const ErasePlan &plan,
                                 EraseOptions options, bool autoBorder) const {
  bool removedAny = false;

  for (const auto &position : plan.positions) {
    if (!isDoodadPositionInBounds(position, &map)) {
      continue;
    }
    auto *tile = map.getTile(position);
    if (!tile) {
      continue;
    }

    bool tileModified = false;
    if (tile->getGround() &&
        shouldEraseDoodadItem(tile->getGround(), options)) {
      tile->removeGround();
      Services::TileMetadata::clearGroundMetadata(*tile);
      tileModified = true;
    }

    if (tile->removeItemsIf([this, options](const Domain::Item *item) {
          return shouldEraseDoodadItem(item, options);
        }) > 0) {
      tileModified = true;
    }

    if (tileModified) {
      removedAny = true;
      if (Domain::canPruneEmptyTile(map, *tile)) {
        map.removeTile(position);
      }
    }
  }

  if (!removedAny) {
    return false;
  }

  map.markChanged();

  if (autoBorder && !plan.redoTouches.empty()) {
    for (const auto &position :
         buildDoodadRedoBorderPositions(plan.redoTouches, &map)) {
      rebuildBrushesAtPosition(map, registry_, position, nullptr);
    }
  }

  return true;
}

bool DoodadBrush::shouldEraseDoodadItem(const Domain::Item *item,
                                        EraseOptions options) const {
  if (!item) {
    return false;
  }
  if (options.preserveComplexItems && item->hasSpecialAttributes()) {
    return false;
  }
  if (options.matchingBrushOnly) {
    return ownsItem(item);
  }

  if (const auto ownerBrushId = item->getOwnerBrushId();
      ownerBrushId != InvalidBrushId) {
    if (const auto *ownerBrush = registry_.getBrushById(ownerBrushId)) {
      return ownerBrush->getType() == BrushType::Doodad;
    }
  }

  for (auto *brush :
       registry_.getBrushesForItem(static_cast<uint16_t>(item->getServerId()))) {
    if (brush && brush->getType() == BrushType::Doodad) {
      return true;
    }
  }

  return false;
}

bool DoodadBrush::applyPlacementLayout(Domain::ChunkedMap &map,
                                       const Domain::Position &center,
                                       const DoodadLayout &layout,
                                       const DrawContext &ctx) const {
  return applyPlacementPlan(map, center, {.layout = layout}, ctx);
}

bool DoodadBrush::applyPlacementPlan(Domain::ChunkedMap &map,
                                     const Domain::Position &center,
                                     const PlacementPlan &plan,
                                     const DrawContext &ctx) const {
  const bool doAutoBorder =
      !ctx.brushSettings || ctx.brushSettings->getAutoBorder();
  std::vector<DoodadRedoBorderTouch> redoTouches;
  if (redoBorders_ && doAutoBorder) {
    redoTouches = plan.redoTouches;
  }
  const bool hasPlannedRedoTouches = !redoTouches.empty();
  std::unordered_map<Domain::Position, size_t> fallbackRedoTouchIndexes;
  bool placedAny = false;

  for (const auto &layoutTile : plan.layout) {
    const Domain::Position absolutePosition(
        center.x + layoutTile.relativePosition.x,
        center.y + layoutTile.relativePosition.y,
        static_cast<int16_t>(static_cast<int32_t>(center.z) +
                             layoutTile.relativePosition.z));
    if (!isDoodadPositionInBounds(absolutePosition, &map)) {
      continue;
    }
    auto *targetTile = map.getOrCreateTile(absolutePosition);
    if (!targetTile) {
      continue;
    }

    if (redoBorders_ && removeOptionalBorder_ &&
        targetTile->hasOptionalBorder()) {
      targetTile->setOptionalBorder(false);
      targetTile->setOptionalBorderBrushId(InvalidBrushId);
      targetTile->markDirty();
      placedAny = true;
    }

    for (const auto &previewItem : layoutTile.items) {
      if (previewItem.itemId == 0) {
        continue;
      }

      const uint16_t serverId = static_cast<uint16_t>(previewItem.itemId);
      auto item = Types::createTypedItem(ctx, serverId,
                                         previewItem.explicit_subtype);
      if (!item) {
        continue;
      }

      const auto *itemType = item->getType();
      if (redoBorders_ && doAutoBorder && !hasPlannedRedoTouches) {
        recordRedoBorderTouch(registry_, redoTouches, fallbackRedoTouchIndexes,
                              absolutePosition, serverId, itemType);
      }

      if (itemType && itemType->isGround()) {
        targetTile->setGround(std::move(item));
        placedAny = true;
      } else {
        const auto placedWallBrushes =
            collectNonDecoWallBrushes(registry_, serverId);
        if (!placedWallBrushes.empty()) {
          targetTile->removeItemsIf([this, &placedWallBrushes](
                                        const Domain::Item *existing) {
            if (!existing) {
              return false;
            }
            const auto existingWallBrushes = collectNonDecoWallBrushes(
                registry_, static_cast<uint16_t>(existing->getServerId()));
            for (const auto *wb : existingWallBrushes) {
              if (std::find(placedWallBrushes.begin(), placedWallBrushes.end(),
                            wb) != placedWallBrushes.end()) {
                return true;
              }
            }
            return false;
          });
        }
        targetTile->addItem(std::move(item));
        placedAny = true;
      }
    }
  }

  if (placedAny) {
    map.markChanged();
  }

  if (!redoBorders_ || !doAutoBorder) {
    return placedAny;
  }

  for (const auto &position :
       buildDoodadRedoBorderPositions(redoTouches, &map)) {
    rebuildBrushesAtPosition(map, registry_, position, ctx.rng);
  }
  return placedAny;
}

} // namespace MapEditor::Brushes
