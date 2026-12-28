#include "GroundBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "BrushUtils.h"
#include "Brushes/Behaviors/WeightedSelection.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <ranges>

namespace MapEditor::Brushes {

uint16_t GroundBrush::resolveBorderBaseGroundId(
    const BrushRegistry &registry, uint16_t itemId,
    const Domain::ItemType *type) {
  if (itemId == 0) {
    return 0;
  }
  const Domain::ItemType *resolvedType = type;
  if (!resolvedType && registry.getClientDataService()) {
    resolvedType = registry.getClientDataService()->getItemTypeByServerId(itemId);
  }
  if (!resolvedType || !resolvedType->isGround()) {
    return 0;
  }
  if (resolvedType->border_base_ground_id != 0) {
    return resolvedType->border_base_ground_id;
  }
  if (const auto *metadata = registry.getBorderItemMetadata(itemId)) {
    return metadata->groundEquivalent;
  }
  return 0;
}

uint16_t GroundBrush::resolveBorderBaseGroundId(const BrushRegistry &registry,
                                                const Domain::Item *item) {
  if (!item || item->isInvalidOtbmItem()) {
    return 0;
  }
  return resolveBorderBaseGroundId(
      registry, static_cast<uint16_t>(item->getServerId()), item->getType());
}

bool GroundBrush::isStandaloneGroundBorder(const BrushRegistry &registry,
                                           const Domain::Item *item) {
  // Under P1-13 / single-ground server parity, standalone ground-group void
  // and optional borders (e.g. dark wooden floor 3140..3151, 7.60 earth
  // optional 371..382) are stored in tile.ground_. Distinguish them from real
  // solid ground tiles (and ground_equivalent borders with baseId != 0) so
  // auto-bordering, erasing, and neighbor checks treat them as cleanable void
  // borders rather than blocking unbrushed ground.
  if (!item || item->isInvalidOtbmItem()) {
    return false;
  }
  const uint16_t sid = Helpers::tryGetServerId16(item);
  if (sid == 0) {
    return false;
  }
  const Domain::ItemType *type = item->getType();
  if (!type && registry.getClientDataService()) {
    type = registry.getClientDataService()->getItemTypeByServerId(sid);
  }
  if (type && !type->isGround()) {
    return false;
  }
  if (resolveBorderBaseGroundId(registry, sid, type) != 0) {
    return false;
  }
  // Require direct <borderitem> metadata (not merely a <replace_item with=.../>
  // output or chance="0" ground variant such as sand dune 8317) and ground-border
  // ownership so standalone void/optional borders never match real unbrushed
  // grounds or explicit BorderBrush/CarpetBrush items.
  const auto *meta = registry.getBorderItemMetadata(sid);
  if (!meta || meta->groundEquivalent != 0 ||
      !Helpers::isItemGroundBorder(item, registry)) {
    return false;
  }
  for (const auto *brush : registry.getRegisteredBrushesForItem(sid)) {
    if (const auto *gb = asBrush<GroundBrush>(brush)) {
      if (std::ranges::any_of(gb->getGroundItems(), [sid](const auto &entry) {
            return entry.first == sid;
          })) {
        return false;
      }
    }
  }
  return true;
}

bool GroundBrush::hasEffectiveGround(const BrushRegistry &registry,
                                     const Domain::Tile &tile) {
  return tile.hasGround() &&
         !isStandaloneGroundBorder(registry, tile.getGround());
}

const GroundBrush *GroundBrush::resolveGroundBrush(const BrushRegistry &registry,
                                                   const Domain::Tile &tile) {
  const auto *ground = tile.getGround();
  if (isStandaloneGroundBorder(registry, ground)) {
    return nullptr;
  }

  if (tile.getGroundBrushId() != InvalidBrushId) {
    if (const auto *brush = asBrush<GroundBrush>(
            registry.getBrushById(tile.getGroundBrushId()))) {
      return brush;
    }
  }

  if (!ground) {
    return nullptr;
  }

  if (ground->getOwnerBrushId() != InvalidBrushId) {
    if (const auto *brush = asBrush<GroundBrush>(
            registry.getBrushById(ground->getOwnerBrushId()))) {
      return brush;
    }
  }

  const uint16_t groundId = static_cast<uint16_t>(ground->getServerId());
  for (auto *brush : registry.getRegisteredBrushesForItem(groundId)) {
    if (const auto *groundBrush = asBrush<GroundBrush>(brush);
        groundBrush && groundBrush->hasDrawableGroundItem(groundId)) {
      return groundBrush;
    }
  }

  // Ground-equivalent border variants (e.g. 364 -> 101) live directly in
  // tile->ground when loaded from OTBM without brush IDs.
  if (const uint16_t baseGroundId = resolveBorderBaseGroundId(registry, ground);
      baseGroundId != 0) {
    for (auto *brush : registry.getRegisteredBrushesForItem(baseGroundId)) {
      if (const auto *groundBrush = asBrush<GroundBrush>(brush);
          groundBrush && groundBrush->hasDrawableGroundItem(baseGroundId)) {
        return groundBrush;
      }
    }
  }

  return nullptr;
}

GroundBrush::GroundBrush(std::string name, uint32_t lookId,
                         BrushRegistry &registry)
    : BrushBase(std::move(name), lookId, true), registry_(registry),
      normalizedName_(normalizeName(getName())) {}

bool GroundBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile) {
    return false;
  }

  if (!placeGroundTile(*tile, ctx)) {
    return false;
  }

  if (!ctx.brushSettings || ctx.brushSettings->getAutoBorder()) {
    DrawContext rebuildCtx = ctx;
    if (ctx.brushSettings && ctx.brushSettings->getAutoBorder() &&
        ctx.brushSettings->getAlwaysApplyOptionalBorder()) {
      rebuildCtx.autoApplyOptionalBorder = true;
    }
    rebuildAround(map, tile->getPosition(), &rebuildCtx);
  }
  map.markChanged();
  return true;
}

