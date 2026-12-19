#pragma once

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MinimapColorTable.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace MapEditor::Services {

// OTClient / RME Redux OTMM tile flag constants.
inline constexpr uint8_t OTMM_TILE_WAS_SEEN = 1;
inline constexpr uint8_t OTMM_TILE_NOT_PATHABLE = 2;
inline constexpr uint8_t OTMM_TILE_NOT_WALKABLE = 4;
inline constexpr uint8_t OTMM_DEFAULT_TILE_SPEED = 10;

inline const Domain::ItemType *
resolveItemTypeForMinimap(const Domain::Item *item,
                          const ClientDataService *client_data) {
  if (!item) {
    return nullptr;
  }
  const Domain::ItemType *type = item->getType();
  if (!type && client_data) {
    type = client_data->getItemTypeByServerId(item->getServerId());
  }
  return type;
}

/**
 * Resolve a tile's minimap palette index (1..215) or 0 if invisible.
 * Topmost visible item wins over ground; values >= 216 are rejected to avoid
 * uint16 -> uint8 wraparound bugs.
 */
[[nodiscard]] inline uint8_t
resolveTileMinimapColor(const Domain::Tile &tile,
                        const ClientDataService *client_data) {
  const auto &items = tile.getItems();
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    const Domain::ItemType *type =
        resolveItemTypeForMinimap(it->get(), client_data);
    if (type && Domain::MinimapColorTable::isVisibleIndex(type->minimap_color)) {
      return static_cast<uint8_t>(type->minimap_color);
    }
  }

  const Domain::ItemType *ground_type =
      resolveItemTypeForMinimap(tile.getGround(), client_data);
  if (ground_type &&
      Domain::MinimapColorTable::isVisibleIndex(ground_type->minimap_color)) {
    return static_cast<uint8_t>(ground_type->minimap_color);
  }

  return 0;
}

/**
 * Resolve OTMM tile speed matching RME Redux:
 * ceil(ground.speed / 10.0), clamped to [0, 255]; defaults to 10.
 */
[[nodiscard]] inline uint8_t
resolveTileOtmmSpeed(const Domain::Tile &tile,
                     const ClientDataService *client_data) {
  const Domain::ItemType *ground_type =
      resolveItemTypeForMinimap(tile.getGround(), client_data);
  if (!ground_type) {
    return OTMM_DEFAULT_TILE_SPEED;
  }
  const int speed =
      static_cast<int>(std::ceil(static_cast<double>(ground_type->speed) / 10.0));
  return static_cast<uint8_t>(std::clamp(speed, 0, 255));
}

/**
 * Resolve OTMM tile flags matching OTClient / RME Redux:
 * - MinimapTileWasSeen (1): always set for exported tiles
 * - MinimapTileNotPathable (2): any item blocks pathfinder
 * - MinimapTileNotWalkable (4): missing ground or ground/item is unpassable
 */
[[nodiscard]] inline uint8_t
resolveTileOtmmFlags(const Domain::Tile &tile,
                     const ClientDataService *client_data) {
  uint8_t flags = OTMM_TILE_WAS_SEEN;
  const Domain::Item *ground = tile.getGround();
  if (!ground) {
    flags |= OTMM_TILE_NOT_WALKABLE;
  } else if (const auto *gt = resolveItemTypeForMinimap(ground, client_data)) {
    if (gt->hasFlag(Domain::ItemFlag::Unpassable)) {
      flags |= OTMM_TILE_NOT_WALKABLE;
    }
    if (gt->hasFlag(Domain::ItemFlag::BlockPathfinder)) {
      flags |= OTMM_TILE_NOT_PATHABLE;
    }
  }

  for (const auto &item : tile.getItems()) {
    if (const auto *it = resolveItemTypeForMinimap(item.get(), client_data)) {
      if (it->hasFlag(Domain::ItemFlag::Unpassable)) {
        flags |= OTMM_TILE_NOT_WALKABLE;
      }
      if (it->hasFlag(Domain::ItemFlag::BlockPathfinder)) {
        flags |= OTMM_TILE_NOT_PATHABLE;
      }
    }
  }
  return flags;
}

} // namespace MapEditor::Services
