#pragma once

#include "Domain/Position.h"
#include <cstdint>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

/**
 * Pure 8-neighbor outer boundary extraction for a set of tiles on one floor.
 * A tile P in the filled union belongs to the boundary iff at least one of its
 * 8 neighbors (cardinal or diagonal) is outside the union.
 * This keeps concave notches airtight when dragging multi-tile wall rooms.
 */
[[nodiscard]] std::vector<Domain::Position>
computeOuterBoundary8(std::span<const Domain::Position> filledPositions);

/**
 * Compute 8-neighbor outer boundary for a center position and brush offsets.
 */
[[nodiscard]] std::vector<Domain::Position>
computeOuterBoundary8FromOffsets(
    const Domain::Position &center,
    std::span<const std::pair<int, int>> offsets);

struct WallHollowPositionHash {
  size_t operator()(const Domain::Position &p) const noexcept {
    const uint64_t x = static_cast<uint64_t>(p.x) & 0xFFFFFu;
    const uint64_t y = static_cast<uint64_t>(p.y) & 0xFFFFFu;
    const uint64_t z = static_cast<uint64_t>(p.z) & 0xFFFFu;
    return std::hash<uint64_t>{}(x | (y << 20) | (z << 40));
  }
};

using WallHollowPosSet =
    std::unordered_set<Domain::Position, WallHollowPositionHash>;

/**
 * Diffs a previously active boundary against a newly computed boundary.
 */
struct WallHollowBoundaryDiff {
  std::vector<Domain::Position> removed;
  std::vector<Domain::Position> added;
};

[[nodiscard]] WallHollowBoundaryDiff
diffWallHollowBoundary(const WallHollowPosSet &activeBoundary,
                       std::span<const Domain::Position> newBoundary);

} // namespace MapEditor::Brushes
