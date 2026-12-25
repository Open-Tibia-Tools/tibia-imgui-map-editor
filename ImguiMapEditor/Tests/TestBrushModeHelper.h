#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include <cstddef>

namespace TestHarness {

inline void setTestBrush(MapEditor::Brushes::BrushController &ctrl,
                         std::nullptr_t) {
  MapEditor::AppLogic::CanvasModeCoordinator coord(ctrl);
  coord.forgetSelectedBrush();
}

inline void setTestBrush(
    MapEditor::Brushes::BrushController &ctrl,
    MapEditor::Brushes::IBrush *brush,
    MapEditor::Core::BrushActivationReason reason =
        MapEditor::Core::BrushActivationReason::UserPick) {
  MapEditor::AppLogic::CanvasModeCoordinator coord(ctrl);
  if (brush) {
    coord.activateMutableBrush(brush, reason);
  } else {
    coord.forgetSelectedBrush();
  }
}

inline void setTestBrush(
    MapEditor::Brushes::BrushController &ctrl,
    const MapEditor::Brushes::IBrush *brush,
    MapEditor::Core::BrushActivationReason reason =
        MapEditor::Core::BrushActivationReason::UserPick) {
  MapEditor::AppLogic::CanvasModeCoordinator coord(ctrl);
  if (brush) {
    coord.activateBrush(brush, reason);
  } else {
    coord.forgetSelectedBrush();
  }
}

inline bool selectTestBrushFromTile(
    MapEditor::Brushes::BrushController &ctrl,
    const MapEditor::Domain::Tile &tile,
    MapEditor::Brushes::BrushPickMode mode =
        MapEditor::Brushes::BrushPickMode::Smart,
    const MapEditor::Domain::Item *preferredItem = nullptr,
    MapEditor::Core::BrushActivationReason reason =
        MapEditor::Core::BrushActivationReason::Eyedropper) {
  MapEditor::AppLogic::CanvasModeCoordinator coord(ctrl);
  return coord.selectBrushFromTile(tile, mode, preferredItem, reason);
}

} // namespace TestHarness
