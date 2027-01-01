#include "WallBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/WallConnectivityRebuilder.h"
#include "Brushes/Types/WallDoorHandler.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <unordered_set>

namespace MapEditor::Brushes {

namespace {

std::string normalizeName(const std::string &value) {
  return Utils::toLowerAscii(value);
}

struct WallVariantCycleResult {
  bool sawWall = false;
  bool cycled = false;
};

WallVariantCycleResult
tryCycleAnyWallVariantOnTile(const BrushRegistry &registry, Domain::Tile &tile,
                             std::mt19937 *rng) {
  WallVariantCycleResult result;
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }
    const auto *itemBrush = WallBrush::resolveWallBrushForItem(*item, registry);
    if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration) {
      continue;
    }
    result.sawWall = true;
    const auto itemId = static_cast<uint16_t>(item->getServerId());
    const auto replacementId = itemBrush->findNextWallVariant(itemId);
    if (!replacementId.has_value() || *replacementId == itemId) {
      continue;
    }
    const auto ownerId = item->getOwnerBrushId() != InvalidBrushId
                             ? item->getOwnerBrushId()
                             : registry.getBrushId(itemBrush);
    Domain::Item *targetItem = item.get();
    WallConnectivityRebuilder::updateWallItemVisualsKeepingOrder(
        tile, targetItem, registry, *replacementId, ownerId);
    if (const auto align = itemBrush->getAlignmentForItem(*replacementId)) {
      WallConnectivityRebuilder::updateConsecutiveDecorations(
          registry, tile, targetItem,
          [align = *align, rng](const WallBrush &deco,
                                const Domain::Item &)
              -> std::optional<uint16_t> {
            const uint16_t id = deco.getWallItemForAlign(align, rng);
            return id != 0 ? std::optional<uint16_t>(id) : std::nullopt;
          });
    }
    tile.markDirty();
    result.cycled = true;
    return result;
  }
  return result;
}

uint16_t selectInitialWallItem(const WallBrush &brush, std::mt19937 *rng) {
  if (const uint16_t itemId =
          brush.getWallItemForAlign(WallAlign::Horizontal, rng);
      itemId != 0) {
    return itemId;
  }
  for (size_t i = 0; i < WallBrush::kWallAlignCount; ++i) {
    const auto align = static_cast<WallAlign>(i);
    if (align == WallAlign::Untouchable) {
      continue;
    }
    if (const uint16_t itemId = brush.getWallItemForAlign(align, rng);
        itemId != 0) {
      return itemId;
    }
  }
  return brush.getWallItemForAlign(WallAlign::Untouchable, rng);
}

} // namespace

const WallBrush *
WallBrush::resolveWallBrushForItem(const Domain::Item &item,
                                   const BrushRegistry &registry) {
  if (item.getOwnerBrushId() != InvalidBrushId) {
    if (const auto *brush =
            asBrush<WallBrush>(registry.getBrushById(item.getOwnerBrushId()))) {
      return brush;
    }
  }

  for (auto *brush : registry.getBrushesForItem(item.getServerId())) {
    if (const auto *wallBrush = asBrush<WallBrush>(brush)) {
      return wallBrush;
    }
  }

  return nullptr;
}

void WallBrush::updateWallItemVisualsKeepingOrder(Domain::Tile &tile,
                                                  Domain::Item *wallItem,
                                                  const BrushRegistry &registry,
                                                  uint16_t newId,
                                                  BrushId ownerBrushId) {
  WallConnectivityRebuilder::updateWallItemVisualsKeepingOrder(
      tile, wallItem, registry, newId, ownerBrushId);
}

WallBrush::WallBrush(std::string name, uint32_t lookId, BrushRegistry &registry)
    : BrushBase(std::move(name), lookId, true), registry_(registry),
      normalizedName_(normalizeName(getName())) {}

WallBrush::~WallBrush() {
  registry_.onBrushDestroying(this);
}

