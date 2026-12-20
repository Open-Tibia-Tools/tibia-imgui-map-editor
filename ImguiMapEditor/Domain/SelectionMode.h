#pragma once

namespace MapEditor::Domain {

/**
 * Floor scope for selection operations.
 * Determines which floors are affected by selection actions.
 */
enum class SelectionFloorScope {
  /// Only current floor (default)
  CurrentFloor,

  /// All visible floors based on view settings
  VisibleFloors,

  /// All floors 0-15 (Floors Below / Lower)
  AllFloors
};

/**
 * Scope for Magic Wand selection.
 */
enum class MagicWandMode : int {
  /// Match across visible viewport
  Viewport = 0,

  /// Match connected 4/8-neighbour region from seed tile
  Neighbour = 1
};

} // namespace MapEditor::Domain
