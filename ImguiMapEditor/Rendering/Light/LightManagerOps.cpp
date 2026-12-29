#include "Core/Config.h"
#include "Rendering/Light/LightCompute.h"
#include "Rendering/Light/LightManager.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <tuple>
#include <utility>

namespace MapEditor::Rendering {

struct LightManager::LightWorkerPool {
  std::vector<std::thread> workers;
  std::mutex mtx;
  std::condition_variable cv_start;
  std::condition_variable cv_done;
  std::atomic<size_t> next_idx{0};
  size_t total_jobs = 0;
  size_t active_workers = 0;
  uint64_t batch_id = 0;
  bool stop = false;
  std::function<void(size_t)> job_fn;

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
        job_fn(i);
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

  void run(size_t count, std::function<void(size_t)> fn) {
    if (count == 0) {
      return;
    }
    {
      std::lock_guard<std::mutex> lk(mtx);
      job_fn = std::move(fn);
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
  }
};

LightManager::LightManager(Services::ClientDataService *client_data)
    : client_data_(client_data) {}

LightManager::~LightManager() = default;

void LightManager::ensureWorkerPool() {
  if (!worker_pool_) {
    const size_t hw = std::max<size_t>(2u, std::thread::hardware_concurrency());
    worker_pool_ = std::make_unique<LightWorkerPool>(
        std::clamp<size_t>(hw / 2u, 2u, 7u));
  }
}

void LightManager::resetWorkerPool() noexcept { worker_pool_.reset(); }

void LightManager::prepareSourcesAndComputeChunks(
    const Domain::ChunkedMap &map,
    const std::vector<std::pair<int32_t, int32_t>> &cold_coords,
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
  gatherer_->collectColdSourceJobs(
      map, min_cx, min_cy, max_cx, max_cy, current_floor,
      static_cast<int16_t>(start_floor), static_cast<int16_t>(end_floor),
      source_jobs_scratch_);

  if (!source_jobs_scratch_.empty()) {
    static const Domain::Chunk kEmptyChunk;
    auto runExtract = [&](LightGatherer::ColdSourceJob &job) {
      const Domain::Chunk &src = job.chunk ? *job.chunk : kEmptyChunk;
      LightGatherer::extractChunkData(src, client_data_, job.floor,
                                      job.sources, job.shade_mask,
                                      job.has_any_shade, job.max_radius,
                                      job.chunk_above);
    };
    if (source_jobs_scratch_.size() >= 16u) {
      ensureWorkerPool();
      worker_pool_->run(source_jobs_scratch_.size(), [&](size_t i) {
        runExtract(source_jobs_scratch_[i]);
      });
    } else {
      for (auto &job : source_jobs_scratch_) {
        runExtract(job);
      }
    }
    for (auto &job : source_jobs_scratch_) {
      (void)gatherer_->commitSourceJobAndDiff(job);
    }
  }

  last_chunk_pad_ = gatherer_->getChunkPad(
      current_floor, static_cast<int16_t>(start_floor),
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
    gatherer_->gatherLayersForChunkFromCache(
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
  for (size_t i = 0; i < n; ++i) {
    auto &job = grid_jobs_scratch_[i];
    CachedLightGrid *dst = cache_->getOrCreateGrid(
        job.cx, job.cy, static_cast<int16_t>(current_floor));
    if (!dst) {
      continue;
    }
    dst->pixels = job.grid.pixels;
    dst->uniform_ambient = job.grid.uniform_ambient;
    dst->is_valid = true;
  }
}

void LightManager::resolveDirtySourceChunks(const Domain::ChunkedMap &map,
                                            int current_floor, int start_floor,
                                            int end_floor) {
  if (dirty_source_chunks_.empty() || !gatherer_ || !cache_) {
    dirty_source_chunks_.clear();
    return;
  }

  constexpr int16_t kGroundLayer =
      static_cast<int16_t>(Config::Map::GROUND_LAYER);
  const int32_t window_pad = std::max(1, last_chunk_pad_);
  const int32_t win_min_cx = tex_chunk_start_x_ - window_pad;
  const int32_t win_max_cx = tex_chunk_end_x_ + window_pad;
  const int32_t win_min_cy = tex_chunk_start_y_ - window_pad;
  const int32_t win_max_cy = tex_chunk_end_y_ + window_pad;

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
      gatherer_->eraseCachedChunk(k.cx, k.cy, k.floor);
    }

    // Floor 7 translucent tiles emit intensity-1 light onto floor 8
    // (GROUND_LAYER + 1), tracked via above_content_version in LightGatherer.
    if (k.floor == kGroundLayer) {
      const int16_t below = static_cast<int16_t>(kGroundLayer + 1);
      if (below >= end_floor && below <= start_floor) {
        expanded_dirty_sources_scratch_.push_back(
            DirtySourceKey{k.cx, k.cy, below});
      } else {
        gatherer_->eraseCachedChunk(k.cx, k.cy, below);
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

  dirty_source_jobs_scratch_.clear();
  for (const DirtySourceKey &k : expanded_dirty_sources_scratch_) {
    if (k.cx < win_min_cx || k.cx > win_max_cx || k.cy < win_min_cy ||
        k.cy > win_max_cy) {
      gatherer_->eraseCachedChunk(k.cx, k.cy, k.floor);
      cache_->invalidateRegion(k.cx - window_pad, k.cy - window_pad,
                               k.cx + window_pad, k.cy + window_pad,
                               static_cast<int16_t>(current_floor));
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

  if (dirty_source_jobs_scratch_.empty()) {
    return;
  }

  static const Domain::Chunk kEmptyChunk;
  auto runExtract = [&](LightGatherer::ColdSourceJob &job) {
    const Domain::Chunk &src = job.chunk ? *job.chunk : kEmptyChunk;
    LightGatherer::extractChunkData(src, client_data_, job.floor, job.sources,
                                    job.shade_mask, job.has_any_shade,
                                    job.max_radius, job.chunk_above);
  };
  if (dirty_source_jobs_scratch_.size() >= 16u) {
    ensureWorkerPool();
    worker_pool_->run(dirty_source_jobs_scratch_.size(),
                      [&](size_t i) { runExtract(dirty_source_jobs_scratch_[i]); });
  } else {
    for (auto &job : dirty_source_jobs_scratch_) {
      runExtract(job);
    }
  }

  for (auto &job : dirty_source_jobs_scratch_) {
    const LightGatherer::SourceDiffResult diff =
        gatherer_->commitSourceJobAndDiff(job);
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

    cache_->invalidateRegion(d_min_cx, d_min_cy, d_max_cx, d_max_cy,
                             static_cast<int16_t>(current_floor));
    markDirtyChunkRect(d_min_cx, d_min_cy, d_max_cx, d_max_cy);
  }

  last_chunk_pad_ = gatherer_->getChunkPad(
      current_floor, static_cast<int16_t>(start_floor),
      static_cast<int16_t>(end_floor));
}

void LightManager::flushDirtySourcesBeforeFullRebuild(int current_floor,
                                                      int start_floor,
                                                      int end_floor) {
  if (dirty_source_chunks_.empty()) {
    return;
  }
  if (gatherer_) {
    constexpr int16_t kGroundLayer =
        static_cast<int16_t>(Config::Map::GROUND_LAYER);
    const int32_t pad = std::max(1, last_chunk_pad_);
    const int16_t cur_z = static_cast<int16_t>(current_floor);
    for (const DirtySourceKey &k : dirty_source_chunks_) {
      if (k.floor < 0) {
        for (int z = start_floor; z >= end_floor; --z) {
          gatherer_->eraseCachedChunk(k.cx, k.cy, static_cast<int16_t>(z));
        }
      } else {
        gatherer_->eraseCachedChunk(k.cx, k.cy, k.floor);
        if (k.floor == kGroundLayer) {
          gatherer_->eraseCachedChunk(k.cx, k.cy,
                                      static_cast<int16_t>(kGroundLayer + 1));
        }
      }
      if (cache_) {
        cache_->invalidateRegion(k.cx - pad, k.cy - pad, k.cx + pad,
                                 k.cy + pad, cur_z);
      }
    }
  }
  dirty_source_chunks_.clear();
}

void LightManager::copyChunkToBuffer(const CachedLightGrid &grid, int32_t cx,
                                     int32_t cy, int32_t base_cx,
                                     int32_t base_cy, int dst_width_tiles,
                                     std::vector<uint8_t> &dst) const {
  const int dst_x = (cx - base_cx) * 32;
  const int dst_y = (cy - base_cy) * 32;
  const uint8_t *src_bytes =
      reinterpret_cast<const uint8_t *>(grid.pixels.data());
  constexpr size_t kRowBytes = 32u * 4u;
  for (int row = 0; row < 32; ++row) {
    const size_t dst_off =
        (static_cast<size_t>(dst_y + row) * dst_width_tiles + dst_x) * 4u;
    std::memcpy(dst.data() + dst_off,
                src_bytes + static_cast<size_t>(row) * kRowBytes, kRowBytes);
  }
}

} // namespace MapEditor::Rendering