bool WallBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                     const DrawContext &ctx) {
  if (!tile) {
    return false;
  }

  const auto placement = placeWallTile(*tile, ctx);
  if (!placement.changed) {
    return false;
  }

  if (placement.requiresRebuild &&
      (!ctx.brushSettings || ctx.brushSettings->getAutoBorder())) {
    rebuildAround(map, tile->getPosition());
  }
  map.markChanged();
  return true;
}

bool WallBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile || !eraseFromTile(*tile)) {
    return false;
  }
  rebuildAround(map, tile->getPosition());
  map.markChanged();
  return true;
}

bool WallBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile || !eraseFromTile(*tile)) {
    return false;
  }
  if (!ctx.brushSettings || ctx.brushSettings->getAutoBorder()) {
    rebuildAround(map, tile->getPosition());
  }
  map.markChanged();
  return true;
}

WallBrush::DirectPlacementResult
WallBrush::placeWallTile(Domain::Tile &tile, const DrawContext &ctx) const {
  if (ctx.specialAction) {
    const bool preferLocked =
        ctx.brushSettings && ctx.brushSettings->getLockDoors();
    const auto doorToggle =
        WallDoorHandler(registry_).tryToggleAnyDoorOnTile(tile, preferLocked);
    if (doorToggle.toggled) {
      return {.changed = true, .requiresRebuild = false};
    }

    const auto variantCycle =
        tryCycleAnyWallVariantOnTile(registry_, tile, ctx.rng);
    if (variantCycle.cycled) {
      return {.changed = true, .requiresRebuild = false};
    }

    if (doorToggle.sawDoor || variantCycle.sawWall) {
      return {};
    }
  }

  const uint16_t itemId = selectInitialWallItem(*this, ctx.rng);
  if (itemId == 0) {
    return {};
  }

  tile.removeItemsIf([this](const Domain::Item *item) { return ownsItem(item); });
  tile.addItem(Types::createTypedItem(ctx, itemId));
  const bool deferNeighborRebuild = ctx.isDragging && !ctx.specialAction;
  return {.changed = true, .requiresRebuild = !deferNeighborRebuild};
}

bool WallBrush::eraseFromTile(Domain::Tile &tile) const {
  return tile.removeItemsIf(
             [this](const Domain::Item *item) { return ownsItem(item); }) > 0;
}

bool WallBrush::ownsItem(const Domain::Item *item) const {
  if (!item) {
    return false;
  }
  const uint16_t itemId = static_cast<uint16_t>(item->getServerId());
  return visitRedirectChain([itemId](const WallBrush &brush) {
    return brush.ownedItemIds_.contains(itemId);
  });
}

void WallBrush::collectOwnedItemIds(std::vector<uint16_t> &out) const {
  std::unordered_set<uint16_t> seen;
  for (const auto &node : wallNodes_) {
    for (const auto &[itemId, _] : node.getItems()) {
      if (itemId > 0 && itemId <= 0xFFFFu) {
        const auto id = static_cast<uint16_t>(itemId);
        if (seen.insert(id).second) {
          out.push_back(id);
        }
      }
    }
  }
  for (const auto &doors : doorNodes_) {
    for (const auto &door : doors) {
      for (const uint32_t itemId : door.items) {
        if (itemId > 0 && itemId <= 0xFFFFu) {
          const auto id = static_cast<uint16_t>(itemId);
          if (seen.insert(id).second) {
            out.push_back(id);
          }
        }
      }
    }
  }
}

void WallBrush::collectDoorItemIds(DoorType type,
                                   std::vector<uint16_t> &out) const {
  std::unordered_set<uint16_t> seen;
  for (const auto &doors : doorNodes_) {
    for (const auto &door : doors) {
      if (door.type != type) {
        continue;
      }
      for (const uint32_t itemId : door.items) {
        if (itemId > 0 && itemId <= 0xFFFFu) {
          const auto id = static_cast<uint16_t>(itemId);
          if (seen.insert(id).second) {
            out.push_back(id);
          }
        }
      }
    }
  }
}

void WallBrush::addWallItem(WallAlign align, uint16_t itemId, uint32_t chance) {
  wallNodes_[static_cast<size_t>(align)].addItem(itemId, chance);
  itemAlignments_[itemId] = align;
  ownedItemIds_.insert(itemId);
  registry_.registerItemBinding(itemId, this);
  if (lookId_ == 0) {
    lookId_ = itemId;
  }
}

