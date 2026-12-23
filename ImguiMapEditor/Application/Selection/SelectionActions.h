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

namespace Services::Autoborder {
struct AutoborderExperimentalConfig;
} // namespace Services::Autoborder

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
   * Reusable in-place borderize helper for a set of tiles (optionally expanded
   * to their 3x3 neighborhoods and optionally realigning walls/carpets/tables).
   * Designed to run inside an active HistoryManager operation
   * (e.g., MoveOptions::on_borderize_tiles, PasteOptions::on_borderize_tiles,
   * or borderizeSelection).
   *
   * @return Number of tiles whose state changed.
   */
  static size_t borderizeTiles(
      Domain::ChunkedMap &map, Brushes::BrushSystem &brush_system,
      std::span<const Domain::Position> positions,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr,
      bool expand_neighbors = true, bool align_structures = true,
      bool borderize_ground = true);

  static size_t borderizeTiles(
      Domain::ChunkedMap &map, Brushes::BrushRegistry &registry,
      std::span<const Domain::Position> positions,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr,
      bool expand_neighbors = true, bool align_structures = true,
      const Services::Autoborder::AutoborderExperimentalConfig
          *experimental_config = nullptr,
      bool borderize_ground = true);

  /**
   * Re-borderize all selected ground tiles (without mutating unselected
   * neighbors or realigning walls/carpets/tables) in a single undoable
   * HistoryManager operation.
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
