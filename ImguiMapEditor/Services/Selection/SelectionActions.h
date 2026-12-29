#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/Position.h"
#include <concepts>
#include <cstddef>
#include <functional>
#include <span>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
class BrushSystem;
struct AutoborderExperimentalConfig;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
class IClientDataProvider;
namespace History {
class HistoryManager;
}
} // namespace Domain

namespace Services {
class BrushSettingsService;
class ClientDataService;

namespace Selection {

class SelectionService;

struct BorderizeOptions {
  bool expand_neighbors = true;
  bool align_structures = true;
  bool borderize_ground = true;
};

/**
 * High-level selection transformation actions (Borderize, Randomize, Rotate).
 * All session-level actions record a single undoable HistoryManager operation
 * and report exact mutated tile positions via IMapDocumentView::notifyTilesMutated.
 */
class SelectionActions {
public:
  using BorderizeOptions = Selection::BorderizeOptions;

  /**
   * Reusable in-place borderize helper for a set of tiles (optionally expanded
   * to their 3x3 neighborhoods and optionally realigning walls/carpets/tables).
   * When `history` is non-null, BEFORE snapshots are recorded for every target
   * tile (including any carpet straight-run extensions) before mutation.
   *
   * @return Number of tiles whose state changed.
   */
  static size_t borderizeTiles(
      Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushSystem &brush_system,
      std::span<const Domain::Position> positions,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr,
      BorderizeOptions options = {},
      Domain::History::HistoryManager *history = nullptr);

  static size_t borderizeTiles(
      Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushRegistry &registry,
      std::span<const Domain::Position> positions,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr,
      BorderizeOptions options = {},
      const ::MapEditor::Brushes::AutoborderExperimentalConfig
          *experimental_config = nullptr,
      Domain::History::HistoryManager *history = nullptr,
      const BrushSettingsService *brush_settings = nullptr,
      const Domain::IClientDataProvider *client_data = nullptr);

  /**
   * Reusable in-place ground randomization helper for a set of tile positions.
   * Uses `registry.getRng()`, preserves ground-equivalent border items, and
   * mutates server_id/type/client_id in place to preserve item attributes.
   * When `history` is non-null, BEFORE snapshots are recorded for mutated tiles.
   *
   * @return Number of tiles whose ground item changed.
   */
  static size_t randomizeGroundTiles(
      Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushRegistry &registry,
      std::span<const Domain::Position> positions,
      const ClientDataService *client_data = nullptr,
      Domain::History::HistoryManager *history = nullptr,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr);

  /**
   * Build the standard post-edit borderize callback used by Move, Paste, and
   * Cut operations, recording history snapshots and appending rebuilt tiles.
   */
  [[nodiscard]] static std::function<void(const std::vector<Domain::Position> &)>
  makeBorderizeCallback(Domain::ChunkedMap &map,
                        ::MapEditor::Brushes::BrushSystem &brush_system,
                        Domain::History::HistoryManager *history,
                        std::vector<Domain::Position> *out_affected_tiles,
                        bool borderize_ground);

  /**
   * Return true iff the current selection contains a ground entry or an item
   * whose ItemType is ground-typed.
   */
  [[nodiscard]] static bool selectionHasGround(
      const Domain::ChunkedMap &map, const SelectionService &selection,
      const Domain::IClientDataProvider *client_data = nullptr);

  /**
   * Re-borderize all selected ground tiles (without mutating unselected
   * neighbors or realigning walls/carpets/tables) in a single undoable
   * HistoryManager operation.
   * @return Number of mutated tiles.
   */
  static size_t borderizeSelection(Core::IMapDocumentView &document,
                                   Core::ISessionHistoryView &history_view,
                                   ::MapEditor::Brushes::BrushSystem *brush_system);

  /**
   * Randomize selected ground tiles belonging to multi-item GroundBrushes in a
   * single undoable HistoryManager operation.
   * @return Number of randomized tiles.
   */
  static size_t randomizeSelection(Core::IMapDocumentView &document,
                                   Core::ISessionHistoryView &history_view,
                                   ::MapEditor::Brushes::BrushSystem *brush_system);

  /**
   * Rotate all selected rotatable items, ground tiles, doors, and creatures
   * in a single undoable HistoryManager operation.
   * @return Number of rotated entities.
   */
  static size_t rotateSelection(Core::IMapDocumentView &document,
                                Core::ISessionHistoryView &history_view,
                                bool clockwise = true);

  // Convenience overloads for composite session types implementing both roles.
  template <typename Session>
    requires std::derived_from<Session, Core::IMapDocumentView> &&
             std::derived_from<Session, Core::ISessionHistoryView>
  static size_t borderizeSelection(Session &session,
                                   ::MapEditor::Brushes::BrushSystem *brush_system) {
    return borderizeSelection(static_cast<Core::IMapDocumentView &>(session),
                              static_cast<Core::ISessionHistoryView &>(session),
                              brush_system);
  }

  template <typename Session>
    requires std::derived_from<Session, Core::IMapDocumentView> &&
             std::derived_from<Session, Core::ISessionHistoryView>
  static size_t randomizeSelection(Session &session,
                                   ::MapEditor::Brushes::BrushSystem *brush_system) {
    return randomizeSelection(static_cast<Core::IMapDocumentView &>(session),
                              static_cast<Core::ISessionHistoryView &>(session),
                              brush_system);
  }

  template <typename Session>
    requires std::derived_from<Session, Core::IMapDocumentView> &&
             std::derived_from<Session, Core::ISessionHistoryView>
  static size_t rotateSelection(Session &session, bool clockwise = true) {
    return rotateSelection(static_cast<Core::IMapDocumentView &>(session),
                           static_cast<Core::ISessionHistoryView &>(session),
                           clockwise);
  }
};

} // namespace Selection
} // namespace Services
} // namespace MapEditor
