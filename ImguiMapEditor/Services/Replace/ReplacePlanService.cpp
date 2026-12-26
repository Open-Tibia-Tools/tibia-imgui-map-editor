#include "Services/Replace/ReplacePlanService.h"

#include "Core/FlatHashMap.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/Replace/ReplacePreviewTileMap.h"
#include "Services/Replace/RuleModel.h"
#include "Services/Selection/SelectionService.h"

#include <algorithm>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <random>
#include <thread>
#include <utility>

namespace MapEditor::Services::Replace {

using Domain::Chunk;
using Domain::ChunkedMap;
using Domain::Item;
using Domain::Position;
using Domain::Tile;
using Domain::Replace::ItemLocationKind;
using Domain::Replace::kChanceMax;
using Domain::Replace::PlannedItemOp;
using Domain::Replace::PlannedItemTarget;
using Domain::Replace::PlannedOpKind;
using Domain::Replace::PlannedTileOps;
using Domain::Replace::ReplacementRule;
using Domain::Replace::ReplacementTarget;
using Domain::Replace::ReplacePlan;
using Domain::Replace::ReplacePreviewSnapshot;
using Domain::Replace::ReplacePreviewTileOp;
using Domain::Replace::ReplaceScope;
using Domain::Replace::RuleAction;
using Domain::Replace::RuleMatchStats;
using Domain::Replace::SelectionTargetMode;

namespace {

constexpr uint16_t kMaxContainerBfsDepth = 64;
constexpr size_t kLookupTableSize = 65536u;
constexpr size_t kSelectionClockStride = 64u;
constexpr size_t kInlineChunkClockStride = 16u;
constexpr size_t kParallelMinChunks = 8u;

[[nodiscard]] uint64_t generateRandomSeed() {
  std::random_device rd;
  const uint64_t seed =
      (static_cast<uint64_t>(rd()) << 32) | static_cast<uint64_t>(rd());
  return seed != 0ULL ? seed : 1ULL;
}

[[nodiscard]] uint64_t packChunkKey(int32_t cx, int32_t cy,
                                    int16_t z) noexcept {
  const uint64_t ux = static_cast<uint64_t>(static_cast<uint32_t>(cx)) & 0xFFFFFFFULL;
  const uint64_t uy = static_cast<uint64_t>(static_cast<uint32_t>(cy)) & 0xFFFFFFFULL;
  const uint64_t uz = static_cast<uint64_t>(static_cast<uint16_t>(z)) & 0xFFULL;
  return (ux << 36) | (uy << 8) | uz;
}

[[nodiscard]] uint16_t selectWeightedTarget(const ReplacementRule &rule,
                                            int32_t roll) noexcept {
  int32_t cumulative = 0;
  for (const ReplacementTarget &t : rule.targets) {
    if (t.probability <= 0) continue;
    cumulative += std::min<int32_t>(t.probability, kChanceMax);
    if (roll <= cumulative) return t.id;
  }
  return 0u;
}

} // namespace

// Synchronous fork-join pool: worker 0 runs on caller thread; all workers join
// before run() returns (zero background threads between frames).
class ReplacePlanService::WorkerPool {
public:
  explicit WorkerPool(size_t total_workers)
      : total_workers_(std::max<size_t>(1u, total_workers)) {
    threads_.reserve(total_workers_ - 1u);
    for (size_t i = 1; i < total_workers_; ++i) {
      threads_.emplace_back([this, i]() { workerLoop(i); });
    }
  }

  ~WorkerPool() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    start_cv_.notify_all();
    for (auto &t : threads_) {
      if (t.joinable()) t.join();
    }
  }

  WorkerPool(const WorkerPool &) = delete;
  WorkerPool &operator=(const WorkerPool &) = delete;
  [[nodiscard]] size_t workerCount() const noexcept { return total_workers_; }

