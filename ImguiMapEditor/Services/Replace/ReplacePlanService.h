#pragma once

#include "Domain/Position.h"
#include "Domain/Replace/ReplaceTypes.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
class ItemDefinitionStore;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Selection {
class SelectionService;
} // namespace MapEditor::Services::Selection

namespace MapEditor::Services::Replace {

class SyncForkJoinPool;

enum class ReplacePlanState : uint8_t {
  Idle = 0,
  Running = 1,
  Finished = 2,
  Cancelled = 3,
};

struct ReplacePlanProgress {
  size_t completed_units = 0;
  size_t total_units = 0;
  bool active = false;

  [[nodiscard]] float fraction() const noexcept {
    if (total_units == 0u) {
      return active ? 0.0f : 1.0f;
    }
    return static_cast<float>(completed_units) /
           static_cast<float>(total_units);
  }

  void reset() noexcept {
    completed_units = 0;
    total_units = 0;
    active = false;
  }
};

struct ReplacePlanJobContext {
  const Domain::ChunkedMap *map = nullptr;
  const Domain::ItemDefinitionStore *item_store = nullptr;
  const Services::Selection::SelectionService *selection = nullptr;
  uint64_t map_mutation_epoch = 0;
  Domain::Replace::ReplacePlanRequest request{};
};

struct ReplacePreviewRequest {
  const Domain::ChunkedMap *map = nullptr;
  const Domain::ItemDefinitionStore *item_store = nullptr;
  const Services::Selection::SelectionService *selection = nullptr;
  uint64_t map_mutation_epoch = 0;
  uint64_t rules_epoch = 0;
  uint64_t seed = 0;
  Domain::Replace::ReplaceScope scope = Domain::Replace::ReplaceScope::Viewport;
  Domain::Replace::ViewportRegion active_viewport{};
  Domain::Replace::SelectionTargetMode selection_mode =
      Domain::Replace::SelectionTargetMode::SelectedEntities;
  std::vector<Domain::Replace::RuleGroup> groups;
  size_t max_override_tiles = 16384;
};

/**
 * Generates a non-zero 64-bit RNG seed, avoiding `avoid` whenever possible.
 */
[[nodiscard]] uint64_t generateNonZeroSeed(uint64_t avoid = 0ULL);

/**
 * Pure read-only Plan-Then-Apply planner for Mass Replace.
 *
 * Mirrors MapSearchScanner's time-sliced state machine (`Idle -> Running ->
 * Finished | Cancelled`) with synchronous fork-join worker batches inside
 * `step()` (zero background threads between frames).
 *
 * Guarantees bit-identical output across 1 thread and N threads: workers only
 * collect raw item matches; finalization sorts tiles canonically `(z, y, x)`
 * and resolves probabilities deterministically from `plan.seed` (via splitmix64
 * position hashing when `use_position_hash_rng == true`, or `std::mt19937_64`
 * otherwise).
 */
class ReplacePlanService {
public:
  static constexpr uint32_t kGroundContainerSentinel = 0xFFFFFFFFu;

  explicit ReplacePlanService(SyncForkJoinPool *external_pool = nullptr);
  ~ReplacePlanService();

  ReplacePlanService(ReplacePlanService &&) noexcept;
  ReplacePlanService &operator=(ReplacePlanService &&) noexcept;
  ReplacePlanService(const ReplacePlanService &) = delete;
  ReplacePlanService &operator=(const ReplacePlanService &) = delete;

  void start(const ReplacePlanJobContext &ctx);

  /**
   * Advances planning up to `budget`.
   * When `budget <= 0us`, processes exactly one work unit inline (deterministic
   * single-step mode for headless tests).
   * Returns true once planning has finished and `takePlan()` is ready.
   */
  bool step(std::chrono::microseconds budget = std::chrono::milliseconds(12));

  void cancel() noexcept;

  [[nodiscard]] Domain::Replace::ReplacePlan
  planAll(const ReplacePlanJobContext &ctx);

  [[nodiscard]] Domain::Replace::ReplacePlan takePlan();

  [[nodiscard]] ReplacePlanProgress getProgress() const noexcept {
    return progress_;
  }
  [[nodiscard]] ReplacePlanState getState() const noexcept { return state_; }
  [[nodiscard]] bool isActive() const noexcept {
    return state_ == ReplacePlanState::Running;
  }
  [[nodiscard]] bool isFinished() const noexcept {
    return state_ == ReplacePlanState::Finished;
  }

