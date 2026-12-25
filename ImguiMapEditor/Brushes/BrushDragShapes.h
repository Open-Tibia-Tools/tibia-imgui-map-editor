#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include "Services/BrushSettingsService.h"
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

struct BrushCursorBadge {
  std::string_view text;
  uint32_t accentColorArgb = 0xFF82E1FFu;
};

struct GeometricDragMetrics {
  Domain::Position start{0, 0, 0};
  Domain::Position end{0, 0, 0};
  int32_t width = 0;
  int32_t height = 0;
  size_t tileCount = 0;
};

struct DragShapeTiles {
  std::vector<Domain::Position> drawTiles;
};

[[nodiscard]] bool supportsGeometricDrag(const IBrush *brush) noexcept;

[[nodiscard]] DragShapeTiles
computeGeometricDragTiles(const IBrush &brush, Services::BrushShape shape,
                          Domain::Position start, Domain::Position end);

[[nodiscard]] GeometricDragMetrics
computeGeometricDragMetrics(const IBrush &brush, Services::BrushShape shape,
                            Domain::Position start, Domain::Position end);

[[nodiscard]] std::pair<Domain::Position, int>
computeSpawnDragRect(const Domain::Position &start,
                     const Domain::Position &current,
                     const Services::BrushSettingsService *settings);

[[nodiscard]] std::vector<Domain::Position>
computeBresenhamLine(const Domain::Position &from, const Domain::Position &to);

[[nodiscard]] std::vector<Domain::Position>
computeBrushFootprint(const IBrush *brush,
                      const Services::BrushSettingsService *settings,
                      const Domain::Position &center,
                      bool geometricDragActive = false,
                      bool spawnRectActive = false);

} // namespace MapEditor::Brushes