  void run(size_t active_workers, const std::function<void(size_t)> &fn) {
    const size_t clamped = std::clamp<size_t>(active_workers, 1u, total_workers_);
    if (clamped <= 1u || threads_.empty()) {
      fn(0);
      return;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      current_fn_ = &fn;
      active_workers_ = clamped;
      remaining_bg_ = clamped - 1u;
      first_error_ = nullptr;
      ++generation_;
    }
    start_cv_.notify_all();
    std::exception_ptr main_err;
    try { fn(0); } catch (...) { main_err = std::current_exception(); }
    std::exception_ptr bg_err;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      done_cv_.wait(lock, [this]() noexcept { return remaining_bg_ == 0u; });
      current_fn_ = nullptr;
      bg_err = std::exchange(first_error_, nullptr);
    }
    if (main_err) std::rethrow_exception(main_err);
    if (bg_err) std::rethrow_exception(bg_err);
  }

private:
  void workerLoop(size_t idx) {
    uint64_t seen_gen = 0;
    for (;;) {
      const std::function<void(size_t)> *task = nullptr;
      size_t active = 0;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        start_cv_.wait(lock, [this, seen_gen]() noexcept {
          return stopping_ || generation_ != seen_gen;
        });
        if (stopping_) return;
        seen_gen = generation_;
        active = active_workers_;
        task = current_fn_;
      }
      if (idx >= active || task == nullptr) continue;
      std::exception_ptr err;
      try { (*task)(idx); } catch (...) { err = std::current_exception(); }
      std::lock_guard<std::mutex> lock(mutex_);
      if (err && !first_error_) first_error_ = err;
      if (--remaining_bg_ == 0u) done_cv_.notify_one();
    }
  }

  size_t total_workers_ = 1;
  std::vector<std::thread> threads_;
  std::mutex mutex_;
  std::condition_variable start_cv_;
  std::condition_variable done_cv_;
  const std::function<void(size_t)> *current_fn_ = nullptr;
  size_t active_workers_ = 0;
  size_t remaining_bg_ = 0;
  uint64_t generation_ = 0;
  std::exception_ptr first_error_;
  bool stopping_ = false;
};

ReplacePlanService::ReplacePlanService() = default;
ReplacePlanService::~ReplacePlanService() = default;
ReplacePlanService::ReplacePlanService(ReplacePlanService &&) noexcept = default;
ReplacePlanService &
ReplacePlanService::operator=(ReplacePlanService &&) noexcept = default;

uint64_t ReplacePlanService::computeItemOrdinal(
    const PlannedItemTarget &location) noexcept {
  if (location.kind == ItemLocationKind::Ground) return 0ULL;
  if (location.kind == ItemLocationKind::Stack) {
    return 1ULL + static_cast<uint64_t>(location.stack_index);
  }
  uint64_t h = (2ULL << 48) | static_cast<uint64_t>(location.stack_index);
  for (const uint32_t idx : location.container_path) {
    h = Core::splitMix64(h ^
                         (static_cast<uint64_t>(idx) + 0x9e3779b97f4a7c15ULL));
  }
  return h | (1ULL << 63);
}

int32_t ReplacePlanService::rollPositionHash(uint64_t seed, const Position &pos,
                                             uint64_t item_ordinal) noexcept {
  uint64_t h = Core::splitMix64(seed ^ 0xA0761D6478BD642FULL);
  h = Core::splitMix64(h ^ static_cast<uint64_t>(static_cast<uint32_t>(pos.x)));
  h = Core::splitMix64(h ^ (static_cast<uint64_t>(static_cast<uint32_t>(pos.y)) << 17));
  h = Core::splitMix64(h ^ (static_cast<uint64_t>(static_cast<uint16_t>(pos.z)) << 33));
  h = Core::splitMix64(h ^ item_ordinal);
  return static_cast<int32_t>(h % static_cast<uint64_t>(kChanceMax)) + 1;
}

void ReplacePlanService::clearWorkingState() noexcept {
  map_ = nullptr;
  item_store_ = nullptr;
  selection_ = nullptr;
  captured_map_revision_ = 0;
  captured_map_mutation_epoch_ = 0;
  plan_seed_ = 0;
  has_active_rules_ = false;
  clip_selection_to_viewport_ = false;
  expanded_rules_.clear();
  rule_index_by_from_id_.clear();
  per_row_stats_.clear();
  for (auto &bounds : viewport_bounds_) bounds.clear();
  chunk_units_.clear();
  selected_positions_.clear();
  cursor_ = 0;
  main_scratch_.clear();
  for (auto &scratch : worker_scratches_) scratch.clear();
  finalized_plan_ = {};
}

