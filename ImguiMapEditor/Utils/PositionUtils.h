#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include <algorithm>
#include <cstdint>
#include <span>
#include <unordered_set>
#include <vector>

namespace MapEditor::Utils {

[[nodiscard]] inline std::vector<Domain::Position>
dedupeAndSortPositions(std::vector<Domain::Position> positions) {
  std::unordered_set<Domain::Position> seen;
  seen.reserve(positions.size());
  std::vector<Domain::Position> result;
  result.reserve(positions.size());

  for (const auto &pos : positions) {
    if (seen.insert(pos).second) {
      result.push_back(pos);
    }
  }

  std::sort(result.begin(), result.end());
  return result;
}

[[nodiscard]] inline bool isWithinMapBounds(uint32_t width, uint32_t height,
                                            int64_t x, int64_t y,
                                            int64_t z) noexcept {
  if (x < 0 || y < 0 || z < Config::Map::MIN_FLOOR ||
      z > Config::Map::MAX_FLOOR) {
    return false;
  }
  if (width > 0 && x >= static_cast<int64_t>(width)) {
    return false;
  }
  if (height > 0 && y >= static_cast<int64_t>(height)) {
    return false;
  }
  return true;
}

[[nodiscard]] inline bool
isWithinMapBounds(uint32_t width, uint32_t height,
                  const Domain::Position &pos) noexcept {
  return isWithinMapBounds(width, height, pos.x, pos.y, pos.z);
}

template <typename MapT>
  requires requires(const MapT &m) {
    m.getWidth();
    m.getHeight();
  }
[[nodiscard]] inline bool isWithinMapBounds(const MapT &map, int64_t x,
                                            int64_t y, int64_t z) noexcept {
  return isWithinMapBounds(static_cast<uint32_t>(map.getWidth()),
                           static_cast<uint32_t>(map.getHeight()), x, y, z);
}

template <typename MapT>
  requires requires(const MapT &m) {
    m.getWidth();
    m.getHeight();
  }
[[nodiscard]] inline bool
isWithinMapBounds(const MapT &map, const Domain::Position &pos) noexcept {
  return isWithinMapBounds(map, pos.x, pos.y, pos.z);
}

inline void appendNeighborhoodInBounds(
    uint32_t width, uint32_t height, std::span<const Domain::Position> centers,
    std::vector<Domain::Position> &out) {
  std::unordered_set<Domain::Position> seen(out.begin(), out.end());
  seen.reserve(out.size() + centers.size() * 9);
  for (const auto &center : centers) {
    for (int32_t dy = -1; dy <= 1; ++dy) {
      const int64_t py = static_cast<int64_t>(center.y) + dy;
      for (int32_t dx = -1; dx <= 1; ++dx) {
        const int64_t px = static_cast<int64_t>(center.x) + dx;
        if (!isWithinMapBounds(width, height, px, py, center.z)) {
          continue;
        }
        const Domain::Position pos{static_cast<int32_t>(px),
                                   static_cast<int32_t>(py), center.z};
        if (seen.insert(pos).second) {
          out.push_back(pos);
        }
      }
    }
  }
}

template <typename MapT>
  requires requires(const MapT &m) {
    m.getWidth();
    m.getHeight();
  }
inline void appendNeighborhoodInBounds(
    const MapT &map, std::span<const Domain::Position> centers,
    std::vector<Domain::Position> &out) {
  appendNeighborhoodInBounds(static_cast<uint32_t>(map.getWidth()),
                             static_cast<uint32_t>(map.getHeight()), centers,
                             out);
}

template <typename MapT>
  requires requires(const MapT &m) {
    m.getWidth();
    m.getHeight();
  }
[[nodiscard]] inline std::vector<Domain::Position>
expandNeighborhoodInBounds(const MapT &map,
                           std::span<const Domain::Position> centers) {
  std::vector<Domain::Position> expanded;
  expanded.reserve(centers.size() * 9);
  appendNeighborhoodInBounds(map, centers, expanded);
  std::sort(expanded.begin(), expanded.end());
  return expanded;
}

} // namespace MapEditor::Utils