void WallBrush::addDoorItem(WallAlign align, DoorNode door) {
  door.alignment = align;
  for (const auto itemId : door.items) {
    const auto itemId16 = static_cast<uint16_t>(itemId);
    doorNodesByItemId_.try_emplace(itemId16, door);
    itemAlignments_[itemId16] = align;
    ownedItemIds_.insert(itemId16);
    registry_.registerItemBinding(itemId16, this);
    if (lookId_ == 0) {
      lookId_ = itemId;
    }
  }
  doorNodes_[static_cast<size_t>(align)].push_back(std::move(door));
}

void WallBrush::addRedirectName(const std::string &name) {
  if (name.empty()) {
    return;
  }
  redirectNames_.insert(normalizeName(name));
  redirectBrushesCacheDirty_ = true;
}

void WallBrush::addFriendName(const std::string &name) {
  if (name.empty()) {
    return;
  }
  friendNames_.insert(normalizeName(name));
}

void WallBrush::addWallHateMeItem(uint16_t itemId) {
  wallHateMeItems_.insert(itemId);
  registry_.registerWallHateMeItem(itemId);
}

bool WallBrush::isWallHateMeItem(uint16_t itemId) const {
  return registry_.isWallHateMeItem(itemId);
}

uint16_t WallBrush::getPreviewItemId() const {
  if (const auto itemId = getWallItemForAlign(WallAlign::Horizontal);
      itemId != 0) {
    return itemId;
  }
  return static_cast<uint16_t>(lookId_);
}

void WallBrush::rebuildAround(Domain::ChunkedMap &map,
                              const Domain::Position &center) const {
  WallConnectivityRebuilder(registry_).rebuildAround(*this, map, center);
}

void WallBrush::rebuildTiles(Domain::ChunkedMap &map,
                             std::span<const Domain::Position> positions,
                             std::mt19937 *rng) const {
  WallConnectivityRebuilder(registry_).rebuildTiles(*this, map, positions, rng);
}

void WallBrush::rebuildTile(Domain::ChunkedMap &map,
                            const Domain::Position &pos,
                            std::mt19937 *rng) const {
  WallConnectivityRebuilder(registry_).rebuildTile(*this, map, pos, rng);
}

std::optional<uint16_t>
WallBrush::previewDoorItem(const Domain::Tile &tile, DoorType type, bool open,
                           bool preferLocked,
                           const Domain::ChunkedMap *map) const {
  return WallDoorHandler(registry_).previewDoorItem(*this, tile, type, open,
                                                    preferLocked, map);
}

bool WallBrush::canApplyDoor(const Domain::Tile &tile, DoorType type, bool open,
                             bool preferLocked) const {
  return WallDoorHandler(registry_).canApplyDoor(*this, tile, type, open,
                                                 preferLocked);
}

bool WallBrush::applyDoor(Domain::ChunkedMap &map, Domain::Tile &tile,
                          DoorType type, bool open, bool preferLocked,
                          BrushId ownerBrushId, bool autoAssignDoorId) const {
  return WallDoorHandler(registry_).applyDoor(*this, map, tile, type, open,
                                              preferLocked, ownerBrushId,
                                              autoAssignDoorId);
}

bool WallBrush::removeDoor(Domain::ChunkedMap &map, Domain::Tile &tile,
                           const Domain::Item *preferredItem) const {
  return WallDoorHandler(registry_).removeDoor(*this, map, tile, preferredItem);
}

bool WallBrush::switchDoor(Domain::ChunkedMap &map, Domain::Tile &tile,
                           const Domain::Item *preferredItem,
                           bool preferLocked) const {
  return WallDoorHandler(registry_).switchDoor(*this, map, tile, preferredItem,
                                               preferLocked);
}

std::optional<WallAlign> WallBrush::getAlignmentForItem(uint16_t itemId) const {
  std::optional<WallAlign> alignment;
  visitRedirectChain([&](const WallBrush &brush) {
    if (const auto it = brush.itemAlignments_.find(itemId);
        it != brush.itemAlignments_.end()) {
      alignment = it->second;
      return true;
    }
    return false;
  });
  return alignment;
}