void ReplacePlanService::cancel() noexcept {
  clearWorkingState();
  progress_.reset();
  state_ = ReplacePlanState::Cancelled;
}

void ReplacePlanService::buildRuleLookup() {
  expanded_rules_ = RuleModel::expandRuleGroups(request_.groups);
  per_row_stats_.assign(request_.groups.size(), RuleMatchStats{});
  for (size_t r = 0; r < request_.groups.size(); ++r) {
    per_row_stats_[r].row_index = r;
    per_row_stats_[r].source_count = request_.groups[r].sources.size();
  }

  rule_index_by_from_id_.assign(kLookupTableSize, -1);
  // Redux precedence: last rule for from_id wins.
  for (size_t i = 0; i < expanded_rules_.size(); ++i) {
    if (expanded_rules_[i].from_id != 0u) {
      rule_index_by_from_id_[expanded_rules_[i].from_id] = static_cast<int32_t>(i);
    }
  }

  // Exact Redux shadowing: winning non-remove rule with total_prob <= 0 yields 0 hits.
  has_active_rules_ = false;
  for (size_t id = 1u; id < kLookupTableSize; ++id) {
    const int32_t idx = rule_index_by_from_id_[id];
    if (idx < 0) continue;
    const ReplacementRule &rule = expanded_rules_[static_cast<size_t>(idx)];
    if (rule.remove) {
      has_active_rules_ = true;
      continue;
    }
    int64_t total_prob = 0;
    for (const ReplacementTarget &t : rule.targets) {
      if (t.probability > 0) total_prob += std::min<int32_t>(t.probability, kChanceMax);
    }
    if (total_prob <= 0) rule_index_by_from_id_[id] = -1;
    else has_active_rules_ = true;
  }
}

void ReplacePlanService::ensureWorkerPool() {
  if (worker_pool_ != nullptr) return;
  const unsigned hw = std::thread::hardware_concurrency();
  const size_t n = static_cast<size_t>(std::clamp(hw == 0u ? 1u : hw, 1u, 16u));
  worker_pool_ = std::make_unique<WorkerPool>(n);
  worker_scratches_.resize(n);
}

void ReplacePlanService::start(const ReplacePlanJobContext &ctx) {
  clearWorkingState();
  progress_.reset();
  map_ = ctx.map;
  item_store_ = ctx.item_store;
  selection_ = ctx.selection;
  request_ = ctx.request;
  captured_map_mutation_epoch_ = ctx.map_mutation_epoch;
  captured_map_revision_ =
      map_ != nullptr ? static_cast<uint64_t>(map_->getRevision()) : 0ULL;
  plan_seed_ = request_.seed != 0ULL ? request_.seed : generateRandomSeed();

  buildRuleLookup();
  state_ = ReplacePlanState::Running;
  progress_.active = true;
  if (map_ == nullptr || !has_active_rules_) return;

  for (const auto &slice : request_.viewport.floors) {
    if (slice.z < ChunkedMap::FLOOR_MIN || slice.z > ChunkedMap::FLOOR_MAX) continue;
    Domain::ViewportTileBounds norm = slice.bounds;
    if (norm.min_x > norm.max_x) std::swap(norm.min_x, norm.max_x);
    if (norm.min_y > norm.max_y) std::swap(norm.min_y, norm.max_y);
    viewport_bounds_[static_cast<size_t>(slice.z)].push_back(norm);
  }

  if (request_.scope == ReplaceScope::Selection) {
    if (selection_ != nullptr && !selection_->isEmpty()) {
      selected_positions_ = selection_->getSelectedTiles();
      std::sort(selected_positions_.begin(), selected_positions_.end());
    }
    progress_.total_units = selected_positions_.size();
  } else if (request_.scope == ReplaceScope::Viewport) {
    Core::FlatHashSet<uint64_t> seen_chunks;
    std::vector<Chunk *> tmp_chunks;
    for (int16_t z = ChunkedMap::FLOOR_MIN; z <= ChunkedMap::FLOOR_MAX; ++z) {
      for (const auto &b : viewport_bounds_[static_cast<size_t>(z)]) {
        tmp_chunks.clear();
        map_->getVisibleChunks(b.min_x, b.min_y, b.max_x, b.max_y, z, tmp_chunks);
        for (const Chunk *chunk : tmp_chunks) {
          if (!chunk || chunk->isEmpty()) continue;
          const int32_t cx = chunk->world_x >> 5;
          const int32_t cy = chunk->world_y >> 5;
          if (seen_chunks.insert(packChunkKey(cx, cy, z))) {
            chunk_units_.push_back({.cx = cx, .cy = cy, .z = z});
          }
        }
      }
    }
    progress_.total_units = chunk_units_.size();
  } else {
    map_->forEachChunk([this](const Chunk *chunk, int16_t z) {
      if (chunk != nullptr && !chunk->isEmpty()) {
        chunk_units_.push_back(
            {.cx = chunk->world_x >> 5, .cy = chunk->world_y >> 5, .z = z});
      }
    });
    progress_.total_units = chunk_units_.size();
  }
}

