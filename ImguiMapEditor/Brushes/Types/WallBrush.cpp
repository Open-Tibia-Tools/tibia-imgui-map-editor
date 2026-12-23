#include "WallBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <tuple>
#include <unordered_set>

namespace MapEditor::Brushes {

namespace {

std::string normalizeName(const std::string &value) {
  std::string normalized = value;
  std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return normalized;
}

} // namespace

extern const std::array<std::tuple<int, int, WallNeighbor>, 4> kWallNeighbors{{
    {0, -1, WallNeighbor::North},
    {-1, 0, WallNeighbor::West},
    {1, 0, WallNeighbor::East},
    {0, 1, WallNeighbor::South},
}};

const WallBrush *WallBrush::resolveWallBrushForItem(const Domain::Item &item,
                                                     const BrushRegistry &registry) {
  if (item.getOwnerBrushId() != InvalidBrushId) {
    if (const auto *brush =
            dynamic_cast<const WallBrush *>(registry.getBrushById(item.getOwnerBrushId()))) {
      return brush;
    }
  }

  for (auto *brush : registry.getBrushesForItem(item.getServerId())) {
    if (const auto *wallBrush = dynamic_cast<const WallBrush *>(brush)) {
      return wallBrush;
    }
  }

  return nullptr;
}

WallBrush::WallBrush(std::string name, uint32_t lookId, BrushRegistry &registry)
    : BrushBase(std::move(name), lookId, true), registry_(registry),
      normalizedName_(normalizeName(getName())) {}

void WallBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                     const DrawContext &ctx) {
  if (!tile) {
    return;
  }

  const auto placement = placeWallTile(*tile, ctx);
  if (!placement.changed) {
    return;
  }

  if (placement.requiresRebuild && (!ctx.brushSettings || ctx.brushSettings->getAutoBorder())) {
    rebuildAround(map, tile->getPosition());
  }
  map.markChanged();
}

void WallBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return;
  }
  if (!eraseFromTile(*tile)) {
    return;
  }
  rebuildAround(map, tile->getPosition());
  map.markChanged();
}

void WallBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile || !eraseFromTile(*tile)) {
    return;
  }
  if (!ctx.brushSettings || ctx.brushSettings->getAutoBorder()) {
    rebuildAround(map, tile->getPosition());
  }
  map.markChanged();
}

