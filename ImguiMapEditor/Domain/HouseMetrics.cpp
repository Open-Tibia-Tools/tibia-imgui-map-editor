#include "Domain/HouseMetrics.h"

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include <algorithm>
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
  if (!tile || tile->isEmpty()) {
    return true;
  }
  if (const auto *ground = tile->getGround()) {
    if (const auto *type = ground->getType(); type && type->isBlocking()) {
      return true;
    }
  }
  for (const auto &item : tile->getItems()) {
    if (item) {
      if (const auto *type = item->getType(); type && type->isBlocking()) {
        return true;
      }
    }
  }
  return false;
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

} // namespace MapEditor::Domain
