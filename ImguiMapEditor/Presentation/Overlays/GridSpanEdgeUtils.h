#pragma once

#include "Domain/Position.h"
#include "Presentation/Overlays/OuterAreaPerimeterRenderer.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include <array>
#include <cstdint>
#include <vector>

namespace MapEditor::Presentation {

// Cardinal tile-grid neighbor offsets and local unit edge endpoints:
// {dx, dy, edge_x0, edge_y0, edge_x1, edge_y1} for N, E, S, W.
inline constexpr std::array<std::array<int32_t, 6>, 4> kCardinalEdgeDirs = {{
    {0, -1, 0, 0, 1, 0},
    {1, 0, 1, 0, 1, 1},
    {0, 1, 0, 1, 1, 1},
    {-1, 0, 0, 0, 0, 1},
}};

/**
 * Coalesces sorted horizontal spans into merged contiguous runs whenever
 * `same_row(out.back(), cell)` holds and `cell.x0` touches or overlaps
 * `out.back().x1`.
 */
template <typename Span, typename SameRow>
void coalesceHorizontalSpans(const std::vector<Span> &sorted,
                             std::vector<Span> &out, SameRow &&same_row) {
  out.clear();
  for (const auto &cell : sorted) {
    if (!out.empty() && same_row(out.back(), cell)) {
      if (cell.x0 == out.back().x1) {
        continue;
      }
      if (cell.x0 <= out.back().x1 + 1) {
        if (cell.x1 > out.back().x1) {
          out.back().x1 = cell.x1;
        }
        continue;
      }
    }
    out.push_back(cell);
  }
}

/**
 * Appends [x0, x1] on (z, y) into `spans`, extending the trailing run in-place
 * when contiguous or overlapping.
 */
void appendMergedAreaSpan(std::vector<AreaTileSpan> &spans, int16_t z,
                          int32_t y, int32_t x0, int32_t x1);

/**
 * Sorts (z descending, y ascending, x0 ascending) and coalesces overlapping or
 * adjacent AreaTileSpan runs in-place.
 */
void mergeAreaTileSpans(std::vector<AreaTileSpan> &spans);

/**
 * Sorts `positions` (z descending, y ascending, x ascending) and builds merged
 * horizontal AreaTileSpan runs in `out_spans`.
 */
void buildCoalescedAreaSpans(std::vector<Domain::Position> &positions,
                             std::vector<AreaTileSpan> &out_spans);

/**
 * Sorts and merges collinear PreviewEdgeSegment edges with matching floor,
 * zone color, and validity flags.
 */
void mergeCollinearEdges(std::vector<PreviewEdgeSegment> &edges);

/**
 * Sorts and merges collinear OutsetPerimeterSegment edges sharing the same
 * outward normal on a single floor.
 */
void mergeCollinearOutsetSegments(std::vector<OutsetPerimeterSegment> &edges);

} // namespace MapEditor::Presentation