  /**
   * Build a non-destructive live preview snapshot over `active_viewport`
   * using deterministic position-hash RNG (`use_position_hash_rng = true`) so
   * visible preview rolls match full-scope execution bit-for-bit.
   *
   * Reuses this instance's internal worker pool and scratch buffers across
   * repeated calls (e.g. camera pans) with zero per-call thread churn.
   */
  [[nodiscard]] Domain::Replace::ReplacePreviewSnapshot
  buildPreviewSnapshotWithPool(const ReplacePreviewRequest &req);

  /**
   * One-shot convenience wrapper for callers/tests without a persistent
   * `ReplacePlanService` instance.
   */
  [[nodiscard]] static Domain::Replace::ReplacePreviewSnapshot
  buildPreviewSnapshot(const ReplacePreviewRequest &req);

  [[nodiscard]] static uint64_t computeItemOrdinal(
      const Domain::Replace::PlannedItemTarget &location) noexcept;

  [[nodiscard]] static int32_t
  rollPositionHash(uint64_t seed, const Domain::Position &pos,
                   uint64_t item_ordinal) noexcept;

private:
  struct ChunkWorkUnit {
    int32_t cx = 0;
    int32_t cy = 0;
    int16_t z = 0;
  };

  struct RawItemMatch {
    Domain::Replace::PlannedItemTarget location{};
    uint16_t source_id = 0;
    uint32_t rule_index = 0;
  };

  struct RawTileMatches {
    Domain::Position pos{};
    std::vector<RawItemMatch> matches;
  };

  struct ContainerBfsNode {
    const Domain::Item *container = nullptr;
    uint32_t root_stack_index = 0;
    std::vector<uint32_t> path;
    uint16_t depth = 0;
  };

  struct WorkerScratch {
    std::vector<RawTileMatches> tiles;
    std::vector<ContainerBfsNode> bfs_queue;

    void clear() noexcept {
      tiles.clear();
      bfs_queue.clear();
    }
  };

  void startInternal(const ReplacePlanJobContext &ctx,
                     bool clip_selection_to_viewport);
  void clearWorkingState() noexcept;
  void buildRuleLookup();
  [[nodiscard]] SyncForkJoinPool *activeWorkerPool() const noexcept {
    return external_pool_ != nullptr ? external_pool_ : worker_pool_.get();
  }
  void ensureWorkerPool();

  void stepChunksInline(std::chrono::steady_clock::time_point deadline);
  void stepChunksParallel(std::chrono::microseconds budget,
                          std::chrono::steady_clock::time_point deadline);
  void mergeWorkerScratch(WorkerScratch &scratch);

  void processChunk(const ChunkWorkUnit &unit, WorkerScratch &scratch) const;
  void processTileAll(const Domain::Tile &tile, WorkerScratch &scratch) const;
  void processSelectionTile(const Domain::Tile &tile,
                            WorkerScratch &scratch) const;
  void evaluateItemAndSubtree(
      const Domain::Item &root_item,
      Domain::Replace::ItemLocationKind root_kind, uint32_t stack_index,
      std::vector<RawItemMatch> &out_matches,
      std::vector<ContainerBfsNode> &bfs_queue) const;
  void tryRecordMatch(const Domain::Item &item,
                      const Domain::Replace::PlannedItemTarget &loc,
                      std::vector<RawItemMatch> &out_matches) const;
  [[nodiscard]] bool isPositionInViewport(int32_t x, int32_t y,
                                          int16_t z) const noexcept;
  void finalize();

  ReplacePlanState state_ = ReplacePlanState::Idle;
  ReplacePlanProgress progress_{};

  const Domain::ChunkedMap *map_ = nullptr;
  const Domain::ItemDefinitionStore *item_store_ = nullptr;
  const Services::Selection::SelectionService *selection_ = nullptr;
  Domain::Replace::ReplacePlanRequest request_{};

  uint64_t captured_map_revision_ = 0;
  uint64_t captured_map_mutation_epoch_ = 0;
  uint64_t plan_seed_ = 0;
  uint64_t next_preview_revision_ = 1u;
  bool has_active_rules_ = false;

  std::vector<Domain::Replace::ReplacementRule> expanded_rules_;
  std::vector<int32_t> rule_index_by_from_id_;
  std::vector<Domain::Replace::RuleMatchStats> per_row_stats_;
  std::array<std::vector<Domain::ViewportTileBounds>, 16> viewport_bounds_;

  std::vector<ChunkWorkUnit> chunk_units_;
  std::vector<Domain::Position> selected_positions_;
  size_t cursor_ = 0;

  WorkerScratch main_scratch_;
  SyncForkJoinPool *external_pool_ = nullptr;
  std::unique_ptr<SyncForkJoinPool> worker_pool_;
  std::vector<WorkerScratch> worker_scratches_;

  Domain::Replace::ReplacePlan finalized_plan_;
};

} // namespace MapEditor::Services::Replace
