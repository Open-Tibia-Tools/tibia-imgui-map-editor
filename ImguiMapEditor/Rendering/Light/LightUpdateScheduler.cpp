#include "Rendering/Light/LightUpdateScheduler.h"

#include "Core/Config.h"
#include "Rendering/Light/LightCompute.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <tuple>
#include <type_traits>

namespace MapEditor::Rendering {

struct LightUpdateScheduler::LightWorkerPool {
  using JobCallback = void (*)(void *, size_t);

  std::vector<std::thread> workers;
  std::mutex mtx;
  std::condition_variable cv_start;
  std::condition_variable cv_done;
  std::atomic<size_t> next_idx{0};
  size_t total_jobs = 0;
  size_t active_workers = 0;
  uint64_t batch_id = 0;
  bool stop = false;
  JobCallback job_fn = nullptr;
  void *job_ctx = nullptr;

  explicit LightWorkerPool(size_t count) {
    workers.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      workers.emplace_back([this]() { workerLoop(); });
    }
  }

  ~LightWorkerPool() {
    {
      std::lock_guard<std::mutex> lk(mtx);
      stop = true;
    }
    cv_start.notify_all();
    for (auto &w : workers) {
      if (w.joinable()) {
        w.join();
      }
    }
  }

  void drain() {
    constexpr size_t kGrain = 4u;
    while (true) {
      const size_t begin = next_idx.fetch_add(kGrain, std::memory_order_relaxed);
      if (begin >= total_jobs) {
        break;
      }
      const size_t end = std::min(begin + kGrain, total_jobs);
      for (size_t i = begin; i < end; ++i) {
        job_fn(job_ctx, i);
      }
    }
  }

  void workerLoop() {
    uint64_t seen = 0;
    while (true) {
      {
        std::unique_lock<std::mutex> lk(mtx);
        cv_start.wait(lk, [&]() { return stop || batch_id != seen; });
        if (stop) {
          return;
        }
        seen = batch_id;
      }
      drain();
      {
        std::lock_guard<std::mutex> lk(mtx);
        if (--active_workers == 0) {
          cv_done.notify_one();
        }
      }
    }
  }

  template <typename Fn> void run(size_t count, Fn &&fn) {
    if (count == 0) {
      return;
    }
    auto *fn_ptr = &fn;
    auto trampoline = [](void *ctx, size_t idx) {
      (*static_cast<std::remove_reference_t<Fn> *>(ctx))(idx);
    };
    runRaw(count, trampoline, fn_ptr);
  }

  void runRaw(size_t count, JobCallback fn, void *ctx) {
    {
      std::lock_guard<std::mutex> lk(mtx);
      job_fn = fn;
      job_ctx = ctx;
      total_jobs = count;
      next_idx.store(0u, std::memory_order_relaxed);
      active_workers = workers.size();
      ++batch_id;
    }
    cv_start.notify_all();
    drain();
    std::unique_lock<std::mutex> lk(mtx);
    cv_done.wait(lk, [&]() { return active_workers == 0; });
    job_fn = nullptr;
    job_ctx = nullptr;
  }
};

LightUpdateScheduler::LightUpdateScheduler(
    const Services::ClientDataService *client_data)
    : client_data_(client_data) {}

LightUpdateScheduler::~LightUpdateScheduler() = default;

void LightUpdateScheduler::reset() noexcept {
  worker_pool_.reset();
  dirty_source_chunks_.clear();
  expanded_dirty_sources_scratch_.clear();
  dirty_source_jobs_scratch_.clear();
  dirty_box_.reset();
  last_chunk_pad_ = 1;
}

void LightUpdateScheduler::clearPending() noexcept {
  dirty_source_chunks_.clear();
  dirty_box_.reset();
}

bool LightUpdateScheduler::queueDirtySource(int32_t cx, int32_t cy,
                                            int16_t floor,
                                            bool lighting_disabled) {
  if (lighting_disabled ||
      dirty_source_chunks_.size() >= MAX_QUEUED_DIRTY_SOURCES) {
    dirty_source_chunks_.clear();
    return false;
  }
  dirty_source_chunks_.push_back(DirtySourceKey{cx, cy, floor});
  return true;
}

std::optional<LightChunkRect>
LightUpdateScheduler::consumeDirtyChunkRect() noexcept {
  std::optional<LightChunkRect> result = dirty_box_;
  dirty_box_.reset();
  return result;
}

