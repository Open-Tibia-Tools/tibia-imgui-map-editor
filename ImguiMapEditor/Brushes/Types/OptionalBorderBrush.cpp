#include "OptionalBorderBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "GroundBrush.h"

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

} // namespace

OptionalBorderBrush::OptionalBorderBrush()
    : BrushBase("Optional Border Tool", 0, true) {}

bool OptionalBorderBrush::canDraw(const Domain::ChunkedMap &map,
                                  const Domain::Position &pos) const {
  if (!registry_) {
    return false;
  }

  if (const auto *tile = map.getTile(pos); tile && tile->hasGround()) {
    if (const auto *ownBrush =
            GroundBrush::resolveGroundBrush(*registry_, *tile);
        ownBrush && ownBrush->hasOptionalBorderRule()) {
      return false;
    }
  }

  return findOptionalNeighborBrush(map, *registry_, pos) != nullptr;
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

void OptionalBorderBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                               const DrawContext &ctx) {
  if (!tile) {
    return;
  }
  const auto *registry = ctx.brushRegistry ? ctx.brushRegistry : registry_;
  if (!registry) {
    return;
  }

  const auto pos = tile->getPosition();
  if (tile->hasGround()) {
    if (const auto *ownBrush = GroundBrush::resolveGroundBrush(*registry, *tile);
        ownBrush && ownBrush->hasOptionalBorderRule()) {
      return;
    }
  }

  const auto *neighborOpt = findOptionalNeighborBrush(map, *registry, pos);
  if (!neighborOpt) {
    return;
  }

  const bool changed = applyToTile(*tile, ctx.ownerBrushId);
  neighborOpt->rebuildTile(map, pos, ctx.rng);
  if (changed) {
    map.markChanged();
  }
}

void OptionalBorderBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return;
  }
  const auto pos = tile->getPosition();
  const bool changed = removeFromTile(*tile);

  if (registry_) {
    if (const auto *neighborOpt =
            findOptionalNeighborBrush(map, *registry_, pos)) {
      neighborOpt->rebuildTile(map, pos);
    } else if (const auto *ownBrush =
                   GroundBrush::resolveGroundBrush(*registry_, *tile)) {
      ownBrush->rebuildTile(map, pos);
    }
  }

  if (changed) {
    map.markChanged();
  }
}

} // namespace MapEditor::Brushes
