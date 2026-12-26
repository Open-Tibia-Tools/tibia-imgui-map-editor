#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <cstdint>
#include <optional>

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

/**
 * Pure headless transactional applier for a `ReplacePlan`.
 *
 * Enforces `map_revision` / `map_mutation_epoch` staleness checks, executes
 * 3-phase per-tile mutations (`Replace` -> `AddToTile` -> `Remove`) with
 * Ground <-> Stack migration and stable `getItemStackTier()` re-sorting,
 * reconciles `SelectionService`, optionally runs P10 `post_borderize` inside
 * the same single `HistoryManager` operation, and marks the map changed.
 */
class ReplaceApplyService {
public:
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
};

} // namespace MapEditor::Services::Replace
