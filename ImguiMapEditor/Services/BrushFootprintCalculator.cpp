#include "BrushFootprintCalculator.h"

#include <algorithm>
#include <cstddef>
#include <limits>

namespace MapEditor::Services {

namespace {

constexpr double kEllipseEpsilon = 0.005;

[[nodiscard]] double safeNormalize(double delta, double radius) {
  if (radius <= 0.0) {
    return delta == 0.0 ? 0.0 : std::numeric_limits<double>::infinity();
  }
  return delta / radius;
}

void buildFootprintCache(const BrushFootprint &fp,
                         std::vector<BrushRowSpan> &outSpans,
                         std::vector<std::pair<int, int>> &outOffsets) {
  outSpans.clear();
  outOffsets.clear();
  outSpans.reserve(static_cast<size_t>(fp.span_y));
  outOffsets.reserve(static_cast<size_t>(fp.span_x * fp.span_y));

  for (int dy = fp.min_offset_y; dy <= fp.max_offset_y; ++dy) {
    if (fp.shape == BrushShape::Square) {
      outSpans.push_back(BrushRowSpan{dy, fp.min_offset_x, fp.max_offset_x});
      for (int dx = fp.min_offset_x; dx <= fp.max_offset_x; ++dx) {
        outOffsets.emplace_back(dx, dy);
      }
      continue;
    }

    int min_dx = fp.max_offset_x + 1;
    int max_dx = fp.min_offset_x - 1;
    for (int dx = fp.min_offset_x; dx <= fp.max_offset_x; ++dx) {
      if (fp.containsOffset(dx, dy)) {
        if (min_dx > fp.max_offset_x) {
          min_dx = dx;
        }
        max_dx = dx;
        outOffsets.emplace_back(dx, dy);
      }
    }
    if (min_dx <= max_dx) {
      outSpans.push_back(BrushRowSpan{dy, min_dx, max_dx});
    }
  }

  if (outSpans.empty()) {
    outSpans.push_back(BrushRowSpan{0, 0, 0});
    outOffsets.emplace_back(0, 0);
  }
}

} // namespace

bool BrushFootprint::containsOffset(int dx, int dy) const {
  if (dx < min_offset_x || dx > max_offset_x || dy < min_offset_y ||
      dy > max_offset_y) {
    return false;
  }

  if (shape == BrushShape::Square) {
    return true;
  }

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

int BrushFootprint::legacySize() const {
  if (exact && size_x == 1 && size_y == 1) {
    return 0;
  }
  return std::max(size_x, size_y);
}

int BrushFootprintCalculator::computeSpan(int value, bool exact) noexcept {
  return exact ? std::max(1, value) : std::max(0, value) * 2 + 1;
}

BrushFootprint BrushFootprintCalculator::computeFootprint(
    BrushShape shape, int sizeX, int sizeY, bool exact,
    bool forceSquare) noexcept {
  BrushFootprint footprint;
  footprint.shape = forceSquare ? BrushShape::Square : shape;
  footprint.size_x = std::max(exact ? 1 : 0, sizeX);
  footprint.size_y = std::max(exact ? 1 : 0, sizeY);
  footprint.exact = exact;
  footprint.span_x = computeSpan(footprint.size_x, exact);
  footprint.span_y = computeSpan(footprint.size_y, exact);

  if (!exact) {
    footprint.min_offset_x = -footprint.size_x;
    footprint.max_offset_x = footprint.size_x;
    footprint.min_offset_y = -footprint.size_y;
    footprint.max_offset_y = footprint.size_y;
    return footprint;
  }

  const auto assignAxis = [](int span, int &minOffset, int &maxOffset) {
    if (span % 2 == 1) {
      minOffset = -(span / 2);
      maxOffset = span / 2;
      return;
    }

    minOffset = -(span / 2);
    maxOffset = (span / 2) - 1;
  };

  assignAxis(footprint.span_x, footprint.min_offset_x, footprint.max_offset_x);
  assignAxis(footprint.span_y, footprint.min_offset_y, footprint.max_offset_y);
  return footprint;
}

void BrushFootprintCalculator::rebuildIfNeeded(BrushShape shape, int sizeX,
                                               int sizeY, bool exact) {
  if (cached_shape_ == shape && cached_size_x_ == sizeX &&
      cached_size_y_ == sizeY && cached_exact_ == exact &&
      !cached_row_spans_.empty()) {
    return;
  }

  const auto sqFp = computeFootprint(shape, sizeX, sizeY, exact, true);
  buildFootprintCache(sqFp, cached_square_row_spans_, cached_square_offsets_);
  if (shape == BrushShape::Square) {
    cached_row_spans_ = cached_square_row_spans_;
    cached_offsets_ = cached_square_offsets_;
  } else {
    buildFootprintCache(computeFootprint(shape, sizeX, sizeY, exact, false),
                        cached_row_spans_, cached_offsets_);
  }

  cached_shape_ = shape;
  cached_size_x_ = sizeX;
  cached_size_y_ = sizeY;
  cached_exact_ = exact;
}

std::span<const BrushRowSpan>
BrushFootprintCalculator::getCachedRowSpans(bool forceSquare) const noexcept {
  return forceSquare ? std::span<const BrushRowSpan>(cached_square_row_spans_)
                     : std::span<const BrushRowSpan>(cached_row_spans_);
}

std::span<const std::pair<int, int>>
BrushFootprintCalculator::getCachedOffsets(bool forceSquare) const noexcept {
  return forceSquare
             ? std::span<const std::pair<int, int>>(cached_square_offsets_)
             : std::span<const std::pair<int, int>>(cached_offsets_);
}

std::vector<Domain::Position>
BrushFootprintCalculator::getPositions(const Domain::Position &center,
                                       bool forceSquare) const {
  std::vector<Domain::Position> positions;
  const auto offsets = getCachedOffsets(forceSquare);
  positions.reserve(offsets.size());
  for (const auto &[dx, dy] : offsets) {
    positions.emplace_back(center.x + dx, center.y + dy, center.z);
  }
  return positions;
}

} // namespace MapEditor::Services
