#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::Services::MapEditingDetail {

[[nodiscard]] inline Domain::Position offsetPosition(const Domain::Position &pos,
                                                     int32_t dx, int32_t dy,
                                                     int16_t dz) noexcept {
  return Domain::Position{pos.x + dx, pos.y + dy,
                          static_cast<int16_t>(pos.z + dz)};
}

[[nodiscard]] inline bool isReverseDeltaBefore(const Domain::Position &a,
                                               const Domain::Position &b,
                                               int32_t dx, int32_t dy,
                                               int16_t dz) noexcept {
  const int64_t proj_a = static_cast<int64_t>(a.x) * dx +
                         static_cast<int64_t>(a.y) * dy +
                         static_cast<int64_t>(a.z) * dz;
  const int64_t proj_b = static_cast<int64_t>(b.x) * dx +
                         static_cast<int64_t>(b.y) * dy +
                         static_cast<int64_t>(b.z) * dz;
  if (proj_a != proj_b) {
    return proj_a > proj_b;
  }
  return b < a;
}

inline void sortReverseDeltaOrder(std::vector<Domain::Position> &positions,
                                  int32_t dx, int32_t dy, int16_t dz) {
  std::sort(positions.begin(), positions.end());
  positions.erase(std::unique(positions.begin(), positions.end()),
                  positions.end());
  std::sort(positions.begin(), positions.end(),
            [dx, dy, dz](const Domain::Position &a, const Domain::Position &b) {
              return isReverseDeltaBefore(a, b, dx, dy, dz);
            });
}

inline void appendNeighbors(const Domain::ChunkedMap &map,
                            const std::vector<Domain::Position> &centers,
                            std::vector<Domain::Position> &out) {
  std::unordered_set<Domain::Position> unique_positions(out.begin(), out.end());
  for (const auto &center : centers) {
    for (int32_t ny = -1; ny <= 1; ++ny) {
      for (int32_t nx = -1; nx <= 1; ++nx) {
        const int64_t px = static_cast<int64_t>(center.x) + nx;
        const int64_t py = static_cast<int64_t>(center.y) + ny;
        if (px < 0 || py < 0 ||
            (map.getWidth() > 0 && px >= static_cast<int64_t>(map.getWidth())) ||
            (map.getHeight() > 0 &&
             py >= static_cast<int64_t>(map.getHeight()))) {
          continue;
        }
        const Domain::Position p{static_cast<int32_t>(px),
                                 static_cast<int32_t>(py), center.z};
        if (unique_positions.insert(p).second) {
          out.push_back(p);
        }
      }
    }
  }
}

[[nodiscard]] inline std::vector<Domain::Position> collectGroundMoveZoneSources(
    const Domain::ChunkedMap &map,
    const std::vector<Domain::Position> &ground_sources,
    const std::unordered_map<Domain::Position, std::vector<uint32_t>>
        &item_sources) {
  std::vector<Domain::Position> all_sources = ground_sources;
  std::unordered_set<Domain::Position> seen(ground_sources.begin(),
                                            ground_sources.end());
  for (const auto &[from_pos, indices] : item_sources) {
    if (seen.contains(from_pos)) {
      continue;
    }
    const Domain::Tile *tile = map.getTile(from_pos);
    if (!tile || tile->hasGround()) {
      continue;
    }
    const size_t item_count = tile->getItemCount();
    for (uint32_t idx : indices) {
      if (idx >= item_count) {
        continue;
      }
      const Domain::Item *item = tile->getItem(idx);
      const Domain::ItemType *type = item ? item->getType() : nullptr;
      if (type && type->isGround()) {
        seen.insert(from_pos);
        all_sources.push_back(from_pos);
        break;
      }
    }
  }
  return all_sources;
}

} // namespace MapEditor::Services::MapEditingDetail
