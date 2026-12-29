#include "Brushes/StrokeFootprintRasterizer.h"

#include "Services/Autoborder/AutoborderFootprintOps.h"
#include <algorithm>
#include <cstdlib>

namespace MapEditor::Brushes {

void StrokeFootprintRasterizer::reset() noexcept {
  step_mask_.clear();
  has_wall_ring_cache_ = false;
  wall_ring_local_mask_.clear();
  has_feather_cache_ = false;
  feather_local_mask_.clear();
}

bool StrokeFootprintRasterizer::stampConvexLine(
    std::span<const Services::BrushRowSpan> rowSpans,
    std::span<const Domain::Position> linePositions,
    Domain::ChunkTileMask &targetMask) {
  if (rowSpans.empty() || linePositions.empty()) return false;

  bool any_added = false;
  size_t i = 0u;
  while (i < linePositions.size()) {
    const int32_t cy = linePositions[i].y;
    const int16_t z = linePositions[i].z;
    int32_t min_cx = linePositions[i].x;
    int32_t max_cx = min_cx;
    int32_t prev_cx = min_cx;
    size_t j = i + 1u;

    // Strictly merge consecutive contiguous horizontal steps (same y/z, |dx| <= 1).
    while (j < linePositions.size() && linePositions[j].z == z &&
           linePositions[j].y == cy &&
           std::abs(linePositions[j].x - prev_cx) <= 1) {
      prev_cx = linePositions[j].x;
      min_cx = std::min(min_cx, prev_cx);
      max_cx = std::max(max_cx, prev_cx);
      ++j;
    }

    for (const auto &span : rowSpans) {
      any_added |= targetMask.stampRowSpan(cy + span.dy, min_cx + span.min_dx,
                                           max_cx + span.max_dx, z);
    }
    i = j;
  }
  return any_added;
}

const Domain::ChunkTileMask &
StrokeFootprintRasterizer::getOrBuildWallRingLocalMask(
    const Services::BrushSettingsService &settings) {
  const ShapeKey key{settings.getBrushShape(), settings.getBrushSizeX(),
                     settings.getBrushSizeY(), settings.isExactBrushSize()};
  if (has_wall_ring_cache_ && wall_ring_key_ == key) {
    return wall_ring_local_mask_;
  }

  Domain::ChunkTileMask filled;
  for (const auto &span : settings.getCachedRowSpans(false)) {
    (void)filled.stampRowSpan(span.dy, span.min_dx, span.max_dx, 0);
  }
  Domain::ChunkTileMask interior;
  filled.erode3x3(interior);
  filled.extractFreshMask(interior, wall_ring_local_mask_);
  if (wall_ring_local_mask_.empty()) {
    (void)wall_ring_local_mask_.set(0, 0, 0);
  }
  wall_ring_key_ = key;
  has_wall_ring_cache_ = true;
  return wall_ring_local_mask_;
}

void StrokeFootprintRasterizer::collectFreshLineFootprint(
    const IBrush *brush, const Services::BrushSettingsService *settings,
    std::span<const Domain::Position> linePositions,
    const Domain::ChunkTileMask &paintedMask,
    std::vector<Domain::Position> &outFresh, bool geometricDragActive,
    bool spawnRectActive, bool collapseToSingleTile) {
  outFresh.clear();
  if (linePositions.empty()) return;

  step_mask_.clear();
  const bool singleTileOnly =
      collapseToSingleTile || !brush || !settings || geometricDragActive ||
      spawnRectActive ||
      brush->getTraits().actionFamily == BrushActionFamily::DoorLike ||
      brush->getTraits().actionFamily == BrushActionFamily::PointLike ||
      brush->getTraits().actionFamily == BrushActionFamily::DoodadLike;

  if (singleTileOnly) {
    for (const auto &p : linePositions) {
      (void)step_mask_.set(p);
    }
    step_mask_.extractFresh(paintedMask, outFresh);
    return;
  }

  const auto rowSpans = settings->getCachedRowSpans(false);
  const auto offsets = settings->getCachedOffsets(false);
  if (brush->getTraits().actionFamily == BrushActionFamily::WallLike &&
      brush->getType() == BrushType::Wall && offsets.size() > 1u) {
    const Domain::ChunkTileMask &ringLocal =
        getOrBuildWallRingLocalMask(*settings);
    for (const auto &center : linePositions) {
      (void)step_mask_.stampBitmaskAt(ringLocal, center);
    }
  } else {
    (void)stampConvexLine(rowSpans, linePositions, step_mask_);
  }

  step_mask_.extractFresh(paintedMask, outFresh);
}

const Domain::ChunkTileMask &
StrokeFootprintRasterizer::getOrBuildFeatheredLocalMask(
    const Services::BrushSettingsService &settings, uint32_t featureSeed,
    float strength, int scale) {
  const FeatherKey key{
      .shape = {settings.getBrushShape(), settings.getBrushSizeX(),
                settings.getBrushSizeY(), settings.isExactBrushSize()},
      .feature_seed = featureSeed,
      .strength = strength,
      .scale = scale,
  };
  if (has_feather_cache_ && feather_key_ == key) {
    return feather_local_mask_;
  }

  feather_local_mask_.clear();
  const auto baseLocal =
      settings.getBrushPositions(Domain::Position{0, 0, 0}, false);
  const auto feathered = Services::Autoborder::applyOrganicFeathering(
      baseLocal, featureSeed, strength, scale);
  for (const auto &p : feathered) {
    (void)feather_local_mask_.set(p);
  }
  feather_key_ = key;
  has_feather_cache_ = true;
  return feather_local_mask_;
}

void StrokeFootprintRasterizer::collectFreshFeatheredLine(
    const Services::BrushSettingsService &settings,
    std::span<const Domain::Position> linePositions, uint32_t featureSeed,
    float strength, int scale, const Domain::ChunkTileMask &paintedMask,
    std::vector<Domain::Position> &outFresh) {
  outFresh.clear();
  if (linePositions.empty()) return;

  const Domain::ChunkTileMask &localMask =
      getOrBuildFeatheredLocalMask(settings, featureSeed, strength, scale);
  step_mask_.clear();
  for (const auto &center : linePositions) {
    (void)step_mask_.stampBitmaskAt(localMask, center);
  }
  step_mask_.extractFresh(paintedMask, outFresh);
}

} // namespace MapEditor::Brushes