void LightUpdateScheduler::markDirtyChunkRect(int32_t min_cx, int32_t min_cy,
                                              int32_t max_cx,
                                              int32_t max_cy) noexcept {
  if (!dirty_box_.has_value()) {
    dirty_box_ = LightChunkRect{min_cx, min_cy, max_cx, max_cy};
    return;
  }
  dirty_box_->min_cx = std::min(dirty_box_->min_cx, min_cx);
  dirty_box_->max_cx = std::max(dirty_box_->max_cx, max_cx);
  dirty_box_->min_cy = std::min(dirty_box_->min_cy, min_cy);
  dirty_box_->max_cy = std::max(dirty_box_->max_cy, max_cy);
}

void LightUpdateScheduler::ensureWorkerPool() {
  if (!worker_pool_) {
    const size_t hw =
        std::max<size_t>(2u, std::thread::hardware_concurrency());
    worker_pool_ = std::make_unique<LightWorkerPool>(
        std::clamp<size_t>(hw / 2u, 2u, 7u));
  }
}

void LightUpdateScheduler::extractSourceJobs(
    std::vector<LightGatherer::ColdSourceJob> &jobs) {
  if (jobs.empty()) {
    return;
  }
  static const Domain::Chunk kEmptyChunk;
  auto runExtract = [&](LightGatherer::ColdSourceJob &job) {
    const Domain::Chunk &src = job.chunk ? *job.chunk : kEmptyChunk;
    LightGatherer::extractChunkData(src, client_data_, job.floor, job.sources,
                                    job.shade_mask, job.has_any_shade,
                                    job.max_radius, job.chunk_above);
  };
  if (jobs.size() >= 16u) {
    ensureWorkerPool();
    worker_pool_->run(jobs.size(), [&](size_t i) { runExtract(jobs[i]); });
  } else {
    for (auto &job : jobs) {
      runExtract(job);
    }
  }
}

void LightUpdateScheduler::computeColdChunks(
    const Domain::ChunkedMap &map, LightGatherer &gatherer, LightCache &cache,
    std::span<const std::pair<int32_t, int32_t>> cold_coords,
    int current_floor, int start_floor, int end_floor,
    const Domain::LightConfig &config) {
  if (cold_coords.empty()) {
    return;
  }

  int32_t min_cx = cold_coords[0].first;
  int32_t max_cx = min_cx;
  int32_t min_cy = cold_coords[0].second;
  int32_t max_cy = min_cy;
  for (const auto &[cx, cy] : cold_coords) {
    min_cx = std::min(min_cx, cx);
    max_cx = std::max(max_cx, cx);
    min_cy = std::min(min_cy, cy);
    max_cy = std::max(max_cy, cy);
  }

  // 1. Scan each cold chunk (and dynamic neighbor pad) at most once via
  // source_cache_, collecting lights (items + creatures) and shade masks.
  gatherer.collectColdSourceJobs(
      map, min_cx, min_cy, max_cx, max_cy, current_floor,
      static_cast<int16_t>(start_floor), static_cast<int16_t>(end_floor),
      source_jobs_scratch_);

  if (!source_jobs_scratch_.empty()) {
    extractSourceJobs(source_jobs_scratch_);
    for (auto &job : source_jobs_scratch_) {
      (void)gatherer.commitSourceJobAndDiff(job);
    }
  }

  last_chunk_pad_ = gatherer.getChunkPad(current_floor,
                                         static_cast<int16_t>(start_floor),
                                         static_cast<int16_t>(end_floor));

  // 2. Compute cold light grids (source_cache_ is strictly immutable here)
  const size_t n = cold_coords.size();
  grid_jobs_scratch_.resize(n);
  for (size_t i = 0; i < n; ++i) {
    grid_jobs_scratch_[i].cx = cold_coords[i].first;
    grid_jobs_scratch_[i].cy = cold_coords[i].second;
  }

  auto computeOne = [&](size_t i) {
    auto &job = grid_jobs_scratch_[i];
    gatherer.gatherLayersForChunkFromCache(
        job.cx, job.cy, current_floor, static_cast<int16_t>(start_floor),
        static_cast<int16_t>(end_floor), job.layers);
    computeChunkLightLayers(job.grid, job.layers, config, job.cx, job.cy);
  };

  if (n >= 8u) {
    ensureWorkerPool();
    worker_pool_->run(n, computeOne);
  } else {
    for (size_t i = 0; i < n; ++i) {
      computeOne(i);
    }
  }

  // 3. Commit computed grids into LRU LightCache on main thread
  const int16_t cur_z = static_cast<int16_t>(current_floor);
  for (size_t i = 0; i < n; ++i) {
    const auto &job = grid_jobs_scratch_[i];
    CachedLightGrid *dst = cache.getOrCreateGrid(job.cx, job.cy, cur_z);
    if (!dst) {
      continue;
    }
    dst->pixels = job.grid.pixels;
    dst->uniform_ambient = job.grid.uniform_ambient;
    dst->is_valid = true;
  }
}

