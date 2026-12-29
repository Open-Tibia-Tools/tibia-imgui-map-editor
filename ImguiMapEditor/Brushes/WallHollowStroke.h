#pragma once

#include "Brushes/Core/IBrush.h"
#include "Core/FlatHashMap.h"
#include "Domain/Position.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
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
 * Pure 8-neighbor outer boundary extraction for a set of tiles on one or more
 * floors (`filled \ erode3x3(filled)` via Domain::ChunkTileMask).
 */
[[nodiscard]] std::vector<Domain::Position>
computeOuterBoundary8(std::span<const Domain::Position> filledPositions);

/**
 * Compute 8-neighbor outer boundary for a center position and brush offsets.
 */
[[nodiscard]] std::vector<Domain::Position> computeOuterBoundary8FromOffsets(
    const Domain::Position &center,
    std::span<const std::pair<int, int>> offsets);

struct WallHollowBoundaryDiff {
  std::vector<Domain::Position> removed;
  std::vector<Domain::Position> added;
};

[[nodiscard]] WallHollowBoundaryDiff
diffWallHollowBoundary(const Domain::ChunkTileMask &activeBoundary,
                       const Domain::ChunkTileMask &newBoundary);

/**
 * Owns multi-tile hollow-union wall drag stroke state, dynamically carving
 * interior walls as the drag footprint expands using Domain::ChunkTileMask.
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
    std::function<void(const std::vector<Domain::Position> &)> onTilesReverted;
  };

  void reset() noexcept;

  bool continueStroke(const Context &ctx,
                      std::span<const Domain::Position> linePositions,
                      std::vector<Domain::Position> &outPlacedBoundary);

private:
  Domain::ChunkTileMask filledUnion_;
  Domain::ChunkTileMask activeBoundary_;
  Domain::ChunkTileMask placedBoundary_;
  Domain::ChunkTileMask interiorScratch_;
  Domain::ChunkTileMask newBoundaryScratch_;
  Core::FlatHashMap<uint64_t, std::unique_ptr<Domain::Tile>> preStrokeTiles_;
};

} // namespace MapEditor::Brushes
