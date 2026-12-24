#pragma once

#include "BrushController.h"
#include "BrushRegistry.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Helpers/BorderOwnershipHelpers.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/ClientDataService.h"
#include "Types/DoorBrush.h"
#include "Types/GroundBrush.h"
#include "Types/OptionalBorderBrush.h"
#include "Types/RawBrush.h"
#include "Types/WallBrush.h"
#include <algorithm>

namespace MapEditor::Brushes {

inline bool matchesBrushType(const IBrush *brush, BrushType type) {
  return brush != nullptr && brush->getType() == type;
}

inline const Domain::Item *getTopTileItem(const Domain::Tile &tile) {
  if (tile.getItemCount() == 0) {
    return nullptr;
  }
  return tile.getItem(tile.getItemCount() - 1);
}

inline IBrush *findItemBrushByType(const Domain::Tile &tile,
                                   BrushRegistry *registry, BrushType type,
                                   bool collectionOnly = false) {
  if (!registry) {
    return nullptr;
  }

  auto matchesCollection = [collectionOnly](const IBrush *brush) noexcept {
    return !collectionOnly ||
           (brush && brush->visibleInPalette() && brush->hasCollection());
  };

  for (size_t index = tile.getItemCount(); index > 0; --index) {
    const auto *item = tile.getItem(index - 1);
    const uint16_t sid = Helpers::tryGetServerId16(item);
    if (sid == 0) {
      continue;
    }

    if (type == BrushType::Carpet || type == BrushType::Table) {
      auto *resolved =
          Helpers::resolveAlignedBrushForItem(item, *registry, type);
      if (!resolved) {
        continue;
      }
      if (matchesCollection(resolved)) {
        return resolved;
      }
      if (Helpers::resolveNonRawOwner(item, *registry) != nullptr) {
        continue;
      }
    } else if (type == BrushType::Wall || type == BrushType::WallDecoration ||
               type == BrushType::Doodad) {
      if (const auto *owner = Helpers::resolveNonRawOwner(item, *registry);
          owner && owner->getType() != type) {
        continue;
      }
    }

    for (auto *brush : registry->getBrushesForItem(sid)) {
      if (matchesBrushType(brush, type) && matchesCollection(brush)) {
        return brush;
      }
    }
  }

  if (type == BrushType::Doodad) {
    if (const auto *ground = tile.getGround()) {
      const auto *groundOwner = Helpers::resolveNonRawOwner(ground, *registry);
      if (!groundOwner || groundOwner->getType() == BrushType::Doodad) {
        if (const uint16_t groundSid = Helpers::tryGetServerId16(ground);
            groundSid != 0) {
          for (auto *brush : registry->getBrushesForItem(groundSid)) {
            if (matchesBrushType(brush, type) && matchesCollection(brush)) {
              return brush;
            }
          }
        }
      }
    }
  }

  return nullptr;
}

inline IBrush *findOwnedItemBrushByType(const Domain::Tile &tile,
                                        BrushRegistry *registry, BrushType type,
                                        bool collectionOnly = false) {
  if (!registry) {
    return nullptr;
  }

  for (size_t index = tile.getItemCount(); index > 0; --index) {
    const auto *item = tile.getItem(index - 1);
    if (!item || item->getOwnerBrushId() == InvalidBrushId) {
      continue;
    }

    if (auto *brush = registry->getBrushById(item->getOwnerBrushId());
        matchesBrushType(brush, type)) {
      if (!collectionOnly ||
          (brush->visibleInPalette() && brush->hasCollection())) {
        return brush;
      }
    }
  }

  if (const auto *ground = tile.getGround();
      ground && ground->getOwnerBrushId() != InvalidBrushId) {
    if (auto *brush = registry->getBrushById(ground->getOwnerBrushId());
        matchesBrushType(brush, type)) {
      if (!collectionOnly ||
          (brush->visibleInPalette() && brush->hasCollection())) {
        return brush;
      }
    }
  }

  return nullptr;
}

inline DoorType getDoorTypeForItem(const Domain::Item &item,
                                   BrushRegistry *registry) {
  if (!registry) {
    return DoorType::Undefined;
  }
  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (sid == 0) {
    return DoorType::Undefined;
  }

  if (item.getOwnerBrushId() != InvalidBrushId) {
    if (const auto *ownerWall = dynamic_cast<const WallBrush *>(
            registry->getBrushById(item.getOwnerBrushId()));
        ownerWall && ownerWall->getType() != BrushType::WallDecoration) {
      if (auto door = ownerWall->findDoorForItem(sid)) {
        return door->type;
      }
    }
  }

  for (auto *brush : registry->getBrushesForItem(sid)) {
    auto *wallBrush = dynamic_cast<WallBrush *>(brush);
    if (!wallBrush || wallBrush->getType() == BrushType::WallDecoration) {
      continue;
    }

    if (auto door = wallBrush->findDoorForItem(sid)) {
      return door->type;
    }
  }

  return DoorType::Undefined;
}

inline DoorType getDoorTypeForTile(const Domain::Tile &tile,
                                   BrushRegistry *registry) {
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

inline std::optional<ResolvedBrushSelection>
chooseFirst(std::optional<ResolvedBrushSelection> first,
            std::optional<ResolvedBrushSelection> second) {
  return first ? std::move(first) : std::move(second);
}

} // namespace MapEditor::Brushes