void ReplacePlanService::mergeWorkerScratch(WorkerScratch &scratch) {
  if (scratch.tiles.empty()) return;
  if (main_scratch_.tiles.empty()) {
    main_scratch_.tiles.swap(scratch.tiles);
  } else {
    main_scratch_.tiles.reserve(main_scratch_.tiles.size() + scratch.tiles.size());
    main_scratch_.tiles.insert(main_scratch_.tiles.end(),
                               std::make_move_iterator(scratch.tiles.begin()),
                               std::make_move_iterator(scratch.tiles.end()));
  }
  scratch.clear();
}

void ReplacePlanService::stepChunksInline(
    std::chrono::steady_clock::time_point deadline) {
  size_t processed = 0;
  while (cursor_ < chunk_units_.size()) {
    processChunk(chunk_units_[cursor_++], main_scratch_);
    if ((++processed % kInlineChunkClockStride) == 0u &&
        std::chrono::steady_clock::now() >= deadline) {
      break;
    }
  }
}

void ReplacePlanService::stepChunksParallel(
    std::chrono::microseconds budget,
    std::chrono::steady_clock::time_point deadline) {
  ensureWorkerPool();
  const size_t num_workers = worker_pool_->workerCount();
  if (num_workers <= 1u) {
    stepChunksInline(deadline);
    return;
  }

  const size_t total = chunk_units_.size();
  size_t batch_size = num_workers * 8u;
  const size_t max_batch = num_workers * 64u;
  while (cursor_ < total) {
    const size_t count = std::min(total - cursor_, batch_size);
    const size_t batch_begin = cursor_;
    const auto batch_start = std::chrono::steady_clock::now();
    if (count <= kParallelMinChunks) {
      for (size_t i = batch_begin; i < batch_begin + count; ++i) {
        processChunk(chunk_units_[i], main_scratch_);
      }
    } else {
      const size_t active = std::min(num_workers, count);
      worker_pool_->run(active, [&](size_t w) {
        const size_t w_begin = batch_begin + (count * w) / active;
        const size_t w_end = batch_begin + (count * (w + 1u)) / active;
        worker_scratches_[w].clear();
        for (size_t i = w_begin; i < w_end; ++i) {
          processChunk(chunk_units_[i], worker_scratches_[w]);
        }
      });
      for (size_t w = 0; w < active; ++w) mergeWorkerScratch(worker_scratches_[w]);
    }
    cursor_ = batch_begin + count;
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) break;
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::microseconds>(now - batch_start);
    if (elapsed.count() * 8 < budget.count() && batch_size < max_batch) {
      batch_size = std::min(max_batch, batch_size * 2u);
    }
  }
}

