#pragma once

#include "BrushController.h"
#include "BrushRegistry.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Types/GroundBrush.h"
#include "Types/WallBrush.h"
#include "Types/DoorBrush.h"
#include "Types/OptionalBorderBrush.h"
#include "Types/RawBrush.h"
#include "Services/ClientDataService.h"
#include "Services/Autoborder/AutoborderEngine.h"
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

inline IBrush *findItemBrushByType(const Domain::Tile &tile, BrushRegistry *registry,
                            BrushType type, bool collectionOnly = false) {
  if (!registry) {
    return nullptr;
  }

  for (size_t index = tile.getItemCount(); index > 0; --index) {
    const auto *item = tile.getItem(index - 1);
    if (!item) {
      continue;
    }

    for (auto *brush : registry->getBrushesForItem(item->getServerId())) {
      if (!matchesBrushType(brush, type)) {
        continue;
      }
      if (collectionOnly && (!brush->visibleInPalette() || !brush->hasCollection())) {
        continue;
      }
      if (brush) {
        return brush;
      }
    }
  }

  if (type == BrushType::Doodad) {
    if (const auto *ground = tile.getGround()) {
      for (auto *brush : registry->getBrushesForItem(ground->getServerId())) {
        if (!matchesBrushType(brush, type)) {
          continue;
        }
        if (collectionOnly &&
            (!brush->visibleInPalette() || !brush->hasCollection())) {
          continue;
        }
        if (brush) {
          return brush;
        }
      }
    }
  }

  return nullptr;
}

inline IBrush *findOwnedItemBrushByType(const Domain::Tile &tile, BrushRegistry *registry,
                                 BrushType type, bool collectionOnly = false) {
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
      if (!collectionOnly || (brush->visibleInPalette() && brush->hasCollection())) {
        return brush;
      }
    }
  }

  if (const auto *ground = tile.getGround();
      ground && ground->getOwnerBrushId() != InvalidBrushId) {
    if (auto *brush = registry->getBrushById(ground->getOwnerBrushId());
        matchesBrushType(brush, type)) {
      if (!collectionOnly || (brush->visibleInPalette() && brush->hasCollection())) {
        return brush;
      }
    }
  }

  return nullptr;
}

inline DoorType getDoorTypeForItem(const Domain::Item &item, BrushRegistry *registry) {
  if (!registry) {
    return DoorType::Undefined;
  }

  if (item.getOwnerBrushId() != InvalidBrushId) {
    if (const auto *ownerWall =
            dynamic_cast<const WallBrush *>(registry->getBrushById(item.getOwnerBrushId()));
        ownerWall && ownerWall->getType() != BrushType::WallDecoration) {
      if (auto door = ownerWall->findDoorForItem(item.getServerId())) {
        return door->type;
      }
    }
  }

  for (auto *brush : registry->getBrushesForItem(item.getServerId())) {
    auto *wallBrush = dynamic_cast<WallBrush *>(brush);
    if (!wallBrush || wallBrush->getType() == BrushType::WallDecoration) {
      continue;
    }

    if (auto door = wallBrush->findDoorForItem(item.getServerId())) {
      return door->type;
    }
  }

  return DoorType::Undefined;
}

inline DoorType getDoorTypeForTile(const Domain::Tile &tile, BrushRegistry *registry) {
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

inline std::optional<ResolvedBrushSelection> chooseFirst(std::optional<ResolvedBrushSelection> first,
                                                  std::optional<ResolvedBrushSelection> second) {
  return first ? std::move(first) : std::move(second);
}


} // namespace MapEditor::Brushes
