#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace MapEditor::Domain {

class Tile;

struct HouseFloorSummary {
  Position anchor;
  uint32_t tile_count = 0;
  int32_t min_x = 0;
  int32_t max_x = 0;
  int32_t min_y = 0;
  int32_t max_y = 0;
};

[[nodiscard]] bool isHouseTileBlocking(const Tile *tile) noexcept;

[[nodiscard]] size_t computeHouseWalkableSize(
    const ChunkedMap &map, const House &house,
    const std::unordered_map<uint32_t, size_t> *fallback_sizes = nullptr);

[[nodiscard]] std::unordered_map<uint32_t, size_t>
computeFallbackHouseWalkableSizes(const ChunkedMap &map);

[[nodiscard]] uint8_t findEmptyHouseDoorId(const ChunkedMap &map,
                                           const House &house);

[[nodiscard]] HouseFloorSummary
computeHouseFloorSummary(const ChunkedMap &map, const House &house,
                         int16_t floor);

} // namespace MapEditor::Domain