void LightUpdateScheduler::expandAndDeduplicateDirtySources(
    LightGatherer &gatherer, int start_floor, int end_floor) {
  constexpr int16_t kGroundLayer =
      static_cast<int16_t>(Config::Map::GROUND_LAYER);

  expanded_dirty_sources_scratch_.clear();
  for (const DirtySourceKey &k : dirty_source_chunks_) {
    if (k.floor < 0) {
      for (int z = start_floor; z >= end_floor; --z) {
        expanded_dirty_sources_scratch_.push_back(
            DirtySourceKey{k.cx, k.cy, static_cast<int16_t>(z)});
      }
      continue;
    }

    const bool in_range = (k.floor >= end_floor && k.floor <= start_floor);
    if (in_range) {
      expanded_dirty_sources_scratch_.push_back(k);
    } else {
      gatherer.eraseCachedChunk(k.cx, k.cy, k.floor);
    }

    // Floor 7 translucent tiles emit intensity-1 light onto floor 8
    // (GROUND_LAYER + 1), tracked via above_content_version in LightGatherer.
    if (k.floor == kGroundLayer) {
      const int16_t below = static_cast<int16_t>(kGroundLayer + 1);
      if (below >= end_floor && below <= start_floor) {
        expanded_dirty_sources_scratch_.push_back(
            DirtySourceKey{k.cx, k.cy, below});
      } else {
        gatherer.eraseCachedChunk(k.cx, k.cy, below);
      }
    }
  }
  dirty_source_chunks_.clear();

  if (expanded_dirty_sources_scratch_.empty()) {
    return;
  }

  auto keyLess = [](const DirtySourceKey &a,
                    const DirtySourceKey &b) noexcept {
    return std::tie(a.floor, a.cy, a.cx) < std::tie(b.floor, b.cy, b.cx);
  };
  auto keyEq = [](const DirtySourceKey &a, const DirtySourceKey &b) noexcept {
    return a.cx == b.cx && a.cy == b.cy && a.floor == b.floor;
  };
  std::sort(expanded_dirty_sources_scratch_.begin(),
            expanded_dirty_sources_scratch_.end(), keyLess);
  expanded_dirty_sources_scratch_.erase(
      std::unique(expanded_dirty_sources_scratch_.begin(),
                  expanded_dirty_sources_scratch_.end(), keyEq),
      expanded_dirty_sources_scratch_.end());
}

void LightUpdateScheduler::collectDirtySourceJobs(
    const Domain::ChunkedMap &map, LightGatherer &gatherer, LightCache &cache,
    const LightChunkRect &tex_window, int32_t window_pad, int current_floor) {
  constexpr int16_t kGroundLayer =
      static_cast<int16_t>(Config::Map::GROUND_LAYER);
  const int32_t win_min_cx = tex_window.min_cx - window_pad;
  const int32_t win_max_cx = tex_window.max_cx + window_pad;
  const int32_t win_min_cy = tex_window.min_cy - window_pad;
  const int32_t win_max_cy = tex_window.max_cy + window_pad;
  const int16_t cur_z = static_cast<int16_t>(current_floor);

  dirty_source_jobs_scratch_.clear();
  for (const DirtySourceKey &k : expanded_dirty_sources_scratch_) {
    if (k.cx < win_min_cx || k.cx > win_max_cx || k.cy < win_min_cy ||
        k.cy > win_max_cy) {
      gatherer.eraseCachedChunk(k.cx, k.cy, k.floor);
      cache.invalidateRegion(k.cx - window_pad, k.cy - window_pad,
                             k.cx + window_pad, k.cy + window_pad, cur_z);
      continue;
    }

    const Domain::Chunk *chunk = map.getChunk(k.cx, k.cy, k.floor);
    const Domain::Chunk *chunk_above =
        (k.floor == kGroundLayer + 1) ? map.getChunk(k.cx, k.cy, kGroundLayer)
                                      : nullptr;
    const Domain::Chunk *eff_chunk =
        (chunk && !chunk->isEmpty()) ? chunk : nullptr;
    const Domain::Chunk *eff_above =
        (chunk_above && !chunk_above->isEmpty()) ? chunk_above : nullptr;
    const uint32_t above_ver = eff_above ? eff_above->getContentVersion() : 0u;
    dirty_source_jobs_scratch_.push_back(LightGatherer::ColdSourceJob{
        k.cx, k.cy, k.floor, eff_chunk, eff_above, above_ver, {}, {}, false,
        0});
  }
}

