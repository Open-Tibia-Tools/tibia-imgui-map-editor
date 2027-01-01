#include "BrushTileResolver.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/BuiltinBrushSet.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/TileBrushCandidateCollector.h"
#include "Brushes/TileBrushMatchers.h"
#include "Brushes/Types/RawBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include <utility>

namespace MapEditor::Brushes {

namespace {

using namespace TileBrushMatchers;

[[nodiscard]] std::optional<ResolvedBrushSelection>
chooseFirst(std::optional<ResolvedBrushSelection> first,
            std::optional<ResolvedBrushSelection> second) {
  return first ? std::move(first) : std::move(second);
}

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectFlagBrush(BuiltinBrushSet *builtins, Domain::TileFlag flag) {
  if (!builtins) {
    return std::nullopt;
  }
  switch (flag) {
  case Domain::TileFlag::ProtectionZone:
    return makeSelection(builtins->pz(), BrushPickMode::ProtectionZone);
  case Domain::TileFlag::NoPvp:
    return makeSelection(builtins->noPvp(), BrushPickMode::NoPvp);
  case Domain::TileFlag::NoLogout:
    return makeSelection(builtins->noLogout(), BrushPickMode::NoLogout);
  case Domain::TileFlag::PvpZone:
    return makeSelection(builtins->pvpZone(), BrushPickMode::PvpZone);
  case Domain::TileFlag::Refresh:
  case Domain::TileFlag::None:
    return std::nullopt;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectDoorBrush(const BrushTileResolver::Context &ctx, const Domain::Tile &tile,
                const Domain::Item *preferredItem) {
  if (preferredItem && ctx.builtins) {
    if (auto *doorBrush = ctx.builtins->getDoorBrushForType(
            getDoorTypeForItem(*preferredItem, ctx.registry))) {
      return makeSelection(doorBrush, BrushPickMode::Door);
    }
  }
  for (size_t index = tile.getItemCount(); index > 0; --index) {
    const auto *item = tile.getItem(index - 1);
    if (!item) {
      continue;
    }
    if (auto sel = selectBrushById(ctx.registry, item->getOwnerBrushId(),
                                   BrushPickMode::Door);
        sel && sel->brush && sel->brush->getType() == BrushType::Door) {
      return sel;
    }
  }
  if (ctx.builtins) {
    if (auto *doorBrush = ctx.builtins->getDoorBrushForType(
            getDoorTypeForTile(tile, ctx.registry))) {
      return makeSelection(doorBrush, BrushPickMode::Door);
    }
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectHouseExitBrush(const BrushTileResolver::Context &ctx,
                     const Domain::Tile &tile) {
  auto resolveHouseId = [&]() -> uint32_t {
    if (tile.getHouseExitHouseId() != 0) {
      return tile.getHouseExitHouseId();
    }
    if (!ctx.map) {
      return 0;
    }
    for (const auto &[houseId, house] : ctx.map->getHouses()) {
      if (house && house->entry_position == tile.getPosition()) {
        return houseId;
      }
    }
    return 0;
  };

  if (tile.getHouseExitBrushId() != InvalidBrushId) {
    auto sel = selectBrushById(ctx.registry, tile.getHouseExitBrushId(),
                               BrushPickMode::HouseExit);
    if (sel) {
      sel->houseExitHouseId = resolveHouseId();
    }
    return sel;
  }
  if (const uint32_t houseId = resolveHouseId(); houseId != 0 && ctx.builtins) {
    auto sel = makeSelection(ctx.builtins->houseExit(), BrushPickMode::HouseExit);
    if (sel) {
      sel->houseExitHouseId = houseId;
    }
    return sel;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectWaypointBrush(const BrushTileResolver::Context &ctx,
                    const Domain::Tile &tile) {
  const auto *waypoint =
      ctx.map ? ctx.map->getWaypointAt(tile.getPosition()) : nullptr;
  if (tile.getWaypointBrushId() != InvalidBrushId) {
    auto sel = selectBrushById(ctx.registry, tile.getWaypointBrushId(),
                               BrushPickMode::Waypoint);
    if (sel && waypoint) {
      sel->waypointName = waypoint->name;
    }
    return sel;
  }
  if (waypoint && ctx.builtins) {
    auto sel = makeSelection(ctx.builtins->waypoint(), BrushPickMode::Waypoint);
    if (sel) {
      sel->waypointName = waypoint->name;
    }
    return sel;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectOptionalBorderBrush(const BrushTileResolver::Context &ctx,
                          const Domain::Tile &tile) {
  if (auto sel = selectBrushById(ctx.registry, tile.getOptionalBorderBrushId(),
                                 BrushPickMode::OptionalBorder)) {
    return sel;
  }
  if (!tile.hasOptionalBorder() || !ctx.registry || !ctx.builtins) {
    return std::nullopt;
  }
  return makeSelection(ctx.builtins->optionalBorder(),
                       BrushPickMode::OptionalBorder);
}

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectSpecificMode(const BrushTileResolver::Context &ctx,
                   const Domain::Tile &tile, BrushPickMode pickMode,
                   const Domain::Item *preferredItem) {
  auto selectItemBrushMode = [&](BrushType type) {
    return chooseFirst(
        selectPreferredBrushByType(ctx.registry, type, pickMode, preferredItem),
        chooseFirst(
            makeSelection(findOwnedItemBrushByType(tile, ctx.registry, type),
                          pickMode),
            makeSelection(findItemBrushByType(tile, ctx.registry, type),
                          pickMode)));
  };
  auto selectTileFlagMode = [&](Domain::TileFlag flag)
      -> std::optional<ResolvedBrushSelection> {
    if (!tile.hasFlag(flag)) {
      return std::nullopt;
    }
    return chooseFirst(
        selectBrushById(ctx.registry, tile.getZoneBrushId(flag), pickMode),
        selectFlagBrush(ctx.builtins, flag));
  };

  switch (pickMode) {
  case BrushPickMode::Smart:
    return std::nullopt;
  case BrushPickMode::Raw:
    return selectRawBrush(tile, preferredItem);
  case BrushPickMode::Ground:
    if (auto sel = selectGroundBrush(ctx.registry, tile)) {
      return sel;
    }
    if (auto grounds =
            resolveGroundBrushesFromTile(ctx.registry, tile, preferredItem);
        !grounds.empty()) {
      return makeSelection(grounds.front(), BrushPickMode::Ground);
    }
    return std::nullopt;
  case BrushPickMode::Doodad:
    return selectItemBrushMode(BrushType::Doodad);
  case BrushPickMode::Collection:
    return selectCollectionBrush(ctx.registry, tile, preferredItem);
  case BrushPickMode::Door:
    return selectDoorBrush(ctx, tile, preferredItem);
  case BrushPickMode::Wall:
    return selectItemBrushMode(BrushType::Wall);
  case BrushPickMode::WallDecoration:
    return selectItemBrushMode(BrushType::WallDecoration);
  case BrushPickMode::Carpet:
    return selectItemBrushMode(BrushType::Carpet);
  case BrushPickMode::Border:
    return selectBorderBrush(ctx.registry, tile, preferredItem);
  case BrushPickMode::Table:
    return selectItemBrushMode(BrushType::Table);
  case BrushPickMode::Creature:
    if (tile.getCreatureBrushId() != InvalidBrushId) {
      return selectBrushById(ctx.registry, tile.getCreatureBrushId(),
                             BrushPickMode::Creature);
    }
    if (!ctx.registry || !tile.hasCreature()) {
      return std::nullopt;
    }
    if (auto *brush = ctx.registry->getBrushForCreature(
            tile.getCreature()->name, tile.getCreature()->is_npc)) {
      return makeSelection(brush, BrushPickMode::Creature);
    }
    return makeSelection(
        ctx.registry->getBrushForCreatureAny(tile.getCreature()->name),
        BrushPickMode::Creature);
  case BrushPickMode::Spawn: {
    const bool splitSpawns =
        ctx.map && ctx.map->getFormatProfile().usesSplitSpawns();
    const bool npcOnly =
        splitSpawns && tile.hasSpawn() && tile.getSpawn()->isNpcOnly();
    const Core::BrushId storedId =
        npcOnly ? tile.getNpcSpawnBrushId() : tile.getSpawnBrushId();
    if (storedId != InvalidBrushId) {
      return selectBrushById(ctx.registry, storedId, BrushPickMode::Spawn);
    }
    if (!tile.hasSpawn() || !ctx.builtins) {
      return std::nullopt;
    }
    return makeSelection(
        npcOnly ? ctx.builtins->npcSpawn() : ctx.builtins->spawn(),
        BrushPickMode::Spawn);
  }
  case BrushPickMode::House:
    if (tile.getHouseBrushId() != InvalidBrushId) {
      auto sel = selectBrushById(ctx.registry, tile.getHouseBrushId(),
                                 BrushPickMode::House);
      if (sel) {
        sel->houseId = tile.getHouseId();
      }
      return sel;
    }
    if (!tile.isHouseTile() || !ctx.builtins) {
      return std::nullopt;
    }
    if (auto sel = makeSelection(ctx.builtins->house(), BrushPickMode::House)) {
      sel->houseId = tile.getHouseId();
      return sel;
    }
    return std::nullopt;
  case BrushPickMode::HouseExit:
    return selectHouseExitBrush(ctx, tile);
  case BrushPickMode::Waypoint:
    return selectWaypointBrush(ctx, tile);
  case BrushPickMode::OptionalBorder:
    return selectOptionalBorderBrush(ctx, tile);
  case BrushPickMode::ProtectionZone:
    return selectTileFlagMode(Domain::TileFlag::ProtectionZone);
  case BrushPickMode::NoPvp:
    return selectTileFlagMode(Domain::TileFlag::NoPvp);
  case BrushPickMode::NoLogout:
    return selectTileFlagMode(Domain::TileFlag::NoLogout);
  case BrushPickMode::PvpZone:
    return selectTileFlagMode(Domain::TileFlag::PvpZone);
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<ResolvedBrushSelection>
resolvePreferredItemSmart(const BrushTileResolver::Context &ctx,
                          const Domain::Tile &tile,
                          const Domain::Item *preferredItem) {
  for (const auto candidate : {BrushType::Wall, BrushType::WallDecoration,
                               BrushType::Doodad, BrushType::Table,
                               BrushType::Carpet}) {
    if (auto sel = selectPreferredBrushByType(
            ctx.registry, candidate, BrushPickMode::Smart, preferredItem)) {
      return sel;
    }
  }
  if (ctx.builtins) {
    if (auto *doorBrush = ctx.builtins->getDoorBrushForType(
            getDoorTypeForItem(*preferredItem, ctx.registry))) {
      return makeSelection(doorBrush, BrushPickMode::Smart);
    }
  }
  if (preferredItem->getOwnerBrushId() != InvalidBrushId) {
    if (auto sel = selectBrushById(ctx.registry, preferredItem->getOwnerBrushId(),
                                   BrushPickMode::Smart);
        sel && sel->brush && sel->brush->getType() == BrushType::Door) {
      return sel;
    }
  }
  if (preferredItem == tile.getGround()) {
    if (auto sel = selectGroundBrush(ctx.registry, tile)) {
      sel->mode = BrushPickMode::Smart;
      return sel;
    }
  } else if (ctx.registry) {
    const IBrush *owner = Helpers::resolveNonRawOwner(preferredItem, *ctx.registry);
    if (owner && owner->getType() == BrushType::Ground) {
      return makeSelection(owner, BrushPickMode::Smart);
    }
    const uint16_t sid = Helpers::tryGetServerId16(preferredItem);
    const bool isBorderOwned =
        owner && (owner->getType() == BrushType::Border ||
                  owner->getType() == BrushType::OptionalBorder);
    const bool isUnownedBorder =
        !owner && sid != 0 && ctx.registry->isRegisteredBorderItem(sid);
    if (isBorderOwned || isUnownedBorder) {
      if (auto grounds =
              resolveGroundBrushesFromTile(ctx.registry, tile, preferredItem);
          !grounds.empty()) {
        return makeSelection(grounds.front(), BrushPickMode::Smart);
      }
    }
  }
  return selectRawBrush(tile, preferredItem);
}

} // namespace

DoorType BrushTileResolver::getDoorTypeForItem(const Domain::Item &item,
                                               const BrushRegistry *registry) {
  return TileBrushMatchers::getDoorTypeForItem(item, registry);
}

DoorType BrushTileResolver::getDoorTypeForTile(const Domain::Tile &tile,
                                               const BrushRegistry *registry) {
  return TileBrushMatchers::getDoorTypeForTile(tile, registry);
}

BrushCandidateList BrushTileResolver::resolveBrushesFromTile(
    const Context &ctx, const Domain::Tile &tile, BrushPickMode mode,
    const Domain::Item *preferredItem) {
  return collectBrushCandidatesFromTile(ctx, tile, mode, preferredItem);
}

std::vector<const IBrush *> BrushTileResolver::resolveGroundBrushesFromTile(
    const BrushRegistry *registry, const Domain::Tile &tile,
    const Domain::Item *preferredItem) {
  return TileBrushMatchers::resolveGroundBrushesFromTile(registry, tile,
                                                         preferredItem);
}

const IBrush *BrushTileResolver::resolveRegistryBrushForTile(
    const BrushRegistry &registry, const Domain::Tile &tile,
    bool includeHouse) {
  return TileBrushMatchers::resolveRegistryBrushForTile(registry, tile,
                                                        includeHouse);
}

std::optional<ResolvedBrushSelection>
BrushTileResolver::resolveBrushFromTile(const Context &ctx,
                                        const Domain::Tile &tile,
                                        BrushPickMode mode,
                                        const Domain::Item *preferredItem) {
  if (!ctx.map) {
    return std::nullopt;
  }
  if (mode != BrushPickMode::Smart) {
    return selectSpecificMode(ctx, tile, mode, preferredItem);
  }
  if (auto sel = selectBrushById(ctx.registry, tile.getCreatureBrushId(),
                                 BrushPickMode::Creature)) {
    return sel;
  }
  if (ctx.registry && tile.hasCreature()) {
    if (auto *brush = ctx.registry->getBrushForCreature(
            tile.getCreature()->name, tile.getCreature()->is_npc)) {
      return makeSelection(brush, BrushPickMode::Creature);
    }
    if (auto *brush =
            ctx.registry->getBrushForCreatureAny(tile.getCreature()->name)) {
      return makeSelection(brush, BrushPickMode::Creature);
    }
  }
  if (tile.hasSpawn()) {
    const bool splitSpawns =
        ctx.map && ctx.map->getFormatProfile().usesSplitSpawns();
    const bool npcOnly = splitSpawns && tile.getSpawn()->isNpcOnly();
    const Core::BrushId storedId =
        npcOnly ? tile.getNpcSpawnBrushId() : tile.getSpawnBrushId();
    if (auto sel = selectBrushById(ctx.registry, storedId,
                                   BrushPickMode::Spawn)) {
      return sel;
    }
    if (ctx.builtins) {
      return makeSelection(
          npcOnly ? ctx.builtins->npcSpawn() : ctx.builtins->spawn(),
          BrushPickMode::Spawn);
    }
  }
  if (auto sel = selectWaypointBrush(ctx, tile)) {
    return sel;
  }
  if (auto sel = selectHouseExitBrush(ctx, tile)) {
    return sel;
  }
  if (preferredItem) {
    if (auto sel = resolvePreferredItemSmart(ctx, tile, preferredItem)) {
      return sel;
    }
  }

  for (const auto candidate : {BrushType::Wall, BrushType::WallDecoration,
                               BrushType::Doodad, BrushType::Table,
                               BrushType::Carpet}) {
    if (const auto *brush =
            findOwnedItemBrushByType(tile, ctx.registry, candidate)) {
      return makeSelection(brush, BrushPickMode::Smart);
    }
    if (const auto *brush =
            findItemBrushByType(tile, ctx.registry, candidate)) {
      return makeSelection(brush, BrushPickMode::Smart);
    }
  }
  if (auto sel = selectDoorBrush(ctx, tile, preferredItem)) {
    return sel;
  }
  if (ctx.registry) {
    if (const auto *brush =
            resolveRegistryBrushForTile(*ctx.registry, tile, false)) {
      if (brush->getType() == BrushType::Raw) {
        const auto *rawBrush = static_cast<const RawBrush *>(brush);
        return ResolvedBrushSelection{.mode = BrushPickMode::Raw,
                                      .displayName = "RAW Item",
                                      .rawItemId = rawBrush->getItemId()};
      }
      auto sel = makeSelection(brush, BrushPickMode::Smart);
      if (!sel) {
        return std::nullopt;
      }
      if (brush->getType() == BrushType::HouseExit &&
          tile.getHouseExitHouseId() != 0) {
        sel->houseExitHouseId = tile.getHouseExitHouseId();
      } else if (brush->getType() == BrushType::Waypoint) {
        if (const auto *wp = ctx.map->getWaypointAt(tile.getPosition())) {
          sel->waypointName = wp->name;
        }
      }
      return sel;
    }
  }
  if (auto sel = selectGroundBrush(ctx.registry, tile)) {
    sel->mode = BrushPickMode::Smart;
    return sel;
  }
  if (auto sel = selectOptionalBorderBrush(ctx, tile)) {
    return sel;
  }
  for (const auto flag :
       {Domain::TileFlag::ProtectionZone, Domain::TileFlag::NoPvp,
        Domain::TileFlag::NoLogout, Domain::TileFlag::PvpZone}) {
    if (tile.hasFlag(flag)) {
      if (auto sel = selectFlagBrush(ctx.builtins, flag)) {
        return sel;
      }
    }
  }
  return selectRawBrush(tile, preferredItem);
}

} // namespace MapEditor::Brushes
