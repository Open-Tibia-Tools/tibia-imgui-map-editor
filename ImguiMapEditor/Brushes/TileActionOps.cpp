#include "TileActionOps.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ItemRotationUtils.h"
#include <limits>
#include <variant>

namespace MapEditor::Brushes {

namespace {

struct DoorSwitchTarget {
  Domain::Tile *tile = nullptr;
  const WallBrush *wallBrush = nullptr;
  const Domain::Item *item = nullptr;
};

struct ItemRotateTarget {
  Domain::Tile *tile = nullptr;
  Domain::Item *item = nullptr;
  uint16_t rotatedId = 0;
  const Domain::ItemType *rotatedType = nullptr;
  const char *description = "Rotate item";
};

struct CreatureRotateTarget {
  Domain::Tile *tile = nullptr;
  Domain::Creature *creature = nullptr;
};

using RotateActionTarget =
    std::variant<std::monostate, DoorSwitchTarget, ItemRotateTarget,
                 CreatureRotateTarget>;

void notifyMutated(const TileActionOps::Context &ctx,
                   const Domain::Position &pos) {
  if (ctx.onTilesMutated && *ctx.onTilesMutated) {
    (*ctx.onTilesMutated)({pos});
  }
}

const Domain::ItemType *
resolveItemType(const Domain::Item *item,
                const Services::ClientDataService *clientData) noexcept {
  if (!item) {
    return nullptr;
  }
  if (const auto *type = item->getType()) {
    return type;
  }
  const uint32_t rawId = item->getServerId();
  if (rawId == 0u || rawId > std::numeric_limits<uint16_t>::max()) {
    return nullptr;
  }
  return clientData
             ? clientData->getItemTypeByServerId(static_cast<uint16_t>(rawId))
             : nullptr;
}

std::optional<DoorSwitchTarget>
resolveDoorSwitchTarget(const TileActionOps::Context &ctx,
                        const Domain::Position &pos,
                        const Domain::Item *preferredItem) {
  if (!ctx.map || !ctx.registry) {
    return std::nullopt;
  }
  Domain::Tile *tile = ctx.map->getTile(pos);
  const auto resolved = resolveDoorTarget(tile, ctx.registry, preferredItem);
  if (!tile || !resolved.wallBrush || !resolved.item) {
    return std::nullopt;
  }
  const uint32_t rawId = resolved.item->getServerId();
  if (rawId == 0u || rawId > std::numeric_limits<uint16_t>::max()) {
    return std::nullopt;
  }
  const auto itemId = static_cast<uint16_t>(rawId);
  const auto currentDoor = resolved.wallBrush->findDoorForItem(itemId);
  if (!currentDoor) {
    return std::nullopt;
  }
  const auto align = resolved.wallBrush->getAlignmentForItem(itemId).value_or(
      currentDoor->alignment);
  const bool preferLocked = ctx.settings && ctx.settings->getLockDoors();
  const auto replacement = resolved.wallBrush->getDoorItemForAlign(
      align, currentDoor->type, !currentDoor->isOpen, preferLocked);
  if (!replacement.has_value() || replacement->isOpen == currentDoor->isOpen ||
      replacement->getItem() == 0 || replacement->getItem() == itemId) {
    return std::nullopt;
  }
  return DoorSwitchTarget{
      .tile = tile, .wallBrush = resolved.wallBrush, .item = resolved.item};
}

std::optional<ItemRotateTarget>
tryResolveItemRotateTarget(const TileActionOps::Context &ctx,
                           Domain::Tile *tile, Domain::Item *item,
                           const char *description, bool backwards) {
  const auto *type = resolveItemType(item, ctx.clientData);
  if (!type) {
    return std::nullopt;
  }
  const uint32_t rawId = item->getServerId();
  if (rawId == 0u || rawId > std::numeric_limits<uint16_t>::max()) {
    return std::nullopt;
  }
  const uint16_t rotatedId = Services::resolveRotateTarget(
      ctx.clientData, *type, static_cast<uint16_t>(rawId), backwards);
  if (rotatedId == 0) {
    return std::nullopt;
  }
  const Domain::ItemType *rotatedType = nullptr;
  if (ctx.clientData) {
    rotatedType = ctx.clientData->getItemTypeByServerId(rotatedId);
    if (!rotatedType) {
      return std::nullopt;
    }
  }
  return ItemRotateTarget{.tile = tile,
                          .item = item,
                          .rotatedId = rotatedId,
                          .rotatedType = rotatedType,
                          .description = description};
}

RotateActionTarget resolveRotateTarget(const TileActionOps::Context &ctx,
                                       const Domain::Position &pos,
                                       const Domain::Item *preferredItem,
                                       bool backwards) {
  if (!ctx.map) {
    return std::monostate{};
  }
  Domain::Tile *tile = ctx.map->getTile(pos);
  if (!tile) {
    return std::monostate{};
  }

  if (preferredItem) {
    if (auto door = resolveDoorSwitchTarget(ctx, pos, preferredItem)) {
      return *door;
    }
    if (auto *item = resolveMutableTileItem(tile, preferredItem)) {
      if (auto target = tryResolveItemRotateTarget(ctx, tile, item,
                                                   "Rotate item", backwards)) {
        return *target;
      }
    }
    return std::monostate{};
  }

  for (auto it = tile->getItems().rbegin(); it != tile->getItems().rend();
       ++it) {
    if (!*it) {
      continue;
    }
    if (auto door = resolveDoorSwitchTarget(ctx, pos, it->get())) {
      return *door;
    }
    if (auto target = tryResolveItemRotateTarget(ctx, tile, it->get(),
                                                 "Rotate item", backwards)) {
      return *target;
    }
  }

  if (auto *ground = tile->getGround()) {
    if (auto target = tryResolveItemRotateTarget(ctx, tile, ground,
                                                 "Rotate ground", backwards)) {
      return *target;
    }
  }

  if (auto *creature = tile->getCreature()) {
    return CreatureRotateTarget{.tile = tile, .creature = creature};
  }
  return std::monostate{};
}

bool applyDoorSwitch(const TileActionOps::Context &ctx,
                     const Domain::Position &pos,
                     const DoorSwitchTarget &target) {
  if (!ctx.map || !ctx.history) {
    return false;
  }
  ctx.history->beginOperation("Switch door", Domain::History::ActionType::Other,
                              nullptr);
  ctx.history->recordTileAndNeighborsBefore(ctx.map, pos);

  const bool preferLocked = ctx.settings && ctx.settings->getLockDoors();
  if (!target.wallBrush->switchDoor(*ctx.map, *target.tile, target.item,
                                    preferLocked)) {
    ctx.history->cancelOperation();
    return false;
  }

  ctx.history->endOperation(ctx.map, nullptr);
  notifyMutated(ctx, pos);
  return true;
}

bool applyItemRotate(const TileActionOps::Context &ctx,
                     const Domain::Position &pos,
                     const ItemRotateTarget &target) {
  if (!ctx.map || !ctx.history) {
    return false;
  }
  ctx.history->beginOperation(target.description,
                              Domain::History::ActionType::Other, nullptr);
  ctx.history->recordTileAndNeighborsBefore(ctx.map, pos);

  target.item->setServerId(target.rotatedId);
  if (target.rotatedType) {
    target.item->setType(target.rotatedType);
    target.item->setClientId(target.rotatedType->client_id);
  }
  const auto &stacked = target.tile->getItems();
  for (size_t i = 0; i < stacked.size(); ++i) {
    if (stacked[i].get() == target.item) {
      (void)target.tile->repositionItemIfTierChanged(i);
      break;
    }
  }
  target.tile->markDirty();
  ctx.history->endOperation(ctx.map, nullptr);
  notifyMutated(ctx, pos);
  return true;
}

bool applyCreatureRotate(const TileActionOps::Context &ctx,
                         const Domain::Position &pos,
                         const CreatureRotateTarget &target, bool backwards) {
  if (!ctx.map || !ctx.history) {
    return false;
  }
  const int32_t oldDir = ((target.creature->direction % 4) + 4) % 4;
  const int32_t newDir = (oldDir + (backwards ? 3 : 1)) % 4;
  ctx.history->beginOperation("Rotate creature",
                              Domain::History::ActionType::Other, nullptr);
  ctx.history->recordTileBefore(pos, target.tile);
  target.creature->direction = newDir;
  target.tile->markDirty();
  ctx.history->endOperation(ctx.map, nullptr);
  notifyMutated(ctx, pos);
  return true;
}

} // namespace

bool TileActionOps::canSwitchDoorAt(const Context &ctx,
                                    const Domain::Position &pos,
                                    const Domain::Item *preferredItem) {
  return resolveDoorSwitchTarget(ctx, pos, preferredItem).has_value();
}

bool TileActionOps::switchDoorAt(const Context &ctx,
                                 const Domain::Position &pos,
                                 const Domain::Item *preferredItem) {
  const auto target = resolveDoorSwitchTarget(ctx, pos, preferredItem);
  return target.has_value() && applyDoorSwitch(ctx, pos, *target);
}

std::optional<bool>
TileActionOps::getDoorOpenStateAt(const Context &ctx,
                                  const Domain::Position &pos,
                                  const Domain::Item *preferredItem) {
  if (!ctx.map || !ctx.registry) {
    return std::nullopt;
  }
  Domain::Tile *tile = ctx.map->getTile(pos);
  const auto resolved = resolveDoorTarget(tile, ctx.registry, preferredItem);
  if (!resolved.wallBrush || !resolved.item) {
    return std::nullopt;
  }
  const uint32_t rawId = resolved.item->getServerId();
  if (rawId == 0u || rawId > std::numeric_limits<uint16_t>::max()) {
    return std::nullopt;
  }
  if (const auto door = resolved.wallBrush->findDoorForItem(
          static_cast<uint16_t>(rawId))) {
    return door->isOpen;
  }
  return std::nullopt;
}

bool TileActionOps::canRotateItemAt(const Context &ctx,
                                    const Domain::Position &pos,
                                    const Domain::Item *preferredItem) {
  return !std::holds_alternative<std::monostate>(
      resolveRotateTarget(ctx, pos, preferredItem, false));
}

bool TileActionOps::rotateItemAt(const Context &ctx,
                                 const Domain::Position &pos,
                                 const Domain::Item *preferredItem,
                                 bool backwards) {
  if (!ctx.map || !ctx.history) {
    return false;
  }
  const auto target = resolveRotateTarget(ctx, pos, preferredItem, backwards);
  return std::visit(
      [&](const auto &t) -> bool {
        using T = std::decay_t<decltype(t)>;
        if constexpr (std::is_same_v<T, DoorSwitchTarget>) {
          return applyDoorSwitch(ctx, pos, t);
        } else if constexpr (std::is_same_v<T, ItemRotateTarget>) {
          return applyItemRotate(ctx, pos, t);
        } else if constexpr (std::is_same_v<T, CreatureRotateTarget>) {
          return applyCreatureRotate(ctx, pos, t, backwards);
        } else {
          return false;
        }
      },
      target);
}

bool TileActionOps::rotateCreatureAt(const Context &ctx,
                                     const Domain::Position &pos,
                                     bool backwards) {
  if (!ctx.map || !ctx.history) {
    return false;
  }
  Domain::Tile *tile = ctx.map->getTile(pos);
  auto *creature = tile ? tile->getCreature() : nullptr;
  if (!creature) {
    return false;
  }
  return applyCreatureRotate(
      ctx, pos, CreatureRotateTarget{.tile = tile, .creature = creature},
      backwards);
}

} // namespace MapEditor::Brushes
