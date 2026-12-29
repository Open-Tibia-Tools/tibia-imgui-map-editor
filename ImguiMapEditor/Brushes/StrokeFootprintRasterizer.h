#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Services/BrushSettingsService.h"
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Brushes {

struct LineFootprintOptions {
  bool geometricDragActive = false;
  bool spawnRectActive = false;
  bool collapseToSingleTile = false;
};

/**
 * Sweeps convex (Square/Circle), hollow-wall, and cached organic-feathered
 * brush footprints across Bresenham drag lines using Domain::ChunkTileMask
 * bitwise operations in O(newly-touched tiles).
 */
class StrokeFootprintRasterizer {
public:
  void reset() noexcept;

  /**
   * Stamps a convex brush footprint (represented by contiguous row spans)
   * along `linePositions` into `targetMask`, merging consecutive horizontal
   * Bresenham runs (same z, same y, |dx| <= 1) into single stampRowSpan calls.
   * Returns true if any new tile bit was added to `targetMask`.
   */
  static bool stampConvexLine(std::span<const Services::BrushRowSpan> rowSpans,
                              std::span<const Domain::Position> linePositions,
                              Domain::ChunkTileMask &targetMask);

  /**
   * Sweeps the active brush's footprint along `linePositions`, subtracts
   * `paintedMask`, and populates `outFresh` strictly with newly-touched tiles.
   */
  void collectFreshLineFootprint(
      const IBrush *brush, const Services::BrushSettingsService *settings,
      std::span<const Domain::Position> linePositions,
      const Domain::ChunkTileMask &paintedMask,
      std::vector<Domain::Position> &outFresh,
      const LineFootprintOptions &opts = {});

  /**
   * Returns (and caches per shape/size/seed/strength/scale) the cursor-relative
   * organic feathering local ChunkTileMask so multi-step drags run
   * applyOrganicFeathering() once instead of per Bresenham center.
   */
  [[nodiscard]] const Domain::ChunkTileMask &getOrBuildFeatheredLocalMask(
      const Services::BrushSettingsService &settings, uint32_t featureSeed,
      float strength, int scale);

  /**
   * Sweeps the cached cursor-relative feathered mask along `linePositions`,
   * subtracts `paintedMask`, and writes fresh positions into `outFresh`.
   */
  void collectFreshFeatheredLine(
      const Services::BrushSettingsService &settings,
      std::span<const Domain::Position> linePositions, uint32_t featureSeed,
      float strength, int scale, const Domain::ChunkTileMask &paintedMask,
      std::vector<Domain::Position> &outFresh);

private:
  struct ShapeKey {
    Services::BrushShape shape = Services::BrushShape::Square;
    int size_x = 0;
    int size_y = 0;
    bool exact = true;

    [[nodiscard]] bool operator==(const ShapeKey &) const noexcept = default;
  };

  struct FeatherKey {
    ShapeKey shape{};
    uint32_t feature_seed = 0;
    float strength = 0.0f;
    int scale = 0;

    [[nodiscard]] bool operator==(const FeatherKey &) const noexcept = default;
  };

  [[nodiscard]] const Domain::ChunkTileMask &
  getOrBuildWallRingLocalMask(const Services::BrushSettingsService &settings);

  Domain::ChunkTileMask step_mask_;

  bool has_wall_ring_cache_ = false;
  ShapeKey wall_ring_key_{};
  Domain::ChunkTileMask wall_ring_local_mask_;

  bool has_feather_cache_ = false;
  FeatherKey feather_key_{};
  Domain::ChunkTileMask feather_local_mask_;
};

} // namespace MapEditor::Brushes
