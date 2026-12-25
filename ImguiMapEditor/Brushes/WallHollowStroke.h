#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
namespace Preview {
class PreviewService;
}
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

/**
 * Pure 8-neighbor outer boundary extraction for a set of tiles on one floor.
 * A tile P in the filled union belongs to the boundary iff at least one of its
 * 8 neighbors (cardinal or diagonal) is outside the union.
 */
[[nodiscard]] std::vector<Domain::Position>
computeOuterBoundary8(std::span<const Domain::Position> filledPositions);

/**
 * Compute 8-neighbor outer boundary for a center position and brush offsets.
 */
[[nodiscard]] std::vector<Domain::Position> computeOuterBoundary8FromOffsets(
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

struct WallHollowBoundaryDiff {
  std::vector<Domain::Position> removed;
  std::vector<Domain::Position> added;
};

[[nodiscard]] WallHollowBoundaryDiff
diffWallHollowBoundary(const WallHollowPosSet &activeBoundary,
                       std::span<const Domain::Position> newBoundary);

/**
 * Owns multi-tile hollow-union wall drag stroke state, dynamically carving
 * interior walls as the drag footprint expands.
 */
class WallHollowUnionStroke {
public:
  struct Context {
    Domain::ChunkedMap *map = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    const Services::BrushSettingsService *settings = nullptr;
    const Services::Preview::PreviewService *previewService = nullptr;
    const IBrush *activeBrush = nullptr;
    uint32_t strokeModifiers = 0;
    DrawContext drawContext{};
    std::function<void(const std::vector<Domain::Position> &)> onTilesMutated;
  };

  void reset() noexcept;

  bool continueStroke(const Context &ctx,
                      std::span<const Domain::Position> linePositions,
                      std::vector<Domain::Position> &outPlacedBoundary);

private:
  WallHollowPosSet filledUnion_;
  WallHollowPosSet activeBoundary_;
  WallHollowPosSet placedBoundary_;
  std::unordered_map<Domain::Position, std::unique_ptr<Domain::Tile>,
                     WallHollowPositionHash>
      preStrokeTiles_;
};

} // namespace MapEditor::Brushes
