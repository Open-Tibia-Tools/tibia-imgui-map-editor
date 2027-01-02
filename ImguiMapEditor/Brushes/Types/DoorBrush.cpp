#include "DoorBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Core/IBrushSettings.h"
#include <unordered_set>

namespace MapEditor::Brushes {

namespace {

constexpr bool kPreferLocked = true;
constexpr bool kNoLockPref = false;

std::optional<bool> resolveDoorOpenState(const Domain::Tile &tile,
                                         const WallBrush &wallBrush) {
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }

    if (const auto door =
            wallBrush.findDoorForItem(static_cast<uint16_t>(item->getServerId()));
        door) {
      return door->isOpen;
    }
  }

  return std::nullopt;
}

bool computeTargetOpenState(const Domain::Tile &tile,
                            const WallBrush &wallBrush, bool defaultOpen,
                            bool altPressed) {
  const auto existingOpen = resolveDoorOpenState(tile, wallBrush);
  if (altPressed) {
    return existingOpen.has_value() ? !*existingOpen : true;
  }
  return existingOpen.value_or(defaultOpen);
}

} // namespace

DoorBrush::DoorBrush(std::string name, uint32_t lookId, DoorType doorType,
                     BrushRegistry &registry)
    : BrushBase(std::move(name), lookId, true), doorType_(doorType),
      registry_(registry) {}

DoorBrush::~DoorBrush() {
  registry_.onBrushDestroying(this);
}

bool DoorBrush::canDraw(const Domain::ChunkedMap &map,
                        const Domain::Position &pos) const {
  const auto *tile = map.getTile(pos);
  const auto *wallBrush = findWallBrush(tile);
  if (!tile || !wallBrush) {
    return false;
  }

  const bool open = computeTargetOpenState(*tile, *wallBrush, open_, false);
  return wallBrush->canApplyDoor(*tile, doorType_, open, kNoLockPref) ||
         wallBrush->canApplyDoor(*tile, doorType_, open, kPreferLocked);
}

bool DoorBrush::canUndraw(const Domain::ChunkedMap &map,
                          const Domain::Position &pos) const {
  const auto *tile = map.getTile(pos);
  return findWallBrushWithDoor(tile) != nullptr;
}

bool DoorBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                     const DrawContext &ctx) {
  if (!tile) {
    return false;
  }

  if (auto *wallBrush = findWallBrush(tile)) {
    const bool altPressed = (ctx.modifiers & Modifiers::Alt) != 0;
    const bool open =
        computeTargetOpenState(*tile, *wallBrush, open_, altPressed);
    const bool lockedPref =
        ctx.brushSettings && ctx.brushSettings->getLockDoors();
    const bool autoAssignDoorId =
        ctx.brushSettings ? ctx.brushSettings->getAutoAssignDoorId() : true;
    return wallBrush->applyDoor(map, *tile, doorType_, open,
                                doorType_ == DoorType::Locked || lockedPref,
                                InvalidBrushId, autoAssignDoorId);
  }
  return false;
}

bool DoorBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  return undraw(map, tile, DrawContext{});
}

bool DoorBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile) {
    return false;
  }

  bool wasHateMe = false;
  if (auto *wallBrush = findWallBrushWithDoor(tile, &wasHateMe)) {
    if (!wallBrush->removeDoor(map, *tile)) {
      return false;
    }
    if (wasHateMe &&
        (!ctx.brushSettings || ctx.brushSettings->getAutoBorder())) {
      wallBrush->rebuildAround(map, tile->getPosition());
    }
    return true;
  }
  return false;
}

uint16_t DoorBrush::resolvePreviewItemId(const Domain::ChunkedMap &map,
                                         const Domain::Tile &tile,
                                         bool forceOpen,
                                         bool preferLocked) const {
  const auto *wallBrush = findWallBrush(&tile);
  if (!wallBrush) {
    return 0;
  }

  const bool open =
      computeTargetOpenState(tile, *wallBrush, open_, forceOpen);
  const bool locked = (doorType_ == DoorType::Locked) || preferLocked;
  return wallBrush->previewDoorItem(tile, doorType_, open, locked, &map)
      .value_or(0);
}

