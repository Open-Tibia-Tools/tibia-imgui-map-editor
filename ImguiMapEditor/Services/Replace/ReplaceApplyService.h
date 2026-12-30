#pragma once

#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/Position.h"
#include "Domain/Replace/ReplaceTypes.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
class Tile;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services::Selection {
class SelectionService;
} // namespace MapEditor::Services::Selection

namespace MapEditor::Services::Replace {

struct ReplaceApplyContext {
  Domain::ChunkedMap *map = nullptr;
  const Domain::ItemDefinitionStore *item_store = nullptr;
  Domain::History::HistoryManager *history = nullptr;
  Services::Selection::SelectionService *selection = nullptr;
  Brushes::BrushRegistry *brush_registry = nullptr;
  std::optional<uint64_t> expected_map_mutation_epoch{};
  Domain::Replace::ReplaceApplyOptions options{};
};

struct ReplaceApplyTaskRequest {
  ReplaceApplyContext context{};
  Domain::Replace::ReplacePlan plan{};
  std::shared_ptr<Domain::Replace::ReplaceApplyResult> result;
  std::function<void(std::span<const Domain::Position>)> on_rollback_positions;
};

/**
 * Pure headless transactional applier for a `ReplacePlan`.
 *
 * Enforces `map_revision` / `map_mutation_epoch` staleness checks, executes
 * 3-phase per-tile mutations (`Replace` -> `AddToTile` -> `Remove`) with
 * Ground <-> Stack migration and stable `getItemStackTier()` re-sorting,
 * reconciles `SelectionService`, optionally runs `post_borderize` inside
 * the same single `HistoryManager` operation, and marks the map changed.
 */
class ReplaceApplyService {
public:
  static constexpr size_t kTimeSlicedTileThreshold = 2000u;

  struct TileApplyOutcome {
    uint64_t replaced_count = 0;
    uint64_t added_count = 0;
    uint64_t removed_count = 0;
    bool mutated = false;
  };

  /**
   * Pure per-tile 3-phase applier (`Replace` -> `AddToTile` -> `Remove`) with
   * Ground <-> Stack migration and stable `getItemStackTier()` re-sorting.
   *
   * Shared by both `apply()` and `ReplacePreviewTileMap` so non-destructive
   * Live Preview matches `Execute Replace` bit-for-bit. When `history` is
   * non-null, records `tile` once immediately before its first mutation.
   */
  [[nodiscard]] static TileApplyOutcome applyPlannedOpsToTile(
      Domain::Tile &tile,
      const Domain::Replace::PlannedTileOps &tile_ops,
      const Domain::ItemDefinitionStore &item_store,
      Domain::History::HistoryManager *history = nullptr);

  [[nodiscard]] static Domain::Replace::ReplaceApplyResult
  apply(const ReplaceApplyContext &ctx,
        const Domain::Replace::ReplacePlan &plan);

  /**
   * Chunk-sliced Track B task for large replacement plans (> 2,000 tiles).
   * Wraps execution in one HistoryManager operation; cancel() invokes
   * HistoryManager::rollbackOperation() and restores SelectionService state.
   */
  [[nodiscard]] static std::unique_ptr<Core::Jobs::ITimeSlicedTask>
  createApplyTask(ReplaceApplyTaskRequest request);
};

} // namespace MapEditor::Services::Replace
