#include "DoodadBrush.h"

#include "BrushUtils.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadRedoBorderPlanner.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::Brushes {

namespace {

void rebuildTileWithBrush(Domain::ChunkedMap &map,
                          const Domain::Position &position, IBrush *brush,
                          std::mt19937 *rng) {
  if (auto *groundBrush = dynamic_cast<GroundBrush *>(brush)) {
    groundBrush->rebuildTile(map, position, rng);
  } else if (auto *wallBrush = dynamic_cast<WallBrush *>(brush)) {
    if (wallBrush->getType() != BrushType::WallDecoration) {
      wallBrush->rebuildTile(map, position, rng);
    }
  }
}

void rebuildBrushesAtPosition(Domain::ChunkedMap &map, BrushRegistry &registry,
                              const Domain::Position &position,
                              std::mt19937 *rng) {
  const auto *tile = map.getTile(position);
  if (!tile) {
    return;
  }

  std::unordered_set<const IBrush *> rebuiltBrushes;
  const auto rebuildBrush = [&](const Domain::Item *item) {
    if (!item) {
      return;
    }

    if (const auto ownerId = item->getOwnerBrushId(); ownerId != InvalidBrushId) {
      if (auto *brush = registry.getBrushById(ownerId)) {
        if (rebuiltBrushes.insert(brush).second) {
          rebuildTileWithBrush(map, position, brush, rng);
        }
      }
    }

    for (auto *brush :
         registry.getBrushesForItem(static_cast<uint16_t>(item->getServerId()))) {
      if (!brush || !rebuiltBrushes.insert(brush).second) {
        continue;
      }
      rebuildTileWithBrush(map, position, brush, rng);
    }
  };

  if (tile->getGround()) {
    rebuildBrush(tile->getGround());
  }

  for (const auto &item : tile->getItems()) {
    rebuildBrush(item.get());
  }
}

void recordRedoBorderTouch(
    std::vector<DoodadRedoBorderTouch> &touches,
    std::unordered_map<Domain::Position, size_t> &touchIndexes,
    const Domain::Position &position, const Domain::ItemType *itemType) {
  const auto [it, inserted] = touchIndexes.emplace(position, touches.size());
  if (inserted) {
    touches.push_back({.position = position});
  }

  auto &touch = touches[it->second];
  if (itemType && itemType->isGround()) {
    touch.placedGround = true;
  } else if (itemType && itemType->isWall()) {
    touch.placedWall = true;
  }
}

} // namespace

void DoodadBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  undraw(map, tile, {});
}

void DoodadBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         EraseOptions options, bool autoBorder) {
  if (!tile) {
    return;
  }

  bool removedAny = false;
  DoodadRedoBorderTouch redoTouch{.position = tile->getPosition()};
  auto groundOptions = options;
  groundOptions.preserveComplexItems = false;
  if (tile->getGround() &&
      shouldEraseDoodadItem(tile->getGround(), groundOptions)) {
    redoTouch.placedGround = true;
    tile->removeGround();
    removedAny = true;
  }

  removedAny =
      tile->removeItemsIf([this, &redoTouch, options](const Domain::Item *item) {
        if (!shouldEraseDoodadItem(item, options)) {
          return false;
        }
        const auto *itemType = item->getType();
        if (itemType && itemType->isWall()) {
          redoTouch.placedWall = true;
        }
        return true;
      }) > 0 ||
      removedAny;

  if (!removedAny) {
    return;
  }
  map.markChanged();

  if (!redoBorders_ || !autoBorder) {
    return;
  }

  const auto redoPositions = buildDoodadRedoBorderPositions(
      std::span<const DoodadRedoBorderTouch>(&redoTouch, 1));
  for (const auto &position : redoPositions) {
    rebuildBrushesAtPosition(map, registry_, position, nullptr);
  }
}

