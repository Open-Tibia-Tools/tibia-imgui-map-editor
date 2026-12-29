#pragma once

#include "Domain/Position.h"
#include <algorithm>
#include <limits>

namespace MapEditor::Brushes {

enum class BrushShape {
  Square,
  Circle,
};

struct BrushRowSpan {
  int dy = 0;
  int min_dx = 0;
  int max_dx = 0;

  [[nodiscard]] constexpr bool
  operator==(const BrushRowSpan &) const noexcept = default;
};

struct BrushFootprint {
  BrushShape shape = BrushShape::Square;
  int size_x = 1;
  int size_y = 1;
  bool exact = true;
  int span_x = 1;
  int span_y = 1;
  int min_offset_x = 0;
  int max_offset_x = 0;
  int min_offset_y = 0;
  int max_offset_y = 0;

  [[nodiscard]] inline bool containsOffset(int dx, int dy) const {
    if (dx < min_offset_x || dx > max_offset_x || dy < min_offset_y ||
        dy > max_offset_y) {
      return false;
    }

    if (shape == BrushShape::Square) {
      return true;
    }

    constexpr double kEllipseEpsilon = 0.005;
    auto safeNormalize = [](double delta, double radius) noexcept {
      if (radius <= 0.0) {
        return delta == 0.0 ? 0.0 : std::numeric_limits<double>::infinity();
      }
      return delta / radius;
    };

    if (!exact) {
      const double nx =
          safeNormalize(static_cast<double>(dx), static_cast<double>(size_x));
      const double ny =
          safeNormalize(static_cast<double>(dy), static_cast<double>(size_y));
      return nx * nx + ny * ny < 1.0 + kEllipseEpsilon;
    }

    const double centerX =
        (static_cast<double>(min_offset_x) + static_cast<double>(max_offset_x)) /
        2.0;
    const double centerY =
        (static_cast<double>(min_offset_y) + static_cast<double>(max_offset_y)) /
        2.0;
    const double radiusX = static_cast<double>(span_x) / 2.0;
    const double radiusY = static_cast<double>(span_y) / 2.0;
    const double nx = safeNormalize(static_cast<double>(dx) - centerX, radiusX);
    const double ny = safeNormalize(static_cast<double>(dy) - centerY, radiusY);
    return nx * nx + ny * ny <= 1.0 + kEllipseEpsilon;
  }

  [[nodiscard]] inline int legacySize() const {
    if (exact && size_x == 1 && size_y == 1) {
      return 0;
    }
    return std::max(size_x, size_y);
  }
};

} // namespace MapEditor::Brushes
