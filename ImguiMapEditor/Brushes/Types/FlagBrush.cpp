#include "FlagBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

FlagBrush::FlagBrush(Domain::TileFlag flag, const std::string &name)
    : flag_(flag), name_(name) {}

bool FlagBrush::canDraw(const Domain::ChunkedMap &map,
                        const Domain::Position &pos) const {
  const Domain::Tile *tile = map.getTile(pos);
  return tile != nullptr && tile->hasGround();
}

bool FlagBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                     const DrawContext &ctx) {
  return applyToTile(map, tile, ctx);
}

bool FlagBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  return eraseFromTile(map, tile);
}

bool FlagBrush::applyToTile(Domain::ChunkedMap &map, Domain::Tile *tile,
                            const DrawContext &ctx) const {
  if (!tile || !tile->hasGround()) {
    return false;
  }

  const Domain::TileFlag incoming_pvp = flag_ & Domain::kExclusivePvpZoneFlags;
  const Domain::TileFlag kept_pvp =
      Domain::resolveExclusivePvpFlag(incoming_pvp);
  const bool has_conflicting_pvp =
      kept_pvp != Domain::TileFlag::None &&
      ((tile->getFlags() & Domain::kExclusivePvpZoneFlags) != kept_pvp);
  if (!has_conflicting_pvp && tile->hasFlag(flag_) &&
      tile->getZoneBrushId(flag_) == ctx.ownerBrushId) {
    return false;
  }

  tile->addFlag(flag_);
  if (kept_pvp != Domain::TileFlag::None) {
    for (const Domain::TileFlag exclusive :
         {Domain::TileFlag::ProtectionZone, Domain::TileFlag::NoPvp,
          Domain::TileFlag::PvpZone}) {
      if (exclusive != kept_pvp) {
        tile->setZoneBrushId(exclusive, InvalidBrushId);
      }
    }
  }
  tile->setZoneBrushId(flag_, ctx.ownerBrushId);
  map.markChanged();

  spdlog::trace("[FlagBrush] Added {} flag to ({},{},{})", name_,
                tile->getPosition().x, tile->getPosition().y,
                tile->getPosition().z);
  return true;
}

bool FlagBrush::eraseFromTile(Domain::ChunkedMap &map,
                              Domain::Tile *tile) const {
  if (!tile || !tile->hasFlag(flag_)) {
    return false;
  }

  tile->removeFlag(flag_);
  tile->setZoneBrushId(flag_, InvalidBrushId);
  map.markChanged();

  spdlog::trace("[FlagBrush] Removed {} flag from ({},{},{})", name_,
                tile->getPosition().x, tile->getPosition().y,
                tile->getPosition().z);
  return true;
}

} // namespace MapEditor::Brushes
