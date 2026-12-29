#pragma once

#include "Brushes/Core/BrushFootprintTypes.h"
#include "Domain/Position.h"
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Services {

using ::MapEditor::Brushes::BrushFootprint;
using ::MapEditor::Brushes::BrushRowSpan;
using ::MapEditor::Brushes::BrushShape;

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