bool ReplacePlanService::step(std::chrono::microseconds budget) {
  if (state_ != ReplacePlanState::Running) {
    return state_ == ReplacePlanState::Finished;
  }
  if (map_ == nullptr || progress_.total_units == 0u || !has_active_rules_) {
    finalize();
    return true;
  }

  const auto deadline = std::chrono::steady_clock::now() + budget;
  if (request_.scope == ReplaceScope::Selection) {
    const size_t stride = budget.count() > 0 ? kSelectionClockStride : size_t{1};
    size_t processed = 0;
    while (cursor_ < selected_positions_.size()) {
      const Position &pos = selected_positions_[cursor_++];
      if (clip_selection_to_viewport_ && !isPositionInViewport(pos.x, pos.y, pos.z)) {
        continue;
      }
      if (const Tile *tile = map_->getTile(pos)) {
        if (request_.selection_mode == SelectionTargetMode::SelectedTiles) {
          processTileAll(*tile, main_scratch_);
        } else {
          processSelectionTile(*tile, main_scratch_);
        }
      }
      if ((++processed % stride) == 0u &&
          std::chrono::steady_clock::now() >= deadline) {
        break;
      }
    }
  } else if (budget.count() <= 0) {
    processChunk(chunk_units_[cursor_++], main_scratch_);
  } else if ((chunk_units_.size() - cursor_) <= kParallelMinChunks) {
    stepChunksInline(deadline);
  } else {
    stepChunksParallel(budget, deadline);
  }

  progress_.completed_units = cursor_;
  if (cursor_ >= progress_.total_units) {
    finalize();
    return true;
  }
  return false;
}

ReplacePlan ReplacePlanService::planAll(const ReplacePlanJobContext &ctx) {
  start(ctx);
  while (isActive()) step(std::chrono::milliseconds(50));
  return takePlan();
}

ReplacePlan ReplacePlanService::takePlan() {
  ReplacePlan out = std::move(finalized_plan_);
  finalized_plan_ = {};
  if (state_ == ReplacePlanState::Finished) state_ = ReplacePlanState::Idle;
  return out;
}

bool ReplacePlanService::isPositionInViewport(int32_t x, int32_t y,
                                              int16_t z) const noexcept {
  if (z < ChunkedMap::FLOOR_MIN || z > ChunkedMap::FLOOR_MAX) return false;
  for (const auto &b : viewport_bounds_[static_cast<size_t>(z)]) {
    if (x >= b.min_x && x <= b.max_x && y >= b.min_y && y <= b.max_y) return true;
  }
  return false;
}

void ReplacePlanService::processChunk(const ChunkWorkUnit &unit,
                                      WorkerScratch &scratch) const {
  const Chunk *chunk = map_->getChunk(unit.cx, unit.cy, unit.z);
  if (!chunk || chunk->isEmpty()) return;
  const bool check_vp = (request_.scope == ReplaceScope::Viewport);
  chunk->forEachTile([this, check_vp, &scratch](const Tile *tile) {
    if (!tile) return;
    if (check_vp) {
      const Position &pos = tile->getPosition();
      if (!isPositionInViewport(pos.x, pos.y, pos.z)) return;
    }
    processTileAll(*tile, scratch);
  });
}

void ReplacePlanService::processTileAll(const Tile &tile,
                                        WorkerScratch &scratch) const {
  std::vector<RawItemMatch> matches;
  if (const Item *ground = tile.getGround()) {
    evaluateItemAndSubtree(*ground, ItemLocationKind::Ground,
                           kGroundContainerSentinel, matches, scratch.bfs_queue);
  }
  const auto &items = tile.getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    if (items[i]) {
      evaluateItemAndSubtree(*items[i], ItemLocationKind::Stack, i, matches,
                             scratch.bfs_queue);
    }
  }
  if (!matches.empty()) {
    scratch.tiles.push_back({.pos = tile.getPosition(), .matches = std::move(matches)});
  }
}

void ReplacePlanService::processSelectionTile(const Tile &tile,
                                              WorkerScratch &scratch) const {
  if (!selection_) return;
  const Position &pos = tile.getPosition();
  std::vector<RawItemMatch> matches;
  if (selection_->isGroundSelected(pos)) {
    if (const Item *ground = tile.getGround()) {
      evaluateItemAndSubtree(*ground, ItemLocationKind::Ground,
                             kGroundContainerSentinel, matches, scratch.bfs_queue);
    }
  }
  const auto &items = tile.getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    if (items[i] && selection_->isItemSelected(pos, i)) {
      evaluateItemAndSubtree(*items[i], ItemLocationKind::Stack, i, matches,
                             scratch.bfs_queue);
    }
  }
  if (!matches.empty()) {
    scratch.tiles.push_back({.pos = pos, .matches = std::move(matches)});
  }
}

