#include "TileBrushMatchers.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <array>
#include <utility>

namespace MapEditor::Brushes::TileBrushMatchers {

namespace {

[[nodiscard]] bool matchesBrushType(const IBrush *brush,
                                    BrushType type) noexcept {
  return brush != nullptr && brush->getType() == type;
}

[[nodiscard]] bool matchesCollection(const IBrush *brush,
                                     bool collectionOnly) noexcept {
  return !collectionOnly ||
         (brush && brush->visibleInPalette() && brush->hasCollection());
}

[[nodiscard]] GroundBrush *
resolveMutableGroundBrush(const BrushRegistry &registry,
                          const Domain::Tile &tile) {
  const auto *resolved = GroundBrush::resolveGroundBrush(registry, tile);
  if (!resolved) {
    return nullptr;
  }
  return asBrush<GroundBrush>(
      registry.getBrushById(registry.getBrushId(resolved)));
}

[[nodiscard]] std::optional<ResolvedBrushSelection>
finalizePreferredSelection(IBrush *brush, BrushPickMode mode,
                           const Domain::Item *preferredItem) {
  auto selection = makeSelection(brush, mode);
  if (selection) {
    if (const auto *doodad = asBrush<DoodadBrush>(selection->brush)) {
      if (const uint16_t sid = Helpers::tryGetServerId16(preferredItem);
          sid != 0) {
        if (const auto varIdx = doodad->findVariantIndexForItem(sid)) {
          selection->variation = static_cast<int>(*varIdx);
        }
      }
    }
  }
  return selection;
}

[[nodiscard]] IBrush *pickBestItemBrushForRegistry(const BrushRegistry &registry,
                                                   const Domain::Tile &tile) {
  IBrush *fallbackBrush = nullptr;
  for (size_t index = tile.getItemCount(); index > 0; --index) {
    const auto *item = tile.getItem(index - 1);
    if (!item) {
      continue;
    }
    if (item->getOwnerBrushId() != InvalidBrushId) {
      if (auto *brush = registry.getBrushById(item->getOwnerBrushId());
          brush && brush->getType() != BrushType::Border) {
        return brush;
      }
    }
    const uint16_t sid = Helpers::tryGetServerId16(item);
    if (sid == 0) {
      continue;
    }
    const bool isBorder = Helpers::isItemGroundBorder(item, registry) ||
                          Helpers::isItemBorderBrushOwned(item, registry);
    for (auto *brush : registry.getRegisteredBrushesForItem(sid)) {
      if (!brush || brush->getType() == BrushType::Raw) {
        continue;
      }
      if (isBorder && brush->getType() == BrushType::Carpet) {
        continue;
      }
      return brush;
    }
    if (!fallbackBrush) {
      if (auto *brush = registry.getBrushForItem(sid);
          brush && !(isBorder && brush->getType() == BrushType::Carpet)) {
        fallbackBrush = brush;
      }
    }
  }
  return fallbackBrush;
}

} // namespace

IBrush *resolveNonRawOwnerMut(const Domain::Item *item,
                              const BrushRegistry &registry) {
  if (!item || item->getOwnerBrushId() == InvalidBrushId) {
    return nullptr;
  }
  IBrush *owner = registry.getBrushById(item->getOwnerBrushId());
  return (owner && owner->getType() != BrushType::Raw) ? owner : nullptr;
}

std::optional<ResolvedBrushSelection>
makeSelection(IBrush *brush, BrushPickMode mode, std::string displayName) {
  if (!brush) {
    return std::nullopt;
  }
  if (displayName.empty()) {
    displayName = brush->getName();
  }
  int preservedVariation = 0;
  if (const auto *doodad = asBrush<DoodadBrush>(brush)) {
    preservedVariation = static_cast<int>(doodad->getVariation());
  }
  return ResolvedBrushSelection{.brush = brush,
                                .mode = mode,
                                .displayName = std::move(displayName),
                                .variation = preservedVariation};
}

std::optional<ResolvedBrushSelection>
selectBrushById(const BrushRegistry *registry, BrushId brushId,
                BrushPickMode mode) {
  if (!registry || brushId == InvalidBrushId) {
    return std::nullopt;
  }
  return makeSelection(registry->getBrushById(brushId), mode);
}

IBrush *findOwnedItemBrushByType(const Domain::Tile &tile,
                                 const BrushRegistry *registry, BrushType type,
                                 bool collectionOnly) {
  if (!registry) {
    return nullptr;
  }
  for (size_t index = tile.getItemCount(); index > 0; --index) {
    const auto *item = tile.getItem(index - 1);
    if (!item || item->getOwnerBrushId() == InvalidBrushId) {
      continue;
    }
    if (auto *brush = registry->getBrushById(item->getOwnerBrushId());
        matchesBrushType(brush, type) &&
        matchesCollection(brush, collectionOnly)) {
      return brush;
    }
  }
  if (const auto *ground = tile.getGround();
      ground && ground->getOwnerBrushId() != InvalidBrushId) {
    if (auto *brush = registry->getBrushById(ground->getOwnerBrushId());
        matchesBrushType(brush, type) &&
        matchesCollection(brush, collectionOnly)) {
      return brush;
    }
  }
  return nullptr;
}

IBrush *findItemBrushByType(const Domain::Tile &tile, BrushRegistry *registry,
                            BrushType type, bool collectionOnly) {
  if (!registry) {
    return nullptr;
  }
  for (size_t index = tile.getItemCount(); index > 0; --index) {
    const auto *item = tile.getItem(index - 1);
    const uint16_t sid = Helpers::tryGetServerId16(item);
    if (sid == 0) {
      continue;
    }
    if (type == BrushType::Carpet || type == BrushType::Table) {
      auto *resolved = Helpers::resolveAlignedBrushForItem(item, *registry, type);
      if (!resolved) {
        continue;
      }
      if (matchesCollection(resolved, collectionOnly)) {
        return resolved;
      }
      if (resolveNonRawOwnerMut(item, *registry) != nullptr) {
        continue;
      }
    } else if (type == BrushType::Wall || type == BrushType::WallDecoration ||
               type == BrushType::Doodad) {
      if (const auto *owner = resolveNonRawOwnerMut(item, *registry);
          owner && owner->getType() != type) {
        continue;
      }
    }
    for (auto *brush : registry->getBrushesForItem(sid)) {
      if (matchesBrushType(brush, type) &&
          matchesCollection(brush, collectionOnly)) {
        return brush;
      }
    }
  }

  if (type == BrushType::Doodad) {
    if (const auto *ground = tile.getGround()) {
      const auto *groundOwner = resolveNonRawOwnerMut(ground, *registry);
      if (!groundOwner || groundOwner->getType() == BrushType::Doodad) {
        if (const uint16_t groundSid = Helpers::tryGetServerId16(ground);
            groundSid != 0) {
          for (auto *brush : registry->getBrushesForItem(groundSid)) {
            if (matchesBrushType(brush, type) &&
                matchesCollection(brush, collectionOnly)) {
              return brush;
            }
          }
        }
      }
    }
  }
  return nullptr;
}

std::optional<ResolvedBrushSelection>
selectPreferredBrushByType(BrushRegistry *registry, BrushType type,
                           BrushPickMode mode,
                           const Domain::Item *preferredItem,
                           bool collectionOnly) {
  if (!preferredItem || !registry) {
    return std::nullopt;
  }

  if (type == BrushType::Carpet || type == BrushType::Table) {
    auto *resolved =
        Helpers::resolveAlignedBrushForItem(preferredItem, *registry, type);
    if (!resolved) {
      return std::nullopt;
    }
    if (matchesCollection(resolved, collectionOnly)) {
      return makeSelection(resolved, mode);
    }
    if (resolveNonRawOwnerMut(preferredItem, *registry) != nullptr) {
      return std::nullopt;
    }
    const uint16_t sid = Helpers::tryGetServerId16(preferredItem);
    for (auto *brush : registry->getRegisteredBrushesForItem(sid)) {
      if (matchesBrushType(brush, type) &&
          matchesCollection(brush, collectionOnly)) {
        return makeSelection(brush, mode);
      }
    }
    return std::nullopt;
  }

  if (const BrushId ownerId = preferredItem->getOwnerBrushId();
      ownerId != InvalidBrushId) {
    auto *owner = registry->getBrushById(ownerId);
    if (owner && matchesBrushType(owner, type)) {
      return matchesCollection(owner, collectionOnly)
                 ? finalizePreferredSelection(owner, mode, preferredItem)
                 : std::nullopt;
    }
    if (type != BrushType::Raw &&
        resolveNonRawOwnerMut(preferredItem, *registry) != nullptr) {
      return std::nullopt;
    }
  }

  const uint16_t sid = Helpers::tryGetServerId16(preferredItem);
  if (sid == 0) {
    return std::nullopt;
  }
  for (auto *brush : registry->getBrushesForItem(sid)) {
    if (matchesBrushType(brush, type) &&
        matchesCollection(brush, collectionOnly)) {
      return finalizePreferredSelection(brush, mode, preferredItem);
    }
  }
  return std::nullopt;
}

std::optional<ResolvedBrushSelection>
selectBorderBrush(const BrushRegistry *registry, const Domain::Tile &tile,
                  const Domain::Item *preferredItem) {
  if (!registry) {
    return std::nullopt;
  }
  auto resolveForItem = [registry](const Domain::Item *item) -> IBrush * {
    if (!item) {
      return nullptr;
    }
    if (IBrush *owner = resolveNonRawOwnerMut(item, *registry)) {
      if (owner->getType() == BrushType::Border) {
        return owner;
      }
      if (owner->getType() != BrushType::Ground &&
          owner->getType() != BrushType::OptionalBorder) {
        return nullptr;
      }
    }
    if (const uint16_t sid = Helpers::tryGetServerId16(item); sid != 0) {
      if (const auto *md = registry->getBorderItemMetadata(sid);
          md && md->primaryTemplateId != 0) {
        return registry->getBorderBrush(md->primaryTemplateId);
      }
    }
    return nullptr;
  };

  if (IBrush *preferred = resolveForItem(preferredItem)) {
    return makeSelection(preferred, BrushPickMode::Border);
  }
  for (auto it = tile.getItems().rbegin(); it != tile.getItems().rend(); ++it) {
    if (IBrush *owner = resolveNonRawOwnerMut(it->get(), *registry);
        owner && owner->getType() == BrushType::Border) {
      return makeSelection(owner, BrushPickMode::Border);
    }
  }
  for (auto it = tile.getItems().rbegin(); it != tile.getItems().rend(); ++it) {
    if (IBrush *found = resolveForItem(it->get())) {
      return makeSelection(found, BrushPickMode::Border);
    }
  }
  return std::nullopt;
}

std::optional<ResolvedBrushSelection>
selectGroundBrush(const BrushRegistry *registry, const Domain::Tile &tile) {
  if (!registry || !tile.hasGround()) {
    return std::nullopt;
  }
  if (auto *resolved = resolveMutableGroundBrush(*registry, tile);
      resolved && resolved->getType() == BrushType::Ground) {
    return makeSelection(resolved, BrushPickMode::Ground);
  }
  return std::nullopt;
}

std::optional<ResolvedBrushSelection>
selectRawBrush(const Domain::Tile &tile, const Domain::Item *preferredItem) {
  auto makeRaw =
      [](const Domain::Item *item) -> std::optional<ResolvedBrushSelection> {
    if (!item || item->isInvalidOtbmItem()) {
      return std::nullopt;
    }
    const uint16_t sid = Helpers::tryGetServerId16(item);
    if (sid == 0) {
      return std::nullopt;
    }
    return ResolvedBrushSelection{.mode = BrushPickMode::Raw,
                                  .displayName = "RAW Item",
                                  .rawItemId = sid};
  };
  if (preferredItem) {
    return makeRaw(preferredItem);
  }
  if (tile.getItemCount() > 0) {
    if (auto sel = makeRaw(tile.getItem(tile.getItemCount() - 1))) {
      return sel;
    }
  }
  return tile.hasGround() ? makeRaw(tile.getGround()) : std::nullopt;
}

std::optional<ResolvedBrushSelection>
selectCollectionBrush(BrushRegistry *registry, const Domain::Tile &tile,
                      const Domain::Item *preferredItem) {
  static constexpr std::array<BrushType, 5> kCollectionTypes{
      BrushType::Wall, BrushType::Table, BrushType::Carpet, BrushType::Doodad,
      BrushType::Raw};
  for (const auto type : kCollectionTypes) {
    if (auto sel = selectPreferredBrushByType(
            registry, type, BrushPickMode::Collection, preferredItem, true)) {
      return sel;
    }
  }
  for (const auto type : kCollectionTypes) {
    if (auto *brush = findOwnedItemBrushByType(tile, registry, type, true)) {
      return makeSelection(brush, BrushPickMode::Collection);
    }
    if (auto *brush = findItemBrushByType(tile, registry, type, true)) {
      return makeSelection(brush, BrushPickMode::Collection);
    }
  }
  if (auto sel = selectGroundBrush(registry, tile);
      sel && sel->brush && sel->brush->visibleInPalette() &&
      sel->brush->hasCollection()) {
    sel->mode = BrushPickMode::Collection;
    return sel;
  }
  return std::nullopt;
}

DoorType getDoorTypeForItem(const Domain::Item &item,
                            const BrushRegistry *registry) {
  if (!registry) {
    return DoorType::Undefined;
  }
  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (sid == 0) {
    return DoorType::Undefined;
  }
  if (item.getOwnerBrushId() != InvalidBrushId) {
    if (const auto *ownerWall = asBrush<WallBrush>(
            registry->getBrushById(item.getOwnerBrushId()));
        ownerWall && ownerWall->getType() != BrushType::WallDecoration) {
      if (auto door = ownerWall->findDoorForItem(sid)) {
        return door->type;
      }
    }
  }
  for (auto *brush : registry->getBrushesForItem(sid)) {
    const auto *wallBrush = asBrush<WallBrush>(brush);
    if (!wallBrush || wallBrush->getType() == BrushType::WallDecoration) {
      continue;
    }
    if (auto door = wallBrush->findDoorForItem(sid)) {
      return door->type;
    }
  }
  return DoorType::Undefined;
}

DoorType getDoorTypeForTile(const Domain::Tile &tile,
                            const BrushRegistry *registry) {
  if (!registry) {
    return DoorType::Undefined;
  }
  for (size_t index = tile.getItemCount(); index > 0; --index) {
    const auto *item = tile.getItem(index - 1);
    if (!item) {
      continue;
    }
    if (const auto type = getDoorTypeForItem(*item, registry);
        type != DoorType::Undefined) {
      return type;
    }
  }
  return DoorType::Undefined;
}

std::vector<GroundBrush *>
findBorderGroundsForItem(const BrushRegistry &registry,
                         const Domain::Item *item) {
  std::vector<GroundBrush *> matches;
  if (!item) {
    return matches;
  }

  auto appendByServerId = [&](uint16_t sid) {
    if (sid == 0u) {
      return;
    }
    const auto *md = registry.getBorderItemMetadata(sid);
    const uint32_t tid = md ? md->primaryTemplateId : 0u;
    auto found = registry.getGroundBrushesUsingBorder(tid, sid);
    matches.insert(matches.end(), found.begin(), found.end());
  };

  if (IBrush *owner = resolveNonRawOwnerMut(item, registry)) {
    if (owner->getType() == BrushType::Border) {
      const auto *bb = static_cast<const BorderBrush *>(owner);
      auto found = registry.getGroundBrushesUsingBorder(bb->getBorderId());
      matches.insert(matches.end(), found.begin(), found.end());
    } else if (owner->getType() == BrushType::Ground) {
      matches.push_back(static_cast<GroundBrush *>(owner));
      appendByServerId(Helpers::tryGetServerId16(item));
    } else if (owner->getType() == BrushType::OptionalBorder) {
      appendByServerId(Helpers::tryGetServerId16(item));
    }
  } else if (const uint16_t sid = Helpers::tryGetServerId16(item);
             sid != 0u && registry.isRegisteredBorderItem(sid)) {
    appendByServerId(sid);
  }

  std::sort(matches.begin(), matches.end(),
            [](const GroundBrush *a, const GroundBrush *b) {
              const int cmp =
                  Utils::compareIgnoreCaseAscii(a->getName(), b->getName());
              if (cmp != 0) {
                return cmp < 0;
              }
              return a->getName() != b->getName() ? a->getName() < b->getName()
                                                  : a < b;
            });
  matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
  return matches;
}

std::vector<IBrush *>
resolveGroundBrushesFromTile(const BrushRegistry *registry,
                             const Domain::Tile &tile,
                             const Domain::Item *preferredItem) {
  if (!registry) {
    return {};
  }
  std::vector<IBrush *> result;
  if (tile.hasGround()) {
    if (auto *resolved = resolveMutableGroundBrush(*registry, tile);
        resolved && resolved->getType() == BrushType::Ground) {
      result.push_back(resolved);
    }
  }

  const Domain::Item *tileGround = tile.getGround();
  auto collectFromItem = [registry, tileGround](
                             const Domain::Item *item,
                             std::vector<GroundBrush *> &dest) {
    if (!item || item == tileGround) {
      return;
    }
    auto found = findBorderGroundsForItem(*registry, item);
    dest.insert(dest.end(), found.begin(), found.end());
  };

  auto appendSortedUnique = [&result](std::vector<GroundBrush *> &group) {
    std::sort(group.begin(), group.end(),
              [](const GroundBrush *a, const GroundBrush *b) {
                const int cmp =
                    Utils::compareIgnoreCaseAscii(a->getName(), b->getName());
                if (cmp != 0) {
                  return cmp < 0;
                }
                if (a->getName() != b->getName()) {
                  return a->getName() < b->getName();
                }
                return a < b;
              });
    group.erase(std::unique(group.begin(), group.end()), group.end());
    for (GroundBrush *gb : group) {
      if (gb && std::find(result.begin(), result.end(), gb) == result.end()) {
        result.push_back(gb);
      }
    }
  };

  if (preferredItem) {
    std::vector<GroundBrush *> preferredGrounds;
    collectFromItem(preferredItem, preferredGrounds);
    appendSortedUnique(preferredGrounds);
  }
  std::vector<GroundBrush *> otherBorderGrounds;
  for (auto it = tile.getItems().rbegin(); it != tile.getItems().rend(); ++it) {
    if (it->get() != preferredItem) {
      collectFromItem(it->get(), otherBorderGrounds);
    }
  }
  appendSortedUnique(otherBorderGrounds);
  return result;
}

IBrush *resolveRegistryBrushForTile(const BrushRegistry &registry,
                                    const Domain::Tile &tile,
                                    bool includeHouse) {
  if (tile.getCreature() && tile.getCreatureBrushId() != InvalidBrushId) {
    if (auto *brush = registry.getBrushById(tile.getCreatureBrushId())) {
      return brush;
    }
  }
  if (tile.getSpawnBrushId() != InvalidBrushId) {
    if (auto *brush = registry.getBrushById(tile.getSpawnBrushId())) {
      return brush;
    }
  }
  if (tile.getWaypointBrushId() != InvalidBrushId) {
    if (auto *brush = registry.getBrushById(tile.getWaypointBrushId())) {
      return brush;
    }
  }
  if (tile.getHouseExitBrushId() != InvalidBrushId) {
    if (auto *brush = registry.getBrushById(tile.getHouseExitBrushId())) {
      return brush;
    }
  }
  if (includeHouse && tile.getHouseBrushId() != InvalidBrushId) {
    if (auto *brush = registry.getBrushById(tile.getHouseBrushId())) {
      return brush;
    }
  }
  for (const auto flag :
       {Domain::TileFlag::ProtectionZone, Domain::TileFlag::NoPvp,
        Domain::TileFlag::NoLogout, Domain::TileFlag::PvpZone,
        Domain::TileFlag::Refresh}) {
    if (auto brushId = tile.getZoneBrushId(flag); brushId != InvalidBrushId) {
      if (auto *brush = registry.getBrushById(brushId)) {
        return brush;
      }
    }
  }
  if (const auto *creature = tile.getCreature()) {
    if (auto *brush =
            registry.getBrushForCreature(creature->name, creature->is_npc)) {
      return brush;
    }
    if (auto *brush = registry.getBrushForCreatureAny(creature->name)) {
      return brush;
    }
  }
  if (auto *brush = pickBestItemBrushForRegistry(registry, tile)) {
    return brush;
  }
  if (const auto *ground = tile.getGround()) {
    if (ground->getOwnerBrushId() != InvalidBrushId) {
      if (auto *brush = registry.getBrushById(ground->getOwnerBrushId())) {
        return brush;
      }
    }
    if (const uint16_t groundSid = Helpers::tryGetServerId16(ground);
        groundSid != 0) {
      if (auto *brush = registry.getBrushForItem(groundSid)) {
        return brush;
      }
    }
  }
  if (tile.getOptionalBorderBrushId() != InvalidBrushId) {
    return registry.getBrushById(tile.getOptionalBorderBrushId());
  }
  return nullptr;
}

} // namespace MapEditor::Brushes::TileBrushMatchers
