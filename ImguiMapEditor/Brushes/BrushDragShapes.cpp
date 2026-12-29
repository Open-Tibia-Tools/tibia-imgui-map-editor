#include "BrushDragShapes.h"

#include "Brushes/WallHollowStroke.h"
#include "Core/Config.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace MapEditor::Brushes {

namespace {

constexpr int32_t kMaxGeometricDragSpan = 256;

Domain::Position clampDragEnd(const Domain::Position &start,
                              const Domain::Position &end) {
  return {
      std::clamp(end.x, start.x - kMaxGeometricDragSpan,
                 start.x + kMaxGeometricDragSpan),
      std::clamp(end.y, start.y - kMaxGeometricDragSpan,
                 start.y + kMaxGeometricDragSpan),
      start.z,
  };
}

} // namespace

bool supportsGeometricDrag(const IBrush *brush) noexcept {
  return brush != nullptr && brush->getTraits().supportsGeometricDrag;
}

DragShapeTiles computeGeometricDragTiles(const IBrush &brush,
                                         Services::BrushShape shape,
                                         Domain::Position start,
                                         Domain::Position end) {
  DragShapeTiles result;
  end = clampDragEnd(start, end);
  const int16_t z = start.z;

  if (brush.getType() == BrushType::Wall) {
    const int32_t minX = std::min(start.x, end.x);
    const int32_t maxX = std::max(start.x, end.x);
    const int32_t minY = std::min(start.y, end.y);
    const int32_t maxY = std::max(start.y, end.y);
    for (int32_t y = minY - 1; y <= maxY + 1; ++y) {
      for (int32_t x = minX - 1; x <= maxX + 1; ++x) {
        if (((x == minX || x == maxX) || (y == minY || y == maxY)) &&
            (x >= minX && x <= maxX) && (y >= minY && y <= maxY)) {
          result.drawTiles.emplace_back(x, y, z);
        }
      }
    }
    return result;
  }

  if (shape == Services::BrushShape::Square) {
    const int32_t minX = std::min(start.x, end.x);
    const int32_t maxX = std::max(start.x, end.x);
    const int32_t minY = std::min(start.y, end.y);
    const int32_t maxY = std::max(start.y, end.y);
    for (int32_t x = minX; x <= maxX; ++x) {
      for (int32_t y = minY; y <= maxY; ++y) {
        result.drawTiles.emplace_back(x, y, z);
      }
    }
    return result;
  }

  // Exact Redux square-anchored filled circle formula (drawing_controller.cpp:351-393).
  const int32_t width =
      std::max(std::abs(end.y - start.y), std::abs(end.x - start.x));
  const int32_t startX = (end.x < start.x) ? (start.x - width) : start.x;
  const int32_t endX = startX + width;
  const int32_t startY = (end.y < start.y) ? (start.y - width) : start.y;
  const int32_t endY = startY + width;
  const int32_t centerX = startX + (endX - startX) / 2;
  const int32_t centerY = startY + (endY - startY) / 2;
  const float radii = static_cast<float>(width) / 2.0f + 0.005f;

  for (int32_t y = startY; y <= endY; ++y) {
    const float dy = static_cast<float>(centerY - y);
    for (int32_t x = startX; x <= endX; ++x) {
      const float dx = static_cast<float>(centerX - x);
      if (std::hypot(dx, dy) < radii) {
        result.drawTiles.emplace_back(x, y, z);
      }
    }
  }
  return result;
}

GeometricDragMetrics
computeGeometricDragMetrics(const IBrush &brush, Services::BrushShape shape,
                            Domain::Position start, Domain::Position end) {
  const Domain::Position clampedEnd = clampDragEnd(start, end);
  GeometricDragMetrics metrics;
  metrics.start = start;
  metrics.end = clampedEnd;
  metrics.width = std::abs(clampedEnd.x - start.x) + 1;
  metrics.height = std::abs(clampedEnd.y - start.y) + 1;
  if (shape == Services::BrushShape::Circle &&
      brush.getType() != BrushType::Wall) {
    const int32_t diameter = std::max(metrics.width, metrics.height);
    metrics.width = diameter;
    metrics.height = diameter;
  }
  metrics.tileCount =
      computeGeometricDragTiles(brush, shape, start, clampedEnd).drawTiles.size();
  return metrics;
}

std::pair<Domain::Position, int>
computeSpawnDragRect(const Domain::Position &start,
                     const Domain::Position &current,
                     const Services::BrushSettingsService *settings) {
  if (current.x == start.x && current.y == start.y) {
    const int defRadius = settings ? settings->getDefaultSpawnRadius()
                                   : Config::Spawn::DEFAULT_RADIUS;
    return {start, std::clamp(defRadius, Config::Spawn::MIN_RADIUS,
                              Config::Spawn::MAX_RADIUS)};
  }
  const int32_t minX = std::min(start.x, current.x);
  const int32_t maxX = std::max(start.x, current.x);
  const int32_t minY = std::min(start.y, current.y);
  const int32_t maxY = std::max(start.y, current.y);
  const Domain::Position center{(minX + maxX) / 2, (minY + maxY) / 2, start.z};
  const int32_t halfExtent = ((maxX - minX) / 2 + (maxY - minY) / 2) / 2;
  const int radius = std::clamp(static_cast<int>(halfExtent),
                                Config::Spawn::MIN_RADIUS,
                                Config::Spawn::MAX_RADIUS);
  return {center, radius};
}

std::vector<Domain::Position>
computeBresenhamLine(const Domain::Position &from, const Domain::Position &to) {
  std::vector<Domain::Position> positions;
  int32_t x0 = from.x;
  int32_t y0 = from.y;
  const int32_t x1 = to.x;
  const int32_t y1 = to.y;
  const int16_t z = from.z;
  const int32_t dx = std::abs(x1 - x0);
  const int32_t dy = -std::abs(y1 - y0);
  const int32_t sx = x0 < x1 ? 1 : -1;
  const int32_t sy = y0 < y1 ? 1 : -1;
  int32_t err = dx + dy;

  while (true) {
    positions.push_back({x0, y0, z});
    if (x0 == x1 && y0 == y1) {
      break;
    }
    const int32_t e2 = 2 * err;
    if (e2 >= dy) {
      if (x0 == x1) {
        break;
      }
      err += dy;
      x0 += sx;
    }
    if (e2 <= dx) {
      if (y0 == y1) {
        break;
      }
      err += dx;
      y0 += sy;
    }
  }
  return positions;
}

std::vector<Domain::Position>
computeBrushFootprint(const IBrush *brush,
                      const Services::BrushSettingsService *settings,
                      const Domain::Position &center, bool geometricDragActive,
                      bool spawnRectActive) {
  if (!brush || !settings || geometricDragActive || spawnRectActive) {
    return {center};
  }
  switch (brush->getTraits().actionFamily) {
  case BrushActionFamily::DoorLike:
  case BrushActionFamily::PointLike:
  case BrushActionFamily::DoodadLike:
    return {center};
  case BrushActionFamily::WallLike: {
    auto allPositions = settings->getBrushPositions(center, false);
    if (allPositions.size() <= 1 || brush->getType() != BrushType::Wall) {
      return allPositions;
    }
    return computeOuterBoundary8FromOffsets(center,
                                            settings->getCachedOffsets(false));
  }
  case BrushActionFamily::GroundLike:
    return settings->getBrushPositions(center, false);
  }
  return settings->getBrushPositions(center, false);
}

} // namespace MapEditor::Brushes
