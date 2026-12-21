#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include "Services/BrushSettingsService.h"
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

struct DragShapeTiles {
  std::vector<Domain::Position> drawTiles;
};

[[nodiscard]] bool supportsGeometricDrag(const IBrush *brush) noexcept;

[[nodiscard]] DragShapeTiles
computeGeometricDragTiles(const IBrush &brush, Services::BrushShape shape,
                          Domain::Position start, Domain::Position end);

[[nodiscard]] std::pair<Domain::Position, int>
computeSpawnDragRect(const Domain::Position &start,
                     const Domain::Position &current,
                     const Services::BrushSettingsService *settings);

} // namespace MapEditor::Brushes