uint16_t DoorBrush::getFallbackItemId() const {
  if (lookId_ > 0 && lookId_ <= 0xFFFFu) {
    return static_cast<uint16_t>(lookId_);
  }

  const uint64_t epoch = registry_.getMutationEpoch();
  if (cachedFallbackEpoch_ == epoch) {
    return cachedFallbackItemId_;
  }

  cachedFallbackEpoch_ = epoch;
  cachedFallbackItemId_ = 0;
  std::vector<uint16_t> scratch;
  for (auto *brush : registry_.getAllBrushes()) {
    const auto *wallBrush = asBrush<WallBrush>(brush);
    if (!wallBrush) {
      continue;
    }
    scratch.clear();
    wallBrush->collectDoorItemIds(doorType_, scratch);
    if (!scratch.empty() && scratch.front() != 0) {
      cachedFallbackItemId_ = scratch.front();
      break;
    }
  }
  return cachedFallbackItemId_;
}

void DoorBrush::collectOwnedItemIds(std::vector<uint16_t> &out) const {
  std::unordered_set<uint16_t> seen;
  if (lookId_ > 0 && lookId_ <= 0xFFFFu) {
    const auto id = static_cast<uint16_t>(lookId_);
    if (seen.insert(id).second) {
      out.push_back(id);
    }
  }

  std::vector<uint16_t> scratch;
  for (auto *brush : registry_.getAllBrushes()) {
    const auto *wallBrush = asBrush<WallBrush>(brush);
    if (!wallBrush) {
      continue;
    }
    scratch.clear();
    wallBrush->collectDoorItemIds(doorType_, scratch);
    for (const uint16_t id : scratch) {
      if (id != 0 && seen.insert(id).second) {
        out.push_back(id);
      }
    }
  }
}

WallBrush *DoorBrush::findWallBrushWithDoor(const Domain::Tile *tile,
                                            bool *outWasHateMe) const {
  if (outWasHateMe) {
    *outWasHateMe = false;
  }
  if (!tile) {
    return nullptr;
  }
  const auto resolved = resolveDoorTarget(tile, &registry_, nullptr);
  if (resolved.wallBrush && resolved.item && outWasHateMe) {
    *outWasHateMe = resolved.wallBrush->isWallHateMeItem(
        static_cast<uint16_t>(resolved.item->getServerId()));
  }
  return resolved.wallBrush
             ? asBrush<WallBrush>(
                   registry_.getBrushById(registry_.getBrushId(resolved.wallBrush)))
             : nullptr;
}

WallBrush *DoorBrush::findWallBrush(const Domain::Tile *tile) const {
  if (!tile) {
    return nullptr;
  }

  auto *firstWall = static_cast<WallBrush *>(nullptr);
  for (const auto &item : tile->getItems()) {
    if (!item) {
      continue;
    }

    auto consider = [&](WallBrush *candidate) -> WallBrush * {
      if (!candidate || candidate->getType() == BrushType::WallDecoration) {
        return nullptr;
      }
      if (!firstWall) {
        firstWall = candidate;
      }
      const bool open =
          computeTargetOpenState(*tile, *candidate, open_, false);
      if (candidate->canApplyDoor(*tile, doorType_, open, kNoLockPref) ||
          candidate->canApplyDoor(*tile, doorType_, open, kPreferLocked)) {
        return candidate;
      }
      return nullptr;
    };

    if (item->getOwnerBrushId() != InvalidBrushId) {
      if (auto *match = consider(asBrush<WallBrush>(
              registry_.getBrushById(item->getOwnerBrushId())))) {
        return match;
      }
    }

    for (auto *brush :
         registry_.getBrushesForItem(static_cast<uint16_t>(item->getServerId()))) {
      if (auto *match = consider(asBrush<WallBrush>(brush))) {
        return match;
      }
    }
  }

  return firstWall;
}

} // namespace MapEditor::Brushes
