#pragma once

namespace MapEditor::Core {

/**
 * Controls which floors are visible when "Show all Floors" is enabled.
 * Mirrors REDUX-WX FloorVisibilityMode (ClientVisible vs AllVisible).
 */
enum class FloorVisibilityMode : int {
  ClientVisible = 0,
  AllVisible = 1,
};

[[nodiscard]] constexpr FloorVisibilityMode
sanitizeFloorVisibilityMode(int value) noexcept {
  switch (static_cast<FloorVisibilityMode>(value)) {
  case FloorVisibilityMode::AllVisible:
    return FloorVisibilityMode::AllVisible;
  case FloorVisibilityMode::ClientVisible:
  default:
    return FloorVisibilityMode::ClientVisible;
  }
}

} // namespace MapEditor::Core
