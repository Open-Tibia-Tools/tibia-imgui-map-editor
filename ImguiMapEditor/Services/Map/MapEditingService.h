#pragma once

#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Services/Selection/PostBorderizeSelectionTracker.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
struct Creature;
struct Spawn;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Services {

namespace Selection {
class SelectionService;
}

struct MapMoveOptions {
  bool merge_move = false;
  bool borderize_drag = false;
  int borderize_drag_threshold = 6000;
  const ::MapEditor::Brushes::BrushRegistry *brush_registry = nullptr;
  std::function<void(const std::vector<Domain::Position> &)> on_borderize_tiles;
  std::vector<Domain::Position> *out_affected_tiles = nullptr;
};

/**
 * Service for performing complex map editing operations.
 * Extracts business logic from controllers to ensure Separation of Concerns.
 */
class MapEditingService {
public:
  using MoveOptions = MapMoveOptions;

  MapEditingService() = default;

  /**
   * Move selected entities by (dx, dy, dz) using a pointer-free two-phase move.
   * Preserves stacked item order, handles ground/creature/spawn collisions
   * cleanly according to merge_move, validates map bounds, updates selection
   * before history_manager.endOperation(), and optionally invokes
   * on_borderize_tiles when below borderize_drag_threshold.
   *
   * @return true if the map was modified.
   */
  bool moveItems(Domain::ChunkedMap *map,
                 Services::Selection::SelectionService &selection_service,
                 Domain::History::HistoryManager &history_manager, int32_t dx,
                 int32_t dy, int16_t dz = 0, const MoveOptions &options = {});

  bool moveItems(Domain::ChunkedMap *map,
                 Services::Selection::SelectionService &selection_service,
                 Domain::History::HistoryManager &history_manager,
                 const Domain::Position &delta,
                 const MoveOptions &options = {});

private:
  struct PendingItemMove {
    Domain::Position from;
    Domain::Position to;
    uint32_t original_index = 0;
    std::unique_ptr<Domain::Item> item;
  };

  struct MovePlan {
    std::vector<Domain::Position> ground_sources;
    std::vector<Domain::Position> creature_sources;
    std::vector<Domain::Position> spawn_sources;
    std::unordered_map<Domain::Position, std::vector<uint32_t>> item_sources;
    std::vector<Domain::Selection::SelectionEntry> kept_entries;
    std::unordered_set<Domain::Position> candidate_affected;
    size_t unique_source_tile_count = 0;
  };

  struct MoveResult {
    std::vector<Domain::Position> moved_grounds;
    std::vector<Domain::Position> moved_creatures;
    std::vector<Domain::Position> moved_spawns;
    std::unordered_map<Domain::Position, Selection::TrackedTileItems>
        tracked_items;
    std::vector<Domain::Selection::SelectionEntry> kept_entries;
    std::unordered_set<Domain::Position> actual_affected;
    bool has_moves = false;
  };

  static MovePlan
  buildMovePlan(const Domain::ChunkedMap &map,
                const std::vector<Domain::Selection::SelectionEntry> &entries,
                int32_t dx, int32_t dy, int16_t dz);

  static void recordAffectedBefore(const MovePlan &plan, Domain::ChunkedMap *map,
                                   Domain::History::HistoryManager &history,
                                   bool include_neighbors);

  static void moveGrounds(const MovePlan &plan, int32_t dx, int32_t dy,
                          int16_t dz, bool merge_move, Domain::ChunkedMap *map,
                          MoveResult &result);

  static void moveStackedItems(
      const MovePlan &plan, int32_t dx, int32_t dy, int16_t dz, bool merge_move,
      const ::MapEditor::Brushes::BrushRegistry *brush_registry,
      Domain::ChunkedMap *map, MoveResult &result);

  static void moveCreatures(const MovePlan &plan, int32_t dx, int32_t dy,
                            int16_t dz, bool merge_move,
                            Domain::ChunkedMap *map, MoveResult &result);

  static void moveSpawns(const MovePlan &plan, int32_t dx, int32_t dy,
                         int16_t dz, bool merge_move, Domain::ChunkedMap *map,
                         MoveResult &result);

  static void executeMoves(
      const MovePlan &plan, int32_t dx, int32_t dy, int16_t dz, bool merge_move,
      const ::MapEditor::Brushes::BrushRegistry *brush_registry,
      Domain::ChunkedMap *map, MoveResult &result);

  static void updateSelectionAfterMove(
      const Domain::ChunkedMap *map,
      Services::Selection::SelectionService &selection_service,
      MoveResult &result,
      const ::MapEditor::Brushes::BrushRegistry *brush_registry);
};

} // namespace MapEditor::Services
