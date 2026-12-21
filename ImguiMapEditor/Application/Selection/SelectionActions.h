#pragma once
#include "Domain/Position.h"
#include <cstddef>
#include <span>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
class BrushSystem;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace AppLogic {

class EditorSession;

/**
 * High-level selection transformation actions (Borderize, Randomize, Rotate).
 * All session-level actions record a single undoable HistoryManager operation
 * and report exact mutated tile positions via EditorSession::notifyTilesMutated.
 */
class SelectionActions {
public:
  /**
   * Reusable in-place borderize helper for a set of tiles and their 3x3
   * neighborhoods. Designed to run inside an active HistoryManager operation
   * (e.g., MoveOptions::on_borderize_tiles, PasteOptions::on_borderize_tiles,
   * or borderizeSelection).
   *
   * @return Number of tiles whose state changed.
   */
  static size_t borderizeTiles(
      Domain::ChunkedMap &map, Brushes::BrushSystem &brush_system,
      std::span<const Domain::Position> positions,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr);

  static size_t borderizeTiles(
      Domain::ChunkedMap &map, Brushes::BrushRegistry &registry,
      std::span<const Domain::Position> positions,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr);

  /**
   * Re-borderize all selected tiles (and their 3x3 neighbors) in a single
   * undoable HistoryManager operation.
   * @return Number of mutated tiles.
   */
  static size_t borderizeSelection(EditorSession &session,
                                   Brushes::BrushSystem *brush_system);

  /**
   * Randomize selected ground tiles belonging to multi-item GroundBrushes in a
   * single undoable HistoryManager operation.
   * @return Number of randomized tiles.
   */
  static size_t randomizeSelection(EditorSession &session,
                                   Brushes::BrushSystem *brush_system);

  /**
   * Rotate all selected rotatable items, ground tiles, doors, and creatures
   * in a single undoable HistoryManager operation.
   * @return Number of rotated entities.
   */
  static size_t rotateSelection(EditorSession &session, bool clockwise = true);
};

} // namespace AppLogic
} // namespace MapEditor
