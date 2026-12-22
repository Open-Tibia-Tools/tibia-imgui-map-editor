#include "Domain/HouseMetrics.h"

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <array>
#include <limits>
#include <vector>

namespace MapEditor::Domain {
namespace {

bool posLess(const Position &a, const Position &b) noexcept {
  if (a.z != b.z) return a.z < b.z;
  if (a.y != b.y) return a.y < b.y;
  return a.x < b.x;
}

} // namespace

bool isHouseTileBlocking(const Tile *tile) noexcept {
  return !tile || tile->isEmpty() || tile->isBlocking();
}

size_t computeHouseWalkableSize(
    const ChunkedMap &map, const House &house,
    const std::unordered_map<uint32_t, size_t> *fallback_sizes) {
  if (house.tiles.empty()) {
    if (!fallback_sizes) {
      return 0;
    }
    auto it = fallback_sizes->find(house.id);
    return (it != fallback_sizes->end()) ? it->second : 0;
  }

  std::vector<Position> unique_tiles = house.tiles;
  std::sort(unique_tiles.begin(), unique_tiles.end(), posLess);
  unique_tiles.erase(std::unique(unique_tiles.begin(), unique_tiles.end()),
                     unique_tiles.end());

  size_t count = 0;
  for (const auto &pos : unique_tiles) {
    const Tile *tile = map.getTile(pos);
    if (tile && tile->getHouseId() == house.id && !isHouseTileBlocking(tile)) {
      ++count;
    }
  }
  return count;
}

std::unordered_map<uint32_t, size_t>
computeFallbackHouseWalkableSizes(const ChunkedMap &map) {
  std::unordered_map<uint32_t, size_t> fallback_sizes;
  map.forEachTile([&fallback_sizes](const Tile *tile) {
    if (tile && tile->getHouseId() != 0 && !isHouseTileBlocking(tile)) {
      fallback_sizes[tile->getHouseId()]++;
    }
  });
  return fallback_sizes;
}

uint8_t findEmptyHouseDoorId(const ChunkedMap &map, const House &house) {
  std::array<bool, 256> used{};
  used[0] = true;
  for (const Position &pos : house.tiles) {
    const Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    for (const auto &item : tile->getItems()) {
      if (!item) {
        continue;
      }
      const uint32_t did = item->getDoorId();
      if (did > 0 && did < used.size()) {
        used[did] = true;
      }
    }
  }
  for (size_t id = 1; id < used.size(); ++id) {
    if (!used[id]) {
      return static_cast<uint8_t>(id);
    }
  }
  return 255;
}

HouseFloorSummary computeHouseFloorSummary(const ChunkedMap &map,
                                           const House &house, int16_t floor) {
  HouseFloorSummary summary;
  std::vector<Position> floor_tiles;
  for (const Position &pos : house.tiles) {
    if (pos.z != floor) {
      continue;
    }
    const Tile *tile = map.getTile(pos);
    if (tile && tile->getHouseId() == house.id) {
      floor_tiles.push_back(pos);
    }
  }
  if (floor_tiles.empty()) {
    return summary;
  }

  std::sort(floor_tiles.begin(), floor_tiles.end(), posLess);
  floor_tiles.erase(std::unique(floor_tiles.begin(), floor_tiles.end()),
                    floor_tiles.end());

  double sum_x = 0.0;
  double sum_y = 0.0;
  int32_t min_x = std::numeric_limits<int32_t>::max();
  int32_t max_x = std::numeric_limits<int32_t>::min();
  int32_t min_y = std::numeric_limits<int32_t>::max();
  int32_t max_y = std::numeric_limits<int32_t>::min();

  for (const Position &pos : floor_tiles) {
    min_x = std::min(min_x, pos.x);
    max_x = std::max(max_x, pos.x);
    min_y = std::min(min_y, pos.y);
    max_y = std::max(max_y, pos.y);
    sum_x += static_cast<double>(pos.x);
    sum_y += static_cast<double>(pos.y);
  }

  summary.tile_count = static_cast<uint32_t>(floor_tiles.size());
  summary.min_x = min_x;
  summary.max_x = max_x;
  summary.min_y = min_y;
  summary.max_y = max_y;

  const double avg_x = sum_x / static_cast<double>(summary.tile_count);
  const double avg_y = sum_y / static_cast<double>(summary.tile_count);
  double min_dist_sq = std::numeric_limits<double>::infinity();
  for (const Position &pos : floor_tiles) {
    const double dx = static_cast<double>(pos.x) - avg_x;
    const double dy = static_cast<double>(pos.y) - avg_y;
    const double dist_sq = dx * dx + dy * dy;
    if (dist_sq < min_dist_sq) {
      min_dist_sq = dist_sq;
      summary.anchor = pos;
    }
  }
  return summary;
}

} // namespace MapEditor::Domain
