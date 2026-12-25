#include "EraserBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

EraserBrush::EraserBrush() noexcept = default;

bool EraserBrush::applyErase(Domain::Tile &tile, const DrawContext &ctx,
                             bool superUndraw) const {
  const auto *settings = ctx.brushSettings ? ctx.brushSettings : settings_;
  const bool leaveUnique =
      settings ? settings->getEraserLeaveUniqueItems() : true;
  const auto *registry = ctx.brushRegistry ? ctx.brushRegistry : registry_;

  auto isProtectedUnique = [leaveUnique](const Domain::Item *item) {
    return leaveUnique && item && item->hasSpecialAttributes();
  };

  bool removedAny = false;

  if (tile.removeItemsIf([&](const Domain::Item *item) {
        if (!item) {
          return false;
        }
        if (isProtectedUnique(item)) {
          return false;
        }
        if (!superUndraw && leaveUnique && registry &&
            Helpers::isItemGroundBorder(item, *registry)) {
          return false;
        }
        return true;
      }) > 0) {
    removedAny = true;
  }

  if (superUndraw && tile.hasGround() &&
      !isProtectedUnique(tile.getGround())) {
    tile.removeGround();
    tile.setGroundBrushId(InvalidBrushId);
    tile.setOptionalBorder(false);
    tile.setOptionalBorderBrushId(InvalidBrushId);
    removedAny = true;
  }

  if (removedAny) {
    tile.markDirty();
  }
  return removedAny;
}

bool EraserBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile) {
    return false;
  }

  if (applyErase(*tile, ctx, false)) {
    map.markChanged();
    spdlog::trace("[EraserBrush] Erased items at ({},{},{})",
                  tile->getPosition().x, tile->getPosition().y,
                  tile->getPosition().z);
    return true;
  }
  return false;
}

bool EraserBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  DrawContext ctx;
  ctx.brushRegistry = registry_;
  ctx.brushSettings = settings_;
  return undraw(map, tile, ctx);
}

bool EraserBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  if (!tile) {
    return false;
  }

  if (applyErase(*tile, ctx, true)) {
    map.markChanged();
    spdlog::trace("[EraserBrush] Super-erased at ({},{},{})",
                  tile->getPosition().x, tile->getPosition().y,
                  tile->getPosition().z);
    return true;
  }
  return false;
}

} // namespace MapEditor::Brushes
