#include "OptionalBorderBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "GroundBrush.h"
#include "Domain/IClientDataProvider.h"

namespace MapEditor::Brushes {

namespace {

const GroundBrush *findOptionalNeighborBrush(const Domain::ChunkedMap &map,
                                             const BrushRegistry &registry,
                                             const Domain::Position &pos) {
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) {
        continue;
      }
      const auto *neighbor = map.getTile(pos.x + dx, pos.y + dy, pos.z);
      if (!neighbor) {
        continue;
      }
      const auto *brush = GroundBrush::resolveGroundBrush(registry, *neighbor);
      if (brush && brush->hasOptionalBorderRule()) {
        return brush;
      }
    }
  }
  return nullptr;
}

bool optionalBorderHasBlockingItem(
    const GroundBrush &brush, const Domain::IClientDataProvider *clientData) {
  if (!clientData) {
    return false;
  }
  const auto &opt = brush.getOptionalBorder();
  if (!opt.has_value()) {
    return false;
  }
  for (size_t i = 0; i < BorderBlock::kEdgeTypeCount; ++i) {
    const auto edge = static_cast<EdgeType>(i);
    if (!opt->hasItemsFor(edge)) {
      continue;
    }
    for (const auto &entry : opt->getItems(edge)) {
      const uint32_t itemId = entry.first;
      if (itemId == 0 || itemId > 65535u) {
        continue;
      }
      if (const auto *type =
              clientData->getItemTypeByServerId(static_cast<uint16_t>(itemId));
          type && type->isBlocking()) {
        return true;
      }
    }
  }
  return false;
}

bool tileHasBlockingNonBorderItem(const Domain::Tile &tile,
                                  const BrushRegistry &registry) {
  const auto *clientData = registry.getClientDataService();
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }
    const auto sid = static_cast<uint16_t>(item->getServerId());
    if (registry.isRegisteredBorderItem(sid)) {
      continue;
    }
    const auto *type = item->getType();
    if (!type && clientData) {
      type = clientData->getItemTypeByServerId(sid);
    }
    if (type && type->isBlocking()) {
      return true;
    }
  }
  return false;
}

bool canDrawWithRegistry(const BrushRegistry &registry,
                         const Domain::ChunkedMap &map,
                         const Domain::Position &pos, bool forcePlace) {
  const auto *tile = map.getTile(pos);
  if (tile && tile->hasGround()) {
    if (const auto *ownBrush = GroundBrush::resolveGroundBrush(registry, *tile);
        ownBrush && ownBrush->hasOptionalBorderRule()) {
      return false;
    }
  }

  const auto *clientData = registry.getClientDataService();
  bool hasOptionalNeighbor = false;
  bool anyOptionalBlocking = false;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) {
        continue;
      }
      const auto *neighbor = map.getTile(pos.x + dx, pos.y + dy, pos.z);
      if (!neighbor) {
        continue;
      }
      const auto *brush = GroundBrush::resolveGroundBrush(registry, *neighbor);
      if (brush && brush->hasOptionalBorderRule()) {
        hasOptionalNeighbor = true;
        if (optionalBorderHasBlockingItem(*brush, clientData)) {
          anyOptionalBlocking = true;
        }
      }
    }
  }

  if (!hasOptionalNeighbor) {
    return false;
  }

  if (!forcePlace && anyOptionalBlocking && tile &&
      tileHasBlockingNonBorderItem(*tile, registry)) {
    return false;
  }

  return true;
}

} // namespace

OptionalBorderBrush::OptionalBorderBrush()
    : BrushBase("Optional Border Tool", 0, true) {}

bool OptionalBorderBrush::canDraw(const Domain::ChunkedMap &map,
                                  const Domain::Position &pos) const {
  return canDraw(map, pos, false);
}

bool OptionalBorderBrush::canDraw(const Domain::ChunkedMap &map,
                                  const Domain::Position &pos,
                                  bool forcePlace) const {
  if (!registry_) {
    return false;
  }
  return canDrawWithRegistry(*registry_, map, pos, forcePlace);
}

bool OptionalBorderBrush::canApplyToTile(const BrushRegistry &registry,
                                         const Domain::ChunkedMap &map,
                                         const Domain::Position &pos,
                                         bool forcePlace) {
  return canDrawWithRegistry(registry, map, pos, forcePlace);
}