void ReplacePlanService::tryRecordMatch(
    const Item &item, const PlannedItemTarget &loc,
    std::vector<RawItemMatch> &out_matches) const {
  const uint32_t raw_id = item.getServerId();
  if (raw_id == 0u || raw_id >= rule_index_by_from_id_.size()) return;
  const int32_t rule_idx = rule_index_by_from_id_[raw_id];
  if (rule_idx < 0) return;
  out_matches.push_back(RawItemMatch{
      .location = loc,
      .source_id = static_cast<uint16_t>(raw_id),
      .rule_index = static_cast<uint32_t>(rule_idx),
  });
}

void ReplacePlanService::evaluateItemAndSubtree(
    const Item &root_item, ItemLocationKind root_kind, uint32_t stack_index,
    std::vector<RawItemMatch> &out_matches,
    std::vector<ContainerBfsNode> &bfs_queue) const {
  tryRecordMatch(root_item,
                 PlannedItemTarget{
                     .kind = root_kind,
                     .stack_index = (root_kind == ItemLocationKind::Ground) ? 0u : stack_index,
                     .entity_instance_id = root_item.getInstanceId(),
                 },
                 out_matches);
  if (!root_item.isContainer()) return;

  bfs_queue.clear();
  bfs_queue.push_back({.container = &root_item, .root_stack_index = stack_index});
  for (size_t head = 0; head < bfs_queue.size(); ++head) {
    const Item *container = bfs_queue[head].container;
    const uint32_t root_idx = bfs_queue[head].root_stack_index;
    const uint16_t depth = bfs_queue[head].depth;
    if (!container || depth >= kMaxContainerBfsDepth) continue;

    const auto &children = container->getContainerItems();
    for (uint32_t c = 0; c < static_cast<uint32_t>(children.size()); ++c) {
      const Item *child = children[c].get();
      if (!child) continue;
      std::vector<uint32_t> child_path = bfs_queue[head].path;
      child_path.push_back(c);
      tryRecordMatch(*child,
                     PlannedItemTarget{
                         .kind = ItemLocationKind::ContainerChild,
                         .stack_index = root_idx,
                         .entity_instance_id = child->getInstanceId(),
                         .container_path = child_path,
                     },
                     out_matches);
      if (child->isContainer() && depth + 1u < kMaxContainerBfsDepth) {
        bfs_queue.push_back({.container = child,
                             .root_stack_index = root_idx,
                             .path = std::move(child_path),
                             .depth = static_cast<uint16_t>(depth + 1u)});
      }
    }
  }
}

