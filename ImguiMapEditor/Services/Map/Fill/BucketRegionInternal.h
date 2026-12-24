#pragma once

#include "Domain/Position.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include <cstdint>

namespace MapEditor::Services::Map::Fill::BucketInternal {

using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Bounds = Domain::ViewportTileBounds;

inline constexpr uint32_t kGroundAccent = 0xFF4AE8D8u;
inline constexpr uint32_t kSwapAccent = 0xFFFFC857u;
inline constexpr uint32_t kEraseAccent = 0xFFFF6E6Eu;
inline constexpr uint32_t kInfoAccent = 0xFFFFC864u;
inline constexpr uint32_t kWallAccent = 0xFF55D4FFu;
inline constexpr uint32_t kSurfaceAccent = 0xFF7AD4FFu;
inline constexpr uint32_t kDoodadAccent = 0xFF9BE66Eu;

[[nodiscard]] inline bool inBounds(const Bounds &b, int32_t x,
                                   int32_t y) noexcept {
  return x >= b.min_x && x <= b.max_x && y >= b.min_y && y <= b.max_y;
}

[[nodiscard]] inline bool isValidBounds(const Bounds &b) noexcept {
  return b.min_x <= b.max_x && b.min_y <= b.max_y;
}

[[nodiscard]] bool roomPredicateMatches(const Domain::ChunkedMap &map,
                                        const Domain::Tile &t,
                                        const Domain::Position &p,
                                        const Brushes::IBrush &brush,
                                        bool eraseMode);

void collectSelectionMaskedRegion(const BucketRegionInput &in,
                                  const Bounds &bounds,
                                  BucketRegionResult &out);

void collectNonGroundRegion(const BucketRegionInput &in, const Bounds &bounds,
                            BucketRegionResult &out);

} // namespace MapEditor::Services::Map::Fill::BucketInternal
