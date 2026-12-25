#pragma once

namespace MapEditor::AppLogic {
class CanvasModeCoordinator;
}

namespace MapEditor::Core {

/**
 * Unforgeable passkey granting CanvasModeCoordinator exclusive authority to
 * perform canvas mode/selection mutations on BrushController.
 */
class BrushModeKey {
private:
  friend class MapEditor::AppLogic::CanvasModeCoordinator;
  BrushModeKey() noexcept = default;
};

} // namespace MapEditor::Core
