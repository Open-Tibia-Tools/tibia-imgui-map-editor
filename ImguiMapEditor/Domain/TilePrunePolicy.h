#pragma once

#include "ChunkedMap.h"
#include "Tile.h"
#include "Zones/IZoneStore.h"

namespace MapEditor::Domain {

/**
 * Check whether map-level metadata (zones, waypoints, town temples) references
 * a coordinate, independently of tile-local fields.
 */
[[nodiscard]] inline bool hasMapMetadataAt(const ChunkedMap &map,
                                           const Position &pos) noexcept {
  if (const IZoneStore *zoneStore = map.getZoneStore();
      zoneStore && zoneStore->hasDataAt(pos)) {
    return true;
  }
  if (map.getWaypointAt(pos) != nullptr) {
    return true;
  }
  for (const auto &town : map.getTowns()) {
    if (town.temple_position == pos) {
      return true;
    }
  }
  return false;
}

/**
 * Single source of truth for deciding whether an empty tile shell can be safely
 * removed from ChunkedMap without dropping map-level metadata (IZoneStore data,
 * loaded waypoints, town temples) or tile-local metadata (house exits, optional
 * borders, brush ownership, flags, spawns, creatures, opaque OTBM payloads).
 */
[[nodiscard]] inline bool canPruneEmptyTile(const ChunkedMap &map,
                                            const Tile &tile) noexcept {
  if (tile.hasSerializableContent() || tile.hasOptionalBorder() ||
      tile.isHouseExit() ||
      tile.getWaypointBrushId() != Brushes::InvalidBrushId) {
    return false;
  }
  return !hasMapMetadataAt(map, tile.getPosition());
}

} // namespace MapEditor::Domain
