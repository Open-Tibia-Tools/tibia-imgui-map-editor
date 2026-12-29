#pragma once

#include "Domain/Position.h"
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Services {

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

  [[nodiscard]] bool containsOffset(int dx, int dy) const;
  [[nodiscard]] int legacySize() const;
};

/**
 * Computes brush footprint bounds/containment and caches rasterized row-spans
 * and tile offsets for both the active shape and forced-square shape.
 */
class BrushFootprintCalculator {
public:
  [[nodiscard]] static int computeSpan(int value, bool exact) noexcept;
  [[nodiscard]] static BrushFootprint
  computeFootprint(BrushShape shape, int sizeX, int sizeY, bool exact,
                   bool forceSquare = false) noexcept;

  void rebuildIfNeeded(BrushShape shape, int sizeX, int sizeY, bool exact);

  [[nodiscard]] std::span<const BrushRowSpan>
  getCachedRowSpans(bool forceSquare = false) const noexcept;
  [[nodiscard]] std::span<const std::pair<int, int>>
  getCachedOffsets(bool forceSquare = false) const noexcept;
  [[nodiscard]] std::vector<Domain::Position>
  getPositions(const Domain::Position &center,
               bool forceSquare = false) const;

private:
  BrushShape cached_shape_ = BrushShape::Square;
  int cached_size_x_ = -1;
  int cached_size_y_ = -1;
  bool cached_exact_ = true;
  std::vector<BrushRowSpan> cached_row_spans_;
  std::vector<BrushRowSpan> cached_square_row_spans_;
  std::vector<std::pair<int, int>> cached_offsets_;
  std::vector<std::pair<int, int>> cached_square_offsets_;
};

} // namespace MapEditor::Services
