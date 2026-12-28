#pragma once

#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor {

namespace Domain {
class ICoordinateTransformer;
} // namespace Domain

namespace Rendering {
class ISelectionDataProvider;
} // namespace Rendering

namespace Presentation {

/**
 * Single collinear-merged boundary edge on a tile grid with outward normal and
 * O(1) corner-join extension flags for gap-free, spike-free screen-space outset.
 *
 * Segments are always stored in coordinate-increasing order (x0 <= x1, y0 <= y1).
 * (nx, ny) is the unit outward normal in tile coordinates:
 *   Top: (0, -1), Bottom: (0, +1), Left: (-1, 0), Right: (+1, 0).
 * start_ext / end_ext in {-1, 0, +1}:
 *   +1 = convex outer corner (extend outward by +outset)
 *   -1 = concave inner corner / hole corner (trim inward by -outset)
 *    0 = checkerboard diagonal touch or clipped chunk window boundary
 */
struct OutsetPerimeterSegment {
  int16_t z = 7;
  int32_t x0 = 0;
  int32_t y0 = 0;
  int32_t x1 = 0;
  int32_t y1 = 0;
  int8_t nx = 0;
  int8_t ny = 0;
  int8_t start_ext = 0;
  int8_t end_ext = 0;
};

/**
 * Merged horizontal run of selected area tiles [x0, x1] (inclusive) on row (z, y)
 * for O(spans) Tier-3 LOD translucent region wash rendering.
 */
struct AreaTileSpan {
  int16_t z = 7;
  int32_t y = 0;
  int32_t x0 = 0;
  int32_t x1 = 0;
};

/**
 * Visual style parameters for drawing outset area perimeters.
 * Pure POD; zero dependency on HighlightStyleResolver.h.
 */
struct OuterPerimeterDrawStyle {
  ImU32 core_color = 0;
  ImU32 halo_color = 0;
  float core_width_px = 1.3f;
  float halo_width_px = 2.5f;
  float outset_px = 2.0f;
  float non_active_floor_alpha = 0.55f;
};

/**
 * Hoisted zero-allocation cache for committed area-selection outer perimeters
 * and Tier-3 LOD tile spans across visible floors.
 */
struct SelectionPerimeterCache {
  static constexpr size_t kSmallSelectionTileThreshold = 16384u;
  static constexpr int32_t kHugeWindowHysteresisChunks = 1;

  bool valid = false;
  bool is_windowed = false;
  uint64_t selection_revision = 0;
  size_t unique_tile_count = 0;
  int16_t active_floor = 7;
  bool show_all_floors = true;
  Core::FloorVisibilityMode vis_mode =
      Core::FloorVisibilityMode::ClientVisible;

  // Cached padded chunk window when is_windowed == true (inclusive chunk coords)
  int32_t cached_min_cx = 0;
  int32_t cached_min_cy = 0;
  int32_t cached_max_cx = -1;
  int32_t cached_max_cy = -1;

  // Output buffers (sorted back-to-front by floor z descending)
  std::vector<OutsetPerimeterSegment> segments;
  std::vector<AreaTileSpan> tile_spans;

  // Hoisted scratch buffers (reused across rebuilds; zero steady-state allocs)
  std::vector<std::pair<int32_t, int32_t>> scratch_floor_coords;
  std::vector<OutsetPerimeterSegment> scratch_floor_segments;

  void clear() noexcept {
    valid = false;
    is_windowed = false;
    selection_revision = 0;
    unique_tile_count = 0;
    cached_min_cx = 0;
    cached_min_cy = 0;
    cached_max_cx = -1;
    cached_max_cy = -1;
    segments.clear();
    tile_spans.clear();
    scratch_floor_coords.clear();
    scratch_floor_segments.clear();
  }
};

/**
 * Updates `cache` with collinear-merged, corner-joined outer perimeter segments
 * and merged horizontal tile spans for all visible selected area tiles.
 * Performs zero rebuild work on cache hit (steady pan/zoom/pulse frames).
 */
void updateSelectionPerimeterCache(
    SelectionPerimeterCache &cache,
    const Rendering::ISelectionDataProvider &sel, int16_t active_floor,
    bool show_all_floors, Core::FloorVisibilityMode vis_mode,
    const Domain::ICoordinateTransformer &camera);

/**
 * Extracts collinear-merged, corner-joined outset perimeter segments for an
 * arbitrary tile set (e.g., Paste/Drag/Zone/Eraser preview footprints).
 * Output is ordered back-to-front by floor z descending.
 */
void extractTileSetOutsetPerimeter(
    std::span<const Domain::Position> tiles,
    std::vector<OutsetPerimeterSegment> &out,
    std::vector<Domain::Position> &scratch_sorted,
    std::vector<OutsetPerimeterSegment> *scratch_floor_edges = nullptr);

void extractTileSetOutsetPerimeter(std::span<const Domain::Position> tiles,
                                   std::vector<OutsetPerimeterSegment> &out);

/**
 * Draws outset perimeter segments per floor back-to-front with exact camera
 * Z-parallax, viewport clipping, and halo-under-core pass separation.
 */
void drawOutsetPerimeterSegments(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    std::span<const OutsetPerimeterSegment> segments, int16_t active_floor,
    const OuterPerimeterDrawStyle &style);

/**
 * Draws merged horizontal area tile spans (used by Tier-3 huge/far-zoom LOD
 * translucent wash) per floor back-to-front with exact camera Z-parallax.
 */
void drawAreaTileSpans(ImDrawList *draw_list,
                       const Domain::ICoordinateTransformer &camera,
                       std::span<const AreaTileSpan> spans,
                       int16_t active_floor, ImU32 wash_color,
                       float non_active_floor_alpha = 0.55f);

} // namespace Presentation
} // namespace MapEditor