void ReplacePlanService::finalize() {
  auto &raw_tiles = main_scratch_.tiles;
  std::sort(raw_tiles.begin(), raw_tiles.end(),
            [](const RawTileMatches &a, const RawTileMatches &b) {
              return a.pos < b.pos;
            });

  ReplacePlan plan;
  plan.map_revision = captured_map_revision_;
  plan.map_mutation_epoch = captured_map_mutation_epoch_;
  plan.seed = plan_seed_;
  plan.use_position_hash_rng = request_.use_position_hash_rng;
  plan.scope = request_.scope;
  plan.per_row_stats = per_row_stats_;
  plan.tile_ops.reserve(raw_tiles.size());

  std::mt19937_64 rng(plan_seed_);
  std::uniform_int_distribution<int32_t> dist(1, kChanceMax);

  for (const RawTileMatches &raw_tile : raw_tiles) {
    PlannedTileOps tile_ops{.pos = raw_tile.pos};
    tile_ops.ops.reserve(raw_tile.matches.size());

    for (const RawItemMatch &match : raw_tile.matches) {
      const ReplacementRule &rule = expanded_rules_[match.rule_index];
      ++plan.total_potential_matches;
      if (rule.source_row < plan.per_row_stats.size()) {
        ++plan.per_row_stats[rule.source_row].potential_hits;
      }

      if (rule.remove) {
        tile_ops.ops.push_back({.kind = PlannedOpKind::Remove,
                                .location = match.location,
                                .source_id = match.source_id,
                                .target_id = 0u,
                                .source_row = rule.source_row});
      } else {
        const int32_t roll =
            request_.use_position_hash_rng
                ? rollPositionHash(plan_seed_, raw_tile.pos,
                                   computeItemOrdinal(match.location))
                : dist(rng);
        const uint16_t target_id = selectWeightedTarget(rule, roll);
        if (target_id == 0u) continue;
        tile_ops.ops.push_back(
            {.kind = (rule.action == RuleAction::Add) ? PlannedOpKind::AddToTile
                                                      : PlannedOpKind::Replace,
             .location = match.location,
             .source_id = match.source_id,
             .target_id = target_id,
             .source_row = rule.source_row});
      }
      ++plan.total_planned_ops;
      if (rule.source_row < plan.per_row_stats.size()) {
        ++plan.per_row_stats[rule.source_row].rolled_ops;
      }
    }
    if (!tile_ops.ops.empty()) plan.tile_ops.push_back(std::move(tile_ops));
  }

  finalized_plan_ = std::move(plan);
  progress_.completed_units = progress_.total_units;
  progress_.active = false;
  state_ = ReplacePlanState::Finished;
  raw_tiles.clear();
  main_scratch_.bfs_queue.clear();
  chunk_units_.clear();
  selected_positions_.clear();
}

ReplacePreviewSnapshot
ReplacePlanService::buildPreviewSnapshot(const ReplacePreviewRequest &req) {
  ReplacePreviewSnapshot snapshot;
  snapshot.enabled = true;
  snapshot.rules_epoch = req.rules_epoch;
  snapshot.map_mutation_epoch = req.map_mutation_epoch;
  snapshot.scope = req.scope;
  snapshot.viewport = req.active_viewport;
  if (req.map == nullptr || req.active_viewport.empty()) return snapshot;

  ReplacePlanService planner;
  planner.start(ReplacePlanJobContext{
      .map = req.map,
      .item_store = req.item_store,
      .selection = req.selection,
      .map_mutation_epoch = req.map_mutation_epoch,
      .request = {.groups = req.groups,
                  .scope = (req.scope == ReplaceScope::Selection)
                               ? ReplaceScope::Selection
                               : ReplaceScope::Viewport,
                  .viewport = req.active_viewport,
                  .selection_mode = req.selection_mode,
                  .seed = req.seed,
                  .use_position_hash_rng = true},
  });
  if (req.scope == ReplaceScope::Selection) {
    planner.clip_selection_to_viewport_ = true;
  }
  while (planner.isActive()) planner.step(std::chrono::milliseconds(50));
  const ReplacePlan plan = planner.takePlan();

  snapshot.seed = plan.seed;
  snapshot.map_revision = plan.map_revision;
  snapshot.total_affected_tiles = plan.tile_ops.size();
  if (req.item_store != nullptr && !plan.tile_ops.empty()) {
    snapshot.tile_overrides = ReplacePreviewTileMap::build(
        *req.map, *req.item_store, plan, req.max_override_tiles);
  }
  snapshot.ops.reserve(std::min<size_t>(plan.total_planned_ops, req.max_preview_ops));

  for (const PlannedTileOps &te : plan.tile_ops) {
    for (const PlannedItemOp &op : te.ops) {
      if (snapshot.ops.size() >= req.max_preview_ops) return snapshot;
      bool is_ground = (op.location.kind == ItemLocationKind::Ground);
      if (req.item_store != nullptr && op.target_id != 0u &&
          (op.kind == PlannedOpKind::AddToTile || op.kind == PlannedOpKind::Replace)) {
        if (const Domain::ItemType *t = req.item_store->getItemTypeByServerId(op.target_id)) {
          is_ground = t->isGround();
        }
      }
      snapshot.ops.push_back({.pos = te.pos,
                              .kind = op.kind,
                              .source_id = op.source_id,
                              .target_id = op.target_id,
                              .is_ground = is_ground});
    }
  }
  return snapshot;
}

} // namespace MapEditor::Services::Replace
