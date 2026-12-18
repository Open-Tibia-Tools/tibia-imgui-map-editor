#include "LightManager.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <spdlog/spdlog.h>
#include <thread>

namespace MapEditor {
namespace Rendering {

namespace {

constexpr int GROUND_LAYER = 7;
constexpr int MAX_LIGHT_TEX_DIM = 4096;

} // namespace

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

bool LightManager::initialize() {
  cache_ = std::make_unique<LightCache>();
  texture_ = std::make_unique<LightTexture>();
  overlay_ = std::make_unique<LightOverlay>();
  gatherer_ = std::make_unique<LightGatherer>();

  if (!texture_->initialize()) {
    spdlog::error("LightManager: Failed to initialize texture");
    return false;
  }
  if (!overlay_->initialize()) {
    spdlog::error("LightManager: Failed to initialize overlay");
    return false;
  }
  return true;
}

void LightManager::markDirtyChunkBox(int32_t cx, int32_t cy) {
  if (!has_dirty_chunks_) {
    dirty_min_cx_ = cx - 1;
    dirty_max_cx_ = cx + 1;
    dirty_min_cy_ = cy - 1;
    dirty_max_cy_ = cy + 1;
    has_dirty_chunks_ = true;
  } else {
    dirty_min_cx_ = std::min(dirty_min_cx_, cx - 1);
    dirty_max_cx_ = std::max(dirty_max_cx_, cx + 1);
    dirty_min_cy_ = std::min(dirty_min_cy_, cy - 1);
    dirty_max_cy_ = std::max(dirty_max_cy_, cy + 1);
  }
}

void LightManager::invalidateChunk(int32_t cx, int32_t cy, int16_t floor) {
  if (cache_) {
    int16_t z_min = 0;
    int16_t z_max = 15;
    if (floor >= 0) {
      if (floor <= GROUND_LAYER) {
        z_min = 0;
        z_max = GROUND_LAYER;
      } else {
        z_min = static_cast<int16_t>(std::max(8, floor - 2));
        z_max = static_cast<int16_t>(std::min(15, floor + 2));
      }
    }
    for (int16_t z = z_min; z <= z_max; ++z) {
      cache_->invalidateRegion(cx - 1, cy - 1, cx + 1, cy + 1, z);
    }
    if (last_floor_ < 0 || (last_floor_ >= z_min && last_floor_ <= z_max)) {
      markDirtyChunkBox(cx, cy);
    }
  } else {
    force_update_ = true;
  }
}

void LightManager::invalidateTile(int32_t x, int32_t y) {
  invalidateChunk(x >> 5, y >> 5, -1);
}

void LightManager::invalidateAll() {
  tex_valid_ = false;
  force_update_ = true;
  has_dirty_chunks_ = false;
  dirty_min_cx_ = 0;
  dirty_max_cx_ = -1;
  dirty_min_cy_ = 0;
  dirty_max_cy_ = -1;
  if (cache_) {
    cache_->clear();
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

  auto ensurePool = [&]() {
    if (!worker_pool_) {
      const size_t hw = std::max<size_t>(2u, std::thread::hardware_concurrency());
      worker_pool_ = std::make_unique<LightWorkerPool>(
          std::clamp<size_t>(hw / 2u, 2u, 7u));
    }
  };

  // 1. Scan each cold chunk (and neighbors) at most once via source_cache_
  gatherer_->collectColdSourceJobs(
      map, min_cx, min_cy, max_cx, max_cy, static_cast<int16_t>(start_floor),
      static_cast<int16_t>(end_floor), source_jobs_scratch_);

  if (!source_jobs_scratch_.empty()) {
    if (source_jobs_scratch_.size() >= 16u) {
      ensurePool();
      worker_pool_->run(source_jobs_scratch_.size(), [&](size_t i) {
        auto &job = source_jobs_scratch_[i];
        LightGatherer::extractChunkLights(*job.chunk, client_data_, job.floor,
                                          job.sources);
      });
    } else {
      for (auto &job : source_jobs_scratch_) {
        LightGatherer::extractChunkLights(*job.chunk, client_data_, job.floor,
                                          job.sources);
      }
    }
    gatherer_->commitSourceJobs(source_jobs_scratch_);
  }

  // 2. Compute cold light grids (source_cache_ is strictly immutable here)
  const size_t n = cold_coords.size();
  grid_jobs_scratch_.resize(n);
  for (size_t i = 0; i < n; ++i) {
    grid_jobs_scratch_[i].cx = cold_coords[i].first;
    grid_jobs_scratch_[i].cy = cold_coords[i].second;
  }

  auto computeOne = [&](size_t i) {
    auto &job = grid_jobs_scratch_[i];
    gatherer_->gatherForChunkFromCache(job.cx, job.cy,
                                       static_cast<int16_t>(start_floor),
                                       static_cast<int16_t>(end_floor),
                                       job.lights);
    computeChunkLight(job.grid, job.lights, config, job.cx, job.cy);
  };

  if (n >= 8u) {
    ensurePool();
    worker_pool_->run(n, computeOne);
  } else {
    for (size_t i = 0; i < n; ++i) {
      computeOne(i);
    }
  }

  // 3. Commit computed grids into LRU LightCache on main thread
  for (size_t i = 0; i < n; ++i) {
    auto &job = grid_jobs_scratch_[i];
    CachedLightGrid *dst =
        cache_->getOrCreateGrid(job.cx, job.cy, static_cast<int16_t>(current_floor));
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
    std::memcpy(dst.data() + dst_off, src_bytes + static_cast<size_t>(row) * kRowBytes,
                kRowBytes);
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

void LightManager::render(const Domain::ChunkedMap &map, int viewport_width,
                          int viewport_height, float camera_x, float camera_y,
                          float zoom, int current_floor, int start_floor,
                          int end_floor, const Domain::LightConfig &config) {
  if (!config.enabled || !cache_ || !texture_ || !overlay_ || !gatherer_) {
    return;
  }

  const float tiles_x = viewport_width / (32.0f * zoom);
  const float tiles_y = viewport_height / (32.0f * zoom);
  const int req_start_x = static_cast<int>(std::floor(camera_x - tiles_x / 2)) - 1;
  const int req_end_x = static_cast<int>(std::ceil(camera_x + tiles_x / 2)) + 2;
  const int req_start_y = static_cast<int>(std::floor(camera_y - tiles_y / 2)) - 1;
  const int req_end_y = static_cast<int>(std::ceil(camera_y + tiles_y / 2)) + 2;
  if (req_end_x <= req_start_x || req_end_y <= req_start_y) {
    return;
  }

  const bool floor_or_config_changed =
      current_floor != last_floor_ || start_floor != last_start_floor_ ||
      end_floor != last_end_floor_ ||
      config.ambient_color != last_config_.ambient_color ||
      config.ambient_level != last_config_.ambient_level ||
      config.enabled != last_config_.enabled;

  const bool fits_in_tex =
      tex_valid_ && req_start_x >= tex_start_x_ &&
      req_end_x <= tex_start_x_ + tex_w_ && req_start_y >= tex_start_y_ &&
      req_end_y <= tex_start_y_ + tex_h_;

  // Path 1: Fast hit (steady, pan within 32-tile overscan, or zoom-in)
  if (fits_in_tex && !floor_or_config_changed && !force_update_ &&
      !has_dirty_chunks_) {
    applyOverlay(viewport_width, viewport_height, camera_x, camera_y, zoom);
    return;
  }

  // Path 2: Dirty sub-rect update (brush edits / undo / redo)
  if (fits_in_tex && !floor_or_config_changed && !force_update_ &&
      has_dirty_chunks_) {
    const int32_t sub_cmin_x = std::max(dirty_min_cx_, tex_chunk_start_x_);
    const int32_t sub_cmax_x = std::min(dirty_max_cx_, tex_chunk_end_x_);
    const int32_t sub_cmin_y = std::max(dirty_min_cy_, tex_chunk_start_y_);
    const int32_t sub_cmax_y = std::min(dirty_max_cy_, tex_chunk_end_y_);
    has_dirty_chunks_ = false;
    dirty_min_cx_ = 0;
    dirty_max_cx_ = -1;
    dirty_min_cy_ = 0;
    dirty_max_cy_ = -1;

    if (sub_cmin_x <= sub_cmax_x && sub_cmin_y <= sub_cmax_y) {
      cold_coords_scratch_.clear();
      for (int32_t cy = sub_cmin_y; cy <= sub_cmax_y; ++cy) {
        for (int32_t cx = sub_cmin_x; cx <= sub_cmax_x; ++cx) {
          if (!cache_->getGrid(cx, cy, static_cast<int16_t>(current_floor))) {
            cold_coords_scratch_.emplace_back(cx, cy);
          }
        }
      }
      prepareSourcesAndComputeChunks(map, cold_coords_scratch_, current_floor,
                                     start_floor, end_floor, config);

      const int sub_w = (sub_cmax_x - sub_cmin_x + 1) * 32;
      const int sub_h = (sub_cmax_y - sub_cmin_y + 1) * 32;
      const size_t sub_bytes =
          static_cast<size_t>(sub_w) * static_cast<size_t>(sub_h) * 4u;
      if (subrect_scratch_.size() < sub_bytes) {
        subrect_scratch_.resize(sub_bytes);
      }

      for (int32_t cy = sub_cmin_y; cy <= sub_cmax_y; ++cy) {
        for (int32_t cx = sub_cmin_x; cx <= sub_cmax_x; ++cx) {
          const CachedLightGrid *g =
              cache_->getGrid(cx, cy, static_cast<int16_t>(current_floor));
          if (!g) {
            continue;
          }
          copyChunkToBuffer(*g, cx, cy, tex_chunk_start_x_, tex_chunk_start_y_,
                            tex_w_, viewport_buffer_);
          copyChunkToBuffer(*g, cx, cy, sub_cmin_x, sub_cmin_y, sub_w,
                            subrect_scratch_);
        }
      }

      texture_->uploadSubRect(subrect_scratch_.data(),
                              (sub_cmin_x - tex_chunk_start_x_) * 32,
                              (sub_cmin_y - tex_chunk_start_y_) * 32, sub_w,
                              sub_h);
    }

    applyOverlay(viewport_width, viewport_height, camera_x, camera_y, zoom);
    return;
  }

  // Path 3: Chunk-aligned overscan window rebuild
  const int32_t req_cmin_x = req_start_x >> 5;
  const int32_t req_cmax_x = (req_end_x - 1) >> 5;
  const int32_t req_cmin_y = req_start_y >> 5;
  const int32_t req_cmax_y = (req_end_y - 1) >> 5;
  const int base_chunks_x = req_cmax_x - req_cmin_x + 1;
  const int base_chunks_y = req_cmax_y - req_cmin_y + 1;
  const int margin = ((base_chunks_x + 2) * 32 <= MAX_LIGHT_TEX_DIM &&
                      (base_chunks_y + 2) * 32 <= MAX_LIGHT_TEX_DIM)
                         ? 1
                         : 0;

  tex_chunk_start_x_ = req_cmin_x - margin;
  tex_chunk_end_x_ = req_cmax_x + margin;
  tex_chunk_start_y_ = req_cmin_y - margin;
  tex_chunk_end_y_ = req_cmax_y + margin;
  tex_start_x_ = tex_chunk_start_x_ * 32;
  tex_start_y_ = tex_chunk_start_y_ * 32;
  tex_w_ = (tex_chunk_end_x_ - tex_chunk_start_x_ + 1) * 32;
  tex_h_ = (tex_chunk_end_y_ - tex_chunk_start_y_ + 1) * 32;

  last_floor_ = current_floor;
  last_start_floor_ = start_floor;
  last_end_floor_ = end_floor;
  last_config_ = config;
  force_update_ = false;
  has_dirty_chunks_ = false;
  dirty_min_cx_ = 0;
  dirty_max_cx_ = -1;
  dirty_min_cy_ = 0;
  dirty_max_cy_ = -1;

  const size_t required_size =
      static_cast<size_t>(tex_w_) * static_cast<size_t>(tex_h_) * 4u;
  if (viewport_buffer_.size() < required_size) {
    viewport_buffer_.resize(required_size);
  }

  cold_coords_scratch_.clear();
  for (int32_t cy = tex_chunk_start_y_; cy <= tex_chunk_end_y_; ++cy) {
    for (int32_t cx = tex_chunk_start_x_; cx <= tex_chunk_end_x_; ++cx) {
      if (!cache_->getGrid(cx, cy, static_cast<int16_t>(current_floor))) {
        cold_coords_scratch_.emplace_back(cx, cy);
      }
    }
  }

  prepareSourcesAndComputeChunks(map, cold_coords_scratch_, current_floor,
                                 start_floor, end_floor, config);

  for (int32_t cy = tex_chunk_start_y_; cy <= tex_chunk_end_y_; ++cy) {
    for (int32_t cx = tex_chunk_start_x_; cx <= tex_chunk_end_x_; ++cx) {
      if (const CachedLightGrid *g =
              cache_->getGrid(cx, cy, static_cast<int16_t>(current_floor))) {
        copyChunkToBuffer(*g, cx, cy, tex_chunk_start_x_, tex_chunk_start_y_,
                          tex_w_, viewport_buffer_);
      }
    }
  }

  texture_->upload(viewport_buffer_, tex_w_, tex_h_);
  tex_valid_ = true;
  applyOverlay(viewport_width, viewport_height, camera_x, camera_y, zoom);
}

} // namespace Rendering
} // namespace MapEditor