bool GroundBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return false;
  }

  if (!eraseFromTile(*tile)) {
    return false;
  }
  rebuildAround(map, tile->getPosition());
  map.markChanged();
  return true;
}

bool GroundBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  if (!tile) {
    return false;
  }

  if (!eraseFromTile(*tile)) {
    return false;
  }
  if (!ctx.brushSettings || ctx.brushSettings->getAutoBorder()) {
    rebuildAround(map, tile->getPosition(), &ctx);
  }
  map.markChanged();
  return true;
}

uint16_t GroundBrush::getPreviewItemId() const {
  return groundItems_.empty() ? 0 : groundItems_.front().first;
}

bool GroundBrush::placeGroundTile(Domain::Tile &tile,
                                  const DrawContext &ctx) const {
  if (groundItems_.empty()) {
    return false;
  }

  if (Types::shouldSkipAltGroundPlacement(&registry_, tile, ctx)) {
    return false;
  }

  const uint16_t itemId = selectWeightedItem(groundItems_, ctx.rng);
  if (itemId == 0) {
    return false;
  }

  uint16_t placementItemId = itemId;
  if (const auto *metadata = registry_.getBorderItemMetadata(itemId);
      metadata && metadata->groundEquivalent != 0) {
    placementItemId = metadata->groundEquivalent;
  }

  auto groundItem = Types::createTypedItem(ctx, placementItemId);
  tile.setGround(std::move(groundItem));
  tile.setGroundBrushId(ctx.ownerBrushId);
  return true;
}

bool GroundBrush::eraseFromTile(Domain::Tile &tile) const {
  const auto *ground = tile.getGround();
  const BrushId myBrushId = registry_.getBrushId(this);
  const bool ownsGround =
      ground && (ownsItem(ground) ||
                 (myBrushId != InvalidBrushId &&
                  tile.getGroundBrushId() == myBrushId));
  bool removed = false;
  if (ownsGround) {
    tile.removeGround();
    tile.setGroundBrushId(InvalidBrushId);
    tile.setOptionalBorder(false);
    tile.setOptionalBorderBrushId(InvalidBrushId);
    removed = true;
  }

  if (tile.removeItemsIf([this](const Domain::Item *item) {
        return Helpers::isItemGroundBorder(item, registry_) &&
               isBorderItem(static_cast<uint16_t>(item->getServerId()));
      }) > 0) {
    removed = true;
  }
  return removed;
}