bool DoodadBrush::applyErasePlan(Domain::ChunkedMap &map, const ErasePlan &plan,
                                 EraseOptions options, bool autoBorder) const {
  bool removedAny = false;
  auto groundOptions = options;
  groundOptions.preserveComplexItems = false;

  for (const auto &position : plan.positions) {
    auto *tile = map.getTile(position);
    if (!tile) {
      continue;
    }

    if (tile->getGround() &&
        shouldEraseDoodadItem(tile->getGround(), groundOptions)) {
      tile->removeGround();
      removedAny = true;
    }

    if (tile->removeItemsIf([this, options](const Domain::Item *item) {
          return shouldEraseDoodadItem(item, options);
        }) > 0) {
      removedAny = true;
    }
  }

  if (!removedAny) {
    return false;
  }

  map.markChanged();

  if (redoBorders_ && autoBorder && !plan.redoTouches.empty()) {
    for (const auto &position :
         buildDoodadRedoBorderPositions(plan.redoTouches)) {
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
    if (auto *ownerBrush = registry_.getBrushById(ownerBrushId);
        ownerBrush && ownerBrush->getType() == BrushType::Doodad) {
      return true;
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

void DoodadBrush::applyPlacementLayout(Domain::ChunkedMap &map,
                                       const Domain::Position &center,
                                       const DoodadLayout &layout,
                                       const DrawContext &ctx) const {
  applyPlacementPlan(map, center, {.layout = layout}, ctx);
}

void DoodadBrush::applyPlacementPlan(Domain::ChunkedMap &map,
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

  for (const auto &layoutTile : plan.layout) {
    const int32_t absZ =
        static_cast<int32_t>(center.z) + layoutTile.relativePosition.z;
    if (absZ < Config::Map::MIN_FLOOR || absZ > Config::Map::MAX_FLOOR) {
      continue;
    }
    const Domain::Position absolutePosition(
        center.x + layoutTile.relativePosition.x,
        center.y + layoutTile.relativePosition.y, static_cast<int16_t>(absZ));
    auto *targetTile = map.getOrCreateTile(absolutePosition);
    if (!targetTile) {
      continue;
    }

    if (redoBorders_ && removeOptionalBorder_ &&
        targetTile->hasOptionalBorder()) {
      targetTile->setOptionalBorder(false);
      targetTile->setOptionalBorderBrushId(InvalidBrushId);
      targetTile->markDirty();
    }

    for (const auto &previewItem : layoutTile.items) {
      if (previewItem.itemId == 0) {
        continue;
      }

      auto item = Types::createTypedItem(
          ctx, static_cast<uint16_t>(previewItem.itemId),
          previewItem.subtype != 0 ? std::optional<uint16_t>(previewItem.subtype)
                                   : std::nullopt);
      if (!item) {
        continue;
      }

      const auto *itemType = item->getType();
      if (redoBorders_ && doAutoBorder && !hasPlannedRedoTouches) {
        recordRedoBorderTouch(redoTouches, fallbackRedoTouchIndexes,
                              absolutePosition, itemType);
      }

      if (itemType && itemType->isGround()) {
        targetTile->setGround(std::move(item));
      } else {
        if (itemType && itemType->isWall()) {
          const auto serverId = static_cast<uint16_t>(item->getServerId());
          std::vector<const WallBrush *> placedWallBrushes;
          for (auto *b : registry_.getBrushesForItem(serverId)) {
            if (const auto *wb = dynamic_cast<const WallBrush *>(b);
                wb && wb->getType() != BrushType::WallDecoration) {
              placedWallBrushes.push_back(wb);
            }
          }
          targetTile->removeItemsIf([this, serverId, &placedWallBrushes](
                                        const Domain::Item *existing) {
            if (!existing) {
              return false;
            }
            const auto *existingType = existing->getType();
            if (!existingType || !existingType->isWall()) {
              return false;
            }
            const auto existingId = static_cast<uint16_t>(existing->getServerId());
            if (existingId == serverId) {
              return true;
            }
            if (placedWallBrushes.empty()) {
              return false;
            }
            for (auto *b : registry_.getBrushesForItem(existingId)) {
              if (const auto *wb = dynamic_cast<const WallBrush *>(b);
                  wb && wb->getType() != BrushType::WallDecoration &&
                  std::find(placedWallBrushes.begin(), placedWallBrushes.end(),
                            wb) != placedWallBrushes.end()) {
                return true;
              }
            }
            return false;
          });
        }
        targetTile->addItem(std::move(item));
      }
    }
  }

  if (!redoBorders_ || !doAutoBorder) {
    return;
  }

  for (const auto &position : buildDoodadRedoBorderPositions(redoTouches)) {
    rebuildBrushesAtPosition(map, registry_, position, ctx.rng);
  }
}

} // namespace MapEditor::Brushes
