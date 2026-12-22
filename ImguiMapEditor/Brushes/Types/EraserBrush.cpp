#include "EraserBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

EraserBrush::EraserBrush() noexcept = default;

bool EraserBrush::applyErase(Domain::Tile &tile, const DrawContext &ctx,
                             bool superUndraw) const {
  const auto *settings =
      ctx.brushSettings ? ctx.brushSettings : settings_;
  const bool leaveUnique =
      settings ? settings->getEraserLeaveUniqueItems() : true;
  const auto *registry =
      ctx.brushRegistry ? ctx.brushRegistry : registry_;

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
            registry->isRegisteredBorderItem(
                static_cast<uint16_t>(item->getServerId()))) {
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

void EraserBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile) {
    return;
  }

  if (applyErase(*tile, ctx, false)) {
    map.markChanged();
    spdlog::trace("[EraserBrush] Erased items at ({},{},{})",
                  tile->getPosition().x, tile->getPosition().y,
                  tile->getPosition().z);
  }
}

void EraserBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return;
  }

  DrawContext ctx;
  ctx.brushRegistry = registry_;
  ctx.brushSettings = const_cast<Services::BrushSettingsService *>(settings_);
  if (applyErase(*tile, ctx, true)) {
    map.markChanged();
    spdlog::trace("[EraserBrush] Super-erased at ({},{},{})",
                  tile->getPosition().x, tile->getPosition().y,
                  tile->getPosition().z);
  }
}

} // namespace MapEditor::Brushes