void GroundBrush::rebuildAround(Domain::ChunkedMap &map,
                                const Domain::Position &center,
                                const DrawContext *ctx) const {
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      rebuildTile(map, {center.x + dx, center.y + dy, center.z},
                  ctx ? ctx->rng : nullptr, ctx);
    }
  }
}

void GroundBrush::rebuildTile(Domain::ChunkedMap &map,
                              const Domain::Position &pos,
                              const DrawContext &ctx) const {
  rebuildTile(map, pos, ctx.rng, &ctx);
}

void GroundBrush::rebuildTile(Domain::ChunkedMap &map,
                              const Domain::Position &pos, std::mt19937 *rng,
                              const DrawContext *ctx) const {
  auto *tile = map.getTile(pos);

  if (!tile || !hasEffectiveGround(registry_, *tile)) {
    bool canBuildOuterZilch = false;
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) {
          continue;
        }
        const auto *neighborTile = map.getTile(pos.x + dx, pos.y + dy, pos.z);
        const auto *neighborBrush =
            neighborTile ? resolveGroundBrush(registry_, *neighborTile) : nullptr;
        if (neighborBrush && neighborBrush->hasOuterZilchBorderRule()) {
          canBuildOuterZilch = true;
          break;
        }
      }
      if (canBuildOuterZilch) {
        break;
      }
    }

    if (!canBuildOuterZilch) {
      if (tile) {
        bool changed = false;
        if (tile->hasOptionalBorder()) {
          tile->setOptionalBorder(false);
          tile->setOptionalBorderBrushId(InvalidBrushId);
          changed = true;
        }
        if (isStandaloneGroundBorder(registry_, tile->getGround())) {
          tile->removeGround();
          tile->setGroundBrushId(InvalidBrushId);
          changed = true;
        }
        if (tile->removeItemsIf([this](const Domain::Item *item) {
              return Helpers::isItemGroundBorder(item, registry_);
            }) > 0) {
          changed = true;
        }
        if (changed) {
          tile->markDirty();
        }
        if (Domain::canPruneEmptyTile(map, *tile)) {
          map.removeTile(pos);
        }
      }
      return;
    }

    if (!tile) {
      tile = map.getOrCreateTile(pos);
    }
    if (!tile) {
      return;
    }
  }

  const auto *brush = resolveGroundBrush(registry_, *tile);
  (brush ? brush : this)->updateBorderItems(map, *tile, rng, ctx);

  if (!tile->hasGround() && Domain::canPruneEmptyTile(map, *tile)) {
    map.removeTile(pos);
  }
}

uint16_t GroundBrush::selectWeightedItem(
    const std::vector<std::pair<uint16_t, uint32_t>> &items,
    std::mt19937 *rng) const {
  if (items.empty()) {
    return 0;
  }

  uint64_t totalWeight = 0;
  uint16_t firstNonZeroId = 0;
  for (const auto &[id, chance] : items) {
    if (chance == 0) {
      continue;
    }
    if (firstNonZeroId == 0) {
      firstNonZeroId = id;
    }
    totalWeight += static_cast<uint64_t>(chance);
  }

  if (totalWeight == 0) {
    return 0;
  }

  std::uniform_int_distribution<uint64_t> dist(0, totalWeight - 1);
  const uint64_t roll = dist(rng ? *rng : registry_.getRng());
  uint64_t cumulative = 0;
  for (const auto &[id, chance] : items) {
    if (chance == 0) {
      continue;
    }
    cumulative += static_cast<uint64_t>(chance);
    if (roll < cumulative) {
      return id;
    }
  }
  return firstNonZeroId;
}

} // namespace MapEditor::Brushes