bool OptionalBorderBrush::applyToTile(Domain::Tile &tile,
                                      BrushId ownerBrushId) const {
  const bool changed = !tile.hasOptionalBorder() ||
                       tile.getOptionalBorderBrushId() != ownerBrushId;
  tile.setOptionalBorder(true);
  tile.setOptionalBorderBrushId(ownerBrushId);
  if (changed) {
    tile.markDirty();
  }
  return changed;
}

bool OptionalBorderBrush::removeFromTile(Domain::Tile &tile) const {
  const bool changed = tile.hasOptionalBorder() ||
                       tile.getOptionalBorderBrushId() != InvalidBrushId;
  tile.setOptionalBorder(false);
  tile.setOptionalBorderBrushId(InvalidBrushId);
  if (changed) {
    tile.markDirty();
  }
  return changed;
}

bool OptionalBorderBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                               const DrawContext &ctx) {
  if (!tile) {
    return false;
  }
  const auto *registry = ctx.brushRegistry ? ctx.brushRegistry : registry_;
  if (!registry) {
    return false;
  }

  const auto pos = tile->getPosition();
  if (!canDrawWithRegistry(*registry, map, pos, ctx.forcePlace)) {
    return false;
  }

  const auto *neighborOpt = findOptionalNeighborBrush(map, *registry, pos);
  if (!neighborOpt) {
    return false;
  }

  const size_t itemsBefore = tile->getItemCount();
  const uint32_t groundBefore =
      tile->hasGround() ? tile->getGround()->getServerId() : 0u;
  const bool changed = applyToTile(*tile, ctx.ownerBrushId);
  neighborOpt->rebuildTile(map, pos, ctx);
  const auto *afterTile = map.getTile(pos);
  const uint32_t groundAfter =
      (afterTile && afterTile->hasGround()) ? afterTile->getGround()->getServerId()
                                            : 0u;
  const bool mutated = changed || !afterTile ||
                       afterTile->getItemCount() != itemsBefore ||
                       groundAfter != groundBefore;
  if (mutated) {
    map.markChanged();
  }
  return mutated;
}

bool OptionalBorderBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  return undraw(map, tile, DrawContext{});
}

bool OptionalBorderBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                                 const DrawContext &ctx) {
  if (!tile) {
    return false;
  }
  const auto *registry = ctx.brushRegistry ? ctx.brushRegistry : registry_;
  const auto pos = tile->getPosition();
  const size_t itemsBefore = tile->getItemCount();
  const uint32_t groundBefore =
      tile->hasGround() ? tile->getGround()->getServerId() : 0u;
  bool changed = removeFromTile(*tile);

  if (registry) {
    if (const auto *neighborOpt =
            findOptionalNeighborBrush(map, *registry, pos)) {
      neighborOpt->rebuildTile(map, pos, ctx.rng, &ctx);
    } else if (const auto *ownBrush =
                   GroundBrush::resolveGroundBrush(*registry, *tile)) {
      ownBrush->rebuildTile(map, pos, ctx.rng, &ctx);
    } else {
      if (const auto *ground = tile->getGround();
          GroundBrush::isStandaloneGroundBorder(*registry, ground) &&
          registry->isOptionalBorderItem(
              static_cast<uint16_t>(ground->getServerId()))) {
        tile->removeGround();
        tile->setGroundBrushId(InvalidBrushId);
        changed = true;
      }
      if (tile->removeItemsIf([registry](const Domain::Item *item) {
            return item && registry->isOptionalBorderItem(
                               static_cast<uint16_t>(item->getServerId()));
          }) > 0) {
        changed = true;
      }
      if (changed) {
        tile->markDirty();
      }
      if (!tile->hasGround() && Domain::canPruneEmptyTile(map, *tile)) {
        map.removeTile(pos);
        changed = true;
      }
    }
  }

  const auto *afterTile = map.getTile(pos);
  const uint32_t groundAfter =
      (afterTile && afterTile->hasGround()) ? afterTile->getGround()->getServerId()
                                            : 0u;
  if (!afterTile || afterTile->getItemCount() != itemsBefore ||
      groundAfter != groundBefore) {
    changed = true;
  }
  if (changed) {
    map.markChanged();
  }
  return changed;
}

} // namespace MapEditor::Brushes