uint16_t WallBrush::getWallItemForAlign(WallAlign align,
                                        std::mt19937 *rng) const {
  uint16_t itemId = 0;
  std::mt19937 &activeRng = rng ? *rng : registry_.getRng();
  visitRedirectChain([&](const WallBrush &brush) {
    itemId =
        brush.wallNodes_[static_cast<size_t>(align)].getRandomItem(activeRng);
    return itemId != 0;
  });
  return itemId;
}

std::optional<uint16_t>
WallBrush::findNextWallVariant(uint16_t currentItemId) const {
  const auto alignment = getAlignmentForItem(currentItemId);
  if (!alignment.has_value()) {
    return std::nullopt;
  }

  std::vector<uint16_t> candidates;
  visitRedirectChain([&](const WallBrush &brush) {
    for (const auto &[candidateId, _] :
         brush.wallNodes_[static_cast<size_t>(*alignment)].getItems()) {
      if (candidateId == 0 ||
          std::find(candidates.begin(), candidates.end(), candidateId) !=
              candidates.end()) {
        continue;
      }

      candidates.push_back(static_cast<uint16_t>(candidateId));
    }

    return false;
  });

  if (candidates.size() <= 1) {
    return std::nullopt;
  }

  const auto currentIt =
      std::find(candidates.begin(), candidates.end(), currentItemId);
  if (currentIt == candidates.end()) {
    return candidates.front();
  }

  auto nextIt = std::next(currentIt);
  if (nextIt == candidates.end()) {
    nextIt = candidates.begin();
  }

  return *nextIt;
}

std::optional<DoorNode> WallBrush::getDoorItemForAlign(WallAlign align,
                                                       DoorType type, bool open,
                                                       bool preferLocked) const {
  return WallDoorHandler(registry_).selectDoorItem(*this, align, type, open,
                                                   preferLocked);
}

std::optional<DoorNode> WallBrush::findDoorForItem(uint16_t itemId) const {
  return WallDoorHandler(registry_).findDoorForItem(*this, itemId);
}

std::optional<DoorNode> WallBrush::findOwnDoorForItem(uint16_t itemId) const {
  if (const auto it = doorNodesByItemId_.find(itemId);
      it != doorNodesByItemId_.end()) {
    return it->second;
  }
  return std::nullopt;
}

const std::vector<const WallBrush *> &WallBrush::getRedirectBrushes() const {
  const uint64_t registryEpoch = registry_.getMutationEpoch();
  if (!redirectBrushesCacheDirty_ && cachedRegistryEpoch_ == registryEpoch) {
    return redirectBrushesCache_;
  }

  redirectBrushesCache_.clear();
  redirectBrushesCacheDirty_ = false;
  cachedRegistryEpoch_ = registryEpoch;
  if (redirectNames_.empty()) {
    return redirectBrushesCache_;
  }

  for (auto *brush : registry_.getAllBrushes()) {
    const auto *wallBrush = asBrush<WallBrush>(brush);
    if (!wallBrush || wallBrush == this) {
      continue;
    }

    if (redirectNames_.contains(normalizeName(wallBrush->getName()))) {
      redirectBrushesCache_.push_back(wallBrush);
    }
  }
  return redirectBrushesCache_;
}

bool WallBrush::connectsTo(const IBrush *brush) const {
  if (brush == this) {
    return true;
  }

  const auto *wallBrush = asBrush<WallBrush>(brush);
  if (!wallBrush) {
    return false;
  }

  // Redirect friends (bidirectional)
  if (redirectNames_.contains(wallBrush->normalizedName_) ||
      wallBrush->redirectNames_.contains(normalizedName_)) {
    return true;
  }
  // Non-redirect friends (bidirectional)
  if (friendNames_.contains(wallBrush->normalizedName_) ||
      wallBrush->friendNames_.contains(normalizedName_)) {
    return true;
  }
  return false;
}

} // namespace MapEditor::Brushes
