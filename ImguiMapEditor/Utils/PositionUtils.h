#pragma once

#include "Core/Config.h"
#include <algorithm>
#include <concepts>
#include <cstdint>
#include <ranges>
#include <unordered_set>
#include <vector>

namespace MapEditor::Utils {

template <typename PosT>
concept Position3DLike = requires(const PosT &p) {
  { p.x } -> std::convertible_to<int64_t>;
  { p.y } -> std::convertible_to<int64_t>;
  { p.z } -> std::convertible_to<int64_t>;
};

template <typename PosT>
[[nodiscard]] inline std::vector<PosT>
dedupeAndSortPositions(std::vector<PosT> positions) {
  std::unordered_set<PosT> seen;
  seen.reserve(positions.size());
  std::vector<PosT> result;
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

template <Position3DLike PosT>
[[nodiscard]] inline bool isWithinMapBounds(uint32_t width, uint32_t height,
                                            const PosT &pos) noexcept {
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

template <typename MapT, Position3DLike PosT>
  requires requires(const MapT &m) {
    m.getWidth();
    m.getHeight();
  }
[[nodiscard]] inline bool isWithinMapBounds(const MapT &map,
                                            const PosT &pos) noexcept {
  return isWithinMapBounds(map, pos.x, pos.y, pos.z);
}

template <std::ranges::input_range RangeT, Position3DLike PosT>
inline void appendNeighborhoodInBounds(uint32_t width, uint32_t height,
                                       const RangeT &centers,
                                       std::vector<PosT> &out) {
  std::unordered_set<PosT> seen(out.begin(), out.end());
  if constexpr (std::ranges::sized_range<RangeT>) {
    seen.reserve(out.size() + std::ranges::size(centers) * 9);
  }
  for (const auto &center : centers) {
    for (int32_t dy = -1; dy <= 1; ++dy) {
      const int64_t py = static_cast<int64_t>(center.y) + dy;
      for (int32_t dx = -1; dx <= 1; ++dx) {
        const int64_t px = static_cast<int64_t>(center.x) + dx;
        if (!isWithinMapBounds(width, height, px, py, center.z)) {
          continue;
        }
        const PosT pos{static_cast<int32_t>(px), static_cast<int32_t>(py),
                       center.z};
        if (seen.insert(pos).second) {
          out.push_back(pos);
        }
      }
    }
  }
}

template <typename MapT, std::ranges::input_range RangeT, Position3DLike PosT>
  requires requires(const MapT &m) {
    m.getWidth();
    m.getHeight();
  }
inline void appendNeighborhoodInBounds(const MapT &map, const RangeT &centers,
                                       std::vector<PosT> &out) {
  appendNeighborhoodInBounds(static_cast<uint32_t>(map.getWidth()),
                             static_cast<uint32_t>(map.getHeight()), centers,
                             out);
}

template <typename MapT, std::ranges::input_range RangeT>
  requires requires(const MapT &m) {
    m.getWidth();
    m.getHeight();
  } && Position3DLike<std::ranges::range_value_t<RangeT>>
[[nodiscard]] inline std::vector<std::ranges::range_value_t<RangeT>>
expandNeighborhoodInBounds(const MapT &map, const RangeT &centers) {
  using PosT = std::ranges::range_value_t<RangeT>;
  std::vector<PosT> expanded;
  if constexpr (std::ranges::sized_range<RangeT>) {
    expanded.reserve(std::ranges::size(centers) * 9);
  }
  appendNeighborhoodInBounds(map, centers, expanded);
  std::sort(expanded.begin(), expanded.end());
  return expanded;
}

} // namespace MapEditor::Utils
