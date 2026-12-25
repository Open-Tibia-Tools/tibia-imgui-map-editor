#include "Rendering/Light/LightCompute.h"
#include "Rendering/Light/LightManager.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <mutex>
#include <thread>
#include <utility>

namespace MapEditor {
namespace Rendering {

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

LightManager::LightManager(Services::ClientDataService *client_data,
                           std::filesystem::path shader_directory)
    : client_data_(client_data),
      shader_directory_(std::move(shader_directory)) {}

LightManager::~LightManager() = default;

void LightManager::ensureWorkerPool() {
  if (!worker_pool_) {
    const size_t hw = std::max<size_t>(2u, std::thread::hardware_concurrency());
    worker_pool_ = std::make_unique<LightWorkerPool>(
        std::clamp<size_t>(hw / 2u, 2u, 7u));
  }
}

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
    gatherer_->commitSourceJobs(source_jobs_scratch_);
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

void LightManager::applyOverlay(int viewport_width, int viewport_height,
                                float camera_x, float camera_y, float zoom) {
  const float world_x = static_cast<float>(tex_start_x_) * 32.0f;
  const float world_y = static_cast<float>(tex_start_y_) * 32.0f;
  const float screen_x =
      (world_x - camera_x * 32.0f) * zoom + viewport_width / 2.0f;
  const float screen_y =
      (world_y - camera_y * 32.0f) * zoom + viewport_height / 2.0f;
  const float screen_w = static_cast<float>(tex_w_) * 32.0f * zoom;
  const float screen_h = static_cast<float>(tex_h_) * 32.0f * zoom;

  overlay_->apply(texture_->getTextureId(),
                  glm::vec4(screen_x, screen_y, screen_w, screen_h),
                  glm::vec2(viewport_width, viewport_height),
                  texture_->getUvScale(), texture_->getUvMin(),
                  texture_->getUvMax());
}

} // namespace Rendering
} // namespace MapEditor
