#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace MapEditor {

namespace Domain {
class ItemDefinitionStore;
namespace History {
class HistoryManager;
} // namespace History
} // namespace Domain

namespace IO {
class ZoneCodecRegistry;
} // namespace IO

namespace Services {

enum class ImportBehavior : uint8_t {
  SmartMerge = 0,
  Merge = 1,
  Insert = 2,
  DontImport = 3,
};

enum class SpawnImportBehavior : uint8_t {
  Merge = 0,
  DontImport = 1,
};

/**
 * Service for merging one OTBM map into another with full RME parity:
 * offset shifting, optional target expansion, Towns/Houses/Waypoints/Spawns/
 * Creatures/Teleports/Zones merging, fluid subtype translation, and
 * HistoryManager undo/redo integration with an over-budget history clear guard.
 */
class MapMergeService {
public:
  struct MergeOptions {
    Domain::Position offset{0, 0, 0};
    bool overwrite_existing = false; // If true, replace tiles; if false, merge items
    ImportBehavior house_mode = ImportBehavior::SmartMerge;
    ImportBehavior town_mode = ImportBehavior::SmartMerge;
    SpawnImportBehavior spawn_mode = SpawnImportBehavior::Merge;
    bool expand_to_fit = false;
    bool translate_fluids = true;
    size_t max_undo_tiles = 100'000u;
  };

  struct BoundsAnalysis {
    size_t total_tiles = 0;
    size_t in_bounds_tiles = 0;
    size_t oob_xy_expandable_tiles = 0;
    size_t oob_unrecoverable_tiles = 0;
    uint16_t required_width = 0;
    uint16_t required_height = 0;
    bool can_expand_to_fit = false;
  };

  struct MergeResult {
    bool success = false;
    std::string error;
    int tiles_merged = 0;
    int tiles_skipped = 0;
    int towns_merged = 0;
    int houses_merged = 0;
    int house_exits_updated = 0;
    int spawns_merged = 0;
    int creatures_merged = 0;
    int waypoints_merged = 0;
    int zones_merged = 0;
    int teleports_shifted = 0;
    int fluids_translated = 0;
    bool expanded = false;
    uint16_t expanded_width = 0;
    uint16_t expanded_height = 0;
    bool has_imported_bounds = false;
    Domain::Position imported_min{};
    Domain::Position imported_max{};
    bool history_cleared = false;
    std::vector<Domain::Position> merged_creature_positions;
    std::vector<std::string> warnings;

    [[nodiscard]] bool hasMutations() const noexcept {
      return tiles_merged > 0 || towns_merged > 0 || houses_merged > 0 ||
             house_exits_updated > 0 || waypoints_merged > 0 ||
             zones_merged > 0 || expanded;
    }
  };

  struct MergeTaskRequest {
    Core::IMapDocumentView *target = nullptr;
    std::shared_ptr<const Domain::ChunkedMap> source;
    MergeOptions options{};
    Domain::History::HistoryManager *history = nullptr;
    const Domain::ItemDefinitionStore *item_store = nullptr;
    std::shared_ptr<MergeResult> result;
    std::function<void(std::span<const Domain::Position>)>
        on_rollback_positions;
    const IO::ZoneCodecRegistry *zone_codecs = nullptr;
  };

  /// Pure pre-flight bounds inspection (zero mutations) to determine whether
  /// any source tiles fall outside `target_map` and can be accommodated by
  /// expanding up to Config::Map::MAX_SIZE (65535).
  [[nodiscard]] static BoundsAnalysis analyzeBounds(
      const Domain::ChunkedMap &target_map,
      const Domain::ChunkedMap &source,
      const Domain::Position &offset);

  /**
   * Merge `source` map into `target` document at `options.offset`.
   *
   * When `history` is non-null:
   *  - If touched tiles <= `options.max_undo_tiles`, all tile, entity, zone,
   *    and map-size mutations are recorded inside a single undoable operation.
   *  - If touched tiles > `options.max_undo_tiles`, the merge executes directly
   *    and calls `history->clear()` (`result.history_cleared = true`) so stale
   *    undo entries never corrupt the map.
   */
  MergeResult merge(
      Core::IMapDocumentView &target,
      const Domain::ChunkedMap &source,
      const MergeOptions &options,
      Domain::History::HistoryManager *history = nullptr);

  /**
   * Chunk-sliced Track B task executing map merge across bounded frame slices.
   * Cancellable when `history != nullptr` and planned tiles <= `max_undo_tiles`:
   * cancel() calls `HistoryManager::rollbackOperation(...)` restoring BOTH
   * modified tiles/entities AND `MapSizeDelta` width/height.
   */
  [[nodiscard]] static std::unique_ptr<Core::Jobs::ITimeSlicedTask>
  createMergeTask(MergeTaskRequest request);
};

} // namespace Services
} // namespace MapEditor
