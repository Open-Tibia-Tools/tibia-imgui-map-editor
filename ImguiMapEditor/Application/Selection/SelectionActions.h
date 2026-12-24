#pragma once

#include "Domain/Position.h"
#include <cstddef>
#include <functional>
#include <span>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
class BrushSystem;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace Domain

namespace Services {
class ClientDataService;
namespace Autoborder {
struct AutoborderExperimentalConfig;
}
namespace Selection {
class SelectionService;
}
} // namespace Services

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
   * When `history` is non-null, BEFORE snapshots are recorded for every target
   * tile (including any carpet straight-run extensions) before mutation.
   *
   * @return Number of tiles whose state changed.
   */
  static size_t borderizeTiles(
      Domain::ChunkedMap &map, Brushes::BrushSystem &brush_system,
      std::span<const Domain::Position> positions,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr,
      bool expand_neighbors = true, bool align_structures = true,
      bool borderize_ground = true,
      Domain::History::HistoryManager *history = nullptr);

  static size_t borderizeTiles(
      Domain::ChunkedMap &map, Brushes::BrushRegistry &registry,
      std::span<const Domain::Position> positions,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr,
      bool expand_neighbors = true, bool align_structures = true,
      const Services::Autoborder::AutoborderExperimentalConfig
          *experimental_config = nullptr,
      bool borderize_ground = true,
      Domain::History::HistoryManager *history = nullptr);

  /**
   * Build the standard post-edit borderize callback used by Move, Paste, and
   * Cut operations, recording history snapshots and appending rebuilt tiles.
   */
  [[nodiscard]] static std::function<void(const std::vector<Domain::Position> &)>
  makeBorderizeCallback(Domain::ChunkedMap &map,
                        Brushes::BrushSystem &brush_system,
                        Domain::History::HistoryManager *history,
                        std::vector<Domain::Position> *out_affected_tiles,
                        bool borderize_ground);

  /**
   * Return true iff the current selection contains a ground entry or an item
   * whose ItemType is ground-typed.
   */
  [[nodiscard]] static bool selectionHasGround(
      const Domain::ChunkedMap &map,
      const Services::Selection::SelectionService &selection,
      const Services::ClientDataService *client_data = nullptr);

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