void LightUpdateScheduler::commitDirtySourceDiffs(LightGatherer &gatherer,
                                                  LightCache &cache,
                                                  int current_floor,
                                                  int start_floor) {
  const int16_t cur_z = static_cast<int16_t>(current_floor);
  for (auto &job : dirty_source_jobs_scratch_) {
    const LightGatherer::SourceDiffResult diff =
        gatherer.commitSourceJobAndDiff(job);
    // Shade masks only reset light accumulated from lower layers (layer_idx > 0,
    // i.e., job.floor < start_floor). Changes on the bottommost layer cannot
    // occlude anything below it.
    const bool shade_affects_output =
        diff.shade_changed && (job.floor < start_floor);
    if (!diff.sources_changed && !shade_affects_output) {
      continue;
    }

    const int32_t floor_off =
        LightGatherer::floorOffsetTiles(current_floor, job.floor);
    const int32_t radius =
        diff.sources_changed ? static_cast<int32_t>(diff.affected_radius) : 0;
    const int32_t d_min_cx = (job.cx * 32 - floor_off - radius) >> 5;
    const int32_t d_max_cx = (job.cx * 32 + 31 - floor_off + radius) >> 5;
    const int32_t d_min_cy = (job.cy * 32 - floor_off - radius) >> 5;
    const int32_t d_max_cy = (job.cy * 32 + 31 - floor_off + radius) >> 5;

    cache.invalidateRegion(d_min_cx, d_min_cy, d_max_cx, d_max_cy, cur_z);
    markDirtyChunkRect(d_min_cx, d_min_cy, d_max_cx, d_max_cy);
  }
}

void LightUpdateScheduler::resolveDirtySourceChunks(
    const Domain::ChunkedMap &map, LightGatherer &gatherer, LightCache &cache,
    const LightChunkRect &tex_window, int current_floor, int start_floor,
    int end_floor) {
  if (dirty_source_chunks_.empty()) {
    return;
  }

  expandAndDeduplicateDirtySources(gatherer, start_floor, end_floor);
  if (expanded_dirty_sources_scratch_.empty()) {
    return;
  }

  const int32_t window_pad = std::max(1, last_chunk_pad_);
  collectDirtySourceJobs(map, gatherer, cache, tex_window, window_pad,
                         current_floor);
  if (dirty_source_jobs_scratch_.empty()) {
    return;
  }

  extractSourceJobs(dirty_source_jobs_scratch_);
  commitDirtySourceDiffs(gatherer, cache, current_floor, start_floor);

  last_chunk_pad_ = gatherer.getChunkPad(current_floor,
                                         static_cast<int16_t>(start_floor),
                                         static_cast<int16_t>(end_floor));
}

void LightUpdateScheduler::flushDirtySourcesBeforeFullRebuild(
    LightGatherer &gatherer, LightCache &cache, int current_floor,
    int start_floor, int end_floor) {
  if (dirty_source_chunks_.empty()) {
    return;
  }
  constexpr int16_t kGroundLayer =
      static_cast<int16_t>(Config::Map::GROUND_LAYER);
  const int32_t pad = std::max(1, last_chunk_pad_);
  const int16_t cur_z = static_cast<int16_t>(current_floor);
  for (const DirtySourceKey &k : dirty_source_chunks_) {
    if (k.floor < 0) {
      for (int z = start_floor; z >= end_floor; --z) {
        gatherer.eraseCachedChunk(k.cx, k.cy, static_cast<int16_t>(z));
      }
    } else {
      gatherer.eraseCachedChunk(k.cx, k.cy, k.floor);
      if (k.floor == kGroundLayer) {
        gatherer.eraseCachedChunk(k.cx, k.cy,
                                  static_cast<int16_t>(kGroundLayer + 1));
      }
    }
    cache.invalidateRegion(k.cx - pad, k.cy - pad, k.cx + pad, k.cy + pad,
                           cur_z);
  }
  dirty_source_chunks_.clear();
}

} // namespace MapEditor::Rendering