WallBrush::DirectPlacementResult
WallBrush::placeWallTile(Domain::Tile &tile, const DrawContext &ctx) const {
  if (ctx.specialAction) {
    // Pass 1: toggle any non-decoration wall brush door on tile.
    bool sawDoor = false;
    for (const auto &item : tile.getItems()) {
      if (!item) {
        continue;
      }
      const auto *itemBrush = resolveWallBrushForItem(*item, registry_);
      if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration) {
        continue;
      }
      const auto itemId = static_cast<uint16_t>(item->getServerId());
      const auto door = itemBrush->findDoorForItem(itemId);
      if (!door.has_value()) {
        continue;
      }
      sawDoor = true;
      const bool preferLocked =
          ctx.brushSettings && ctx.brushSettings->getLockDoors();
      const auto align =
          itemBrush->findAlignmentForItem(itemId).value_or(door->alignment);
      const auto toggled = itemBrush->selectDoorItem(
          align, door->type, !door->isOpen, preferLocked);
      if (!toggled || toggled->isOpen == door->isOpen ||
          toggled->getItem() == 0 || toggled->getItem() == itemId) {
        continue;
      }
      const auto ownerId = item->getOwnerBrushId() != InvalidBrushId
                               ? item->getOwnerBrushId()
                               : registry_.getBrushId(itemBrush);
      Types::updateItemVisuals(
          *item, registry_, static_cast<uint16_t>(toggled->getItem()), ownerId);
      itemBrush->updateConsecutiveDecorations(
          tile, item.get(),
          [align, toggled, preferLocked](const WallBrush &deco,
                                         const Domain::Item &)
              -> std::optional<uint16_t> {
            if (const auto dd = deco.getDoorItemForAlign(
                    align, toggled->type, toggled->isOpen, preferLocked)) {
              return static_cast<uint16_t>(dd->getItem());
            }
            return std::nullopt;
          });
      tile.markDirty();
      return {.changed = true, .requiresRebuild = false};
    }

    // Pass 2: cycle variant on any non-decoration wall item via its own brush.
    bool sawWall = false;
    for (const auto &item : tile.getItems()) {
      if (!item) {
        continue;
      }
      const auto *itemBrush = resolveWallBrushForItem(*item, registry_);
      if (!itemBrush || itemBrush->getType() == BrushType::WallDecoration) {
        continue;
      }
      sawWall = true;
      const auto itemId = static_cast<uint16_t>(item->getServerId());
      const auto replacementId = itemBrush->findNextWallVariant(itemId);
      if (!replacementId.has_value() || *replacementId == itemId) {
        continue;
      }
      const auto ownerId = item->getOwnerBrushId() != InvalidBrushId
                               ? item->getOwnerBrushId()
                               : registry_.getBrushId(itemBrush);
      Types::updateItemVisuals(*item, registry_, *replacementId, ownerId);
      if (const auto align = itemBrush->findAlignmentForItem(*replacementId)) {
        itemBrush->updateConsecutiveDecorations(
            tile, item.get(),
            [align = *align, rng = ctx.rng](const WallBrush &deco,
                                            const Domain::Item &)
                -> std::optional<uint16_t> {
              const uint16_t id = deco.getWallItemForAlign(align, rng);
              return id != 0 ? std::optional<uint16_t>(id) : std::nullopt;
            });
      }
      tile.markDirty();
      return {.changed = true, .requiresRebuild = false};
    }

    if (sawDoor || sawWall) {
      return {};
    }
  }

  uint16_t itemId = selectWallItem(WallAlign::Horizontal, ctx.rng);
  if (itemId == 0) {
    for (size_t i = 0; i < kWallAlignCount; ++i) {
      const auto align = static_cast<WallAlign>(i);
      if (align == WallAlign::Untouchable) {
        continue;
      }
      if (itemId = selectWallItem(align, ctx.rng); itemId != 0) {
        break;
      }
    }
    if (itemId == 0) {
      itemId = selectWallItem(WallAlign::Untouchable, ctx.rng);
    }
  }
  if (itemId == 0) {
    return {};
  }

  tile.removeItemsIf([this](const Domain::Item *item) { return ownsItem(item); });
  tile.addItem(Types::createTypedItem(ctx, itemId));
  const bool deferNeighborRebuild =
      ctx.isDragging && !ctx.specialAction;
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
  return visitWallRedirectChain([itemId](const WallBrush &brush) {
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
    doorNodesByItemId_.try_emplace(itemId, door);
    itemAlignments_[itemId] = align;
    ownedItemIds_.insert(itemId);
    registry_.registerItemBinding(itemId, this);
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
  if (registry_.isWallHateMeItem(itemId)) {
    return true;
  }
  bool found = false;
  visitWallRedirectChain([&](const WallBrush &brush) {
    if (brush.wallHateMeItems_.contains(itemId)) {
      found = true;
      return true;
    }
    return false;
  });
  return found;
}

uint16_t WallBrush::getPreviewItemId() const {
  if (const auto itemId = selectWallItem(WallAlign::Horizontal); itemId != 0) {
    return itemId;
  }
  return lookId_;
}

std::optional<WallAlign> WallBrush::getAlignmentForItem(uint16_t itemId) const {
  return findAlignmentForItem(itemId);
}

uint16_t WallBrush::getWallItemForAlign(WallAlign align,
                                        std::mt19937 *rng) const {
  return selectWallItem(align, rng);
}


void WallBrush::rebuildAround(Domain::ChunkedMap &map,
                              const Domain::Position &center) const {
  if (getType() == BrushType::WallDecoration) {
    return;
  }
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      rebuildTile(map, {center.x + dx, center.y + dy, center.z});
    }
  }
}

void WallBrush::rebuildTiles(
    Domain::ChunkedMap &map, std::span<const Domain::Position> positions,
    std::mt19937 *rng) const {
  for (const auto &pos : positions) {
    rebuildTile(map, pos, rng);
  }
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
    auto *wallBrush = dynamic_cast<const WallBrush *>(brush);
    if (!wallBrush || wallBrush == this) {
      continue;
    }

    if (redirectNames_.contains(normalizeName(wallBrush->getName()))) {
      redirectBrushesCache_.push_back(wallBrush);
    }
  }
  return redirectBrushesCache_;
}

bool WallBrush::isWallGroupItem(uint16_t itemId) const {
  for (auto *brush : registry_.getBrushesForItem(itemId)) {
    auto *wallBrush = dynamic_cast<const WallBrush *>(brush);
    if (wallBrush && wallBrush->getType() != BrushType::WallDecoration &&
        connectsTo(wallBrush)) {
      return true;
    }
  }

  return findAlignmentForItem(itemId).has_value();
}

std::optional<WallAlign> WallBrush::findAlignmentForItem(uint16_t itemId) const {
  std::optional<WallAlign> alignment;
  visitWallRedirectChain([&](const WallBrush &brush) {
    if (const auto it = brush.itemAlignments_.find(itemId);
        it != brush.itemAlignments_.end()) {
      alignment = it->second;
      return true;
    }
    return false;
  });
  return alignment;
}

std::optional<uint16_t> WallBrush::findNextWallVariant(uint16_t currentItemId) const {
  const auto alignment = findAlignmentForItem(currentItemId);
  if (!alignment.has_value()) {
    return std::nullopt;
  }

  std::vector<uint16_t> candidates;
  visitWallRedirectChain([&](const WallBrush &brush) {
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

uint16_t WallBrush::selectWallItem(WallAlign align, std::mt19937 *rng) const {
  uint16_t itemId = 0;
  std::mt19937 &activeRng = rng ? *rng : registry_.getRng();
  visitWallRedirectChain([&](const WallBrush &brush) {
    itemId = brush.wallNodes_[static_cast<size_t>(align)].getRandomItem(activeRng);
    return itemId != 0;
  });
  return itemId;
}



} // namespace MapEditor::Brushes
