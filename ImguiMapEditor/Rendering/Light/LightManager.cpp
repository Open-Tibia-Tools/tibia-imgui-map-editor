#include "Rendering/Light/LightManager.h"

#include "Core/Config.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuStagingRing.h"
#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

constexpr int GROUND_LAYER = Config::Map::GROUND_LAYER;
constexpr int MAX_LIGHT_TEX_DIM = 4096;
constexpr int MAX_LIGHT_CHUNKS = MAX_LIGHT_TEX_DIM / 32;

inline int32_t clampCenterWindow(int32_t &cmin, int32_t &cmax) {
  const int32_t span = cmax - cmin + 1;
  if (span <= MAX_LIGHT_CHUNKS) {
    return 0;
  }
  const int32_t mid = cmin + (cmax - cmin) / 2;
  cmin = mid - (MAX_LIGHT_CHUNKS / 2);
  cmax = cmin + MAX_LIGHT_CHUNKS - 1;
  return 1;
}

} // namespace

bool LightManager::initialize(GpuDevice &device, GpuPipelineCache &pipelines) {
  shutdown();

  if (!device.isValid() || !pipelines.isInitialized()) {
    spdlog::error("LightManager::initialize: invalid GpuDevice or "
                  "GpuPipelineCache");
    return false;
  }

  cache_ = std::make_unique<LightCache>();
  texture_ = std::make_unique<LightTexture>();
  overlay_ = std::make_unique<LightOverlay>();
  gatherer_ = std::make_unique<LightGatherer>();

  if (!texture_->initialize(device)) {
    spdlog::error("LightManager: Failed to initialize LightTexture");
    shutdown();
    return false;
  }
  if (!overlay_->initialize(device, pipelines)) {
    spdlog::error("LightManager: Failed to initialize LightOverlay");
    shutdown();
    return false;
  }

  device_ = &device;
  initialized_ = true;
  return true;
}

void LightManager::shutdown() noexcept {
  resetWorkerPool();
  if (overlay_) {
    overlay_->shutdown();
  }
  if (texture_) {
    texture_->shutdown();
  }
  cache_.reset();
  gatherer_.reset();
  texture_.reset();
  overlay_.reset();
  device_ = nullptr;
  initialized_ = false;
  tex_valid_ = false;
  tex_clamped_x_ = false;
  tex_clamped_y_ = false;
  force_update_ = true;
  has_last_sig_ = false;
  last_config_ = {};
  dirty_source_chunks_.clear();
  expanded_dirty_sources_scratch_.clear();
  dirty_source_jobs_scratch_.clear();
  resetDirtyBox();
}

void LightManager::setConfig(bool show_all_floors) {
  show_all_floors_override_ = show_all_floors ? 1 : 0;
}

void LightManager::resetDirtyBox() {
  has_dirty_chunks_ = false;
  dirty_min_cx_ = 0;
  dirty_max_cx_ = -1;
  dirty_min_cy_ = 0;
  dirty_max_cy_ = -1;
}

void LightManager::markDirtyChunkRect(int32_t min_cx, int32_t min_cy,
                                      int32_t max_cx, int32_t max_cy) {
  if (!has_dirty_chunks_) {
    dirty_min_cx_ = min_cx;
    dirty_max_cx_ = max_cx;
    dirty_min_cy_ = min_cy;
    dirty_max_cy_ = max_cy;
    has_dirty_chunks_ = true;
  } else {
    dirty_min_cx_ = std::min(dirty_min_cx_, min_cx);
    dirty_max_cx_ = std::max(dirty_max_cx_, max_cx);
    dirty_min_cy_ = std::min(dirty_min_cy_, min_cy);
    dirty_max_cy_ = std::max(dirty_max_cy_, max_cy);
  }
}

void LightManager::markDirtyChunkBox(int32_t cx, int32_t cy, int32_t pad) {
  markDirtyChunkRect(cx - pad, cy - pad, cx + pad, cy + pad);
}

void LightManager::invalidateChunk(int32_t cx, int32_t cy, int16_t floor) {
  if (cache_ && gatherer_) {
    // Avoid unbounded queue growth while lighting is disabled or across massive
    // bulk edits (e.g. full-map replace); fall back cleanly to full rebuild.
    if ((has_last_sig_ && !last_config_.enabled) ||
        dirty_source_chunks_.size() >= 4096u) {
      dirty_source_chunks_.clear();
      gatherer_->clearSourceCache();
      cache_->clear();
      force_update_ = true;
      return;
    }
    // Lazy source-delta gating: record only the mutated source chunk and defer
    // LightCache eviction / LightTexture sub-rect upload until planLightUpdate()
    // verifies whether light sources or active shade masks actually changed.
    dirty_source_chunks_.push_back(DirtySourceKey{cx, cy, floor});
  } else {
    force_update_ = true;
  }
}

void LightManager::invalidateTile(int32_t x, int32_t y) {
  invalidateChunk(x >> 5, y >> 5, -1);
}

void LightManager::invalidateAll() {
  tex_valid_ = false;
  tex_clamped_x_ = false;
  tex_clamped_y_ = false;
  force_update_ = true;
  has_last_sig_ = false;
  dirty_source_chunks_.clear();
  resetDirtyBox();
  if (cache_) {
    cache_->clear();
  }
  if (gatherer_) {
    gatherer_->clearSourceCache();
  }
}

LightManager::PlannedUpload LightManager::planLightUpdate(
    const Domain::ChunkedMap &map, int viewport_width, int viewport_height,
    float camera_x, float camera_y, float zoom, int current_floor,
    int start_floor, int end_floor, const Domain::LightConfig &config) {
  if (!config.enabled) {
    last_config_.enabled = false;
    return {};
  }
  if (!initialized_ || !cache_ || !texture_ || !overlay_ || !gatherer_) {
    return {};
  }
  if (viewport_width <= 0 || viewport_height <= 0 || zoom <= 0.0f ||
      !std::isfinite(zoom)) {
    return {};
  }

  const float tiles_x = viewport_width / (32.0f * zoom);
  const float tiles_y = viewport_height / (32.0f * zoom);
  const int req_start_x =
      static_cast<int>(std::floor(camera_x - tiles_x / 2)) - 1;
  const int req_end_x =
      static_cast<int>(std::ceil(camera_x + tiles_x / 2)) + 2;
  const int req_start_y =
      static_cast<int>(std::floor(camera_y - tiles_y / 2)) - 1;
  const int req_end_y =
      static_cast<int>(std::ceil(camera_y + tiles_y / 2)) + 2;
  if (req_end_x <= req_start_x || req_end_y <= req_start_y) {
    return {};
  }

  const bool effective_show_all = (show_all_floors_override_ >= 0)
                                      ? (show_all_floors_override_ != 0)
                                      : (start_floor != end_floor);
  const LightCacheConfig sig{
      .ambient_color = config.ambient_color,
      .ambient_level = config.ambient_level,
      .start_floor = static_cast<int16_t>(start_floor),
      .end_floor = static_cast<int16_t>(end_floor),
      .current_floor = static_cast<int16_t>(current_floor),
      .show_all_floors = effective_show_all,
  };

  const bool floor_or_config_changed =
      !has_last_sig_ || !(sig == last_sig_) ||
      config.enabled != last_config_.enabled;

  const int32_t req_cmin_x = req_start_x >> 5;
  const int32_t req_cmax_x = (req_end_x - 1) >> 5;
  const int32_t req_cmin_y = req_start_y >> 5;
  const int32_t req_cmax_y = (req_end_y - 1) >> 5;

  const bool need_clamp_x = (req_cmax_x - req_cmin_x + 1) > MAX_LIGHT_CHUNKS;
  const bool need_clamp_y = (req_cmax_y - req_cmin_y + 1) > MAX_LIGHT_CHUNKS;

  int32_t target_cmin_x = req_cmin_x;
  int32_t target_cmax_x = req_cmax_x;
  int32_t target_cmin_y = req_cmin_y;
  int32_t target_cmax_y = req_cmax_y;
  if (need_clamp_x) {
    clampCenterWindow(target_cmin_x, target_cmax_x);
  }
  if (need_clamp_y) {
    clampCenterWindow(target_cmin_y, target_cmax_y);
  }

  const bool fits_x =
      need_clamp_x ? (tex_clamped_x_ && target_cmin_x == tex_chunk_start_x_)
                   : (req_start_x >= tex_start_x_ &&
                      req_end_x <= tex_start_x_ + tex_w_);
  const bool fits_y =
      need_clamp_y ? (tex_clamped_y_ && target_cmin_y == tex_chunk_start_y_)
                   : (req_start_y >= tex_start_y_ &&
                      req_end_y <= tex_start_y_ + tex_h_);
  const bool fits_in_tex =
      tex_valid_ && texture_->isValid() && fits_x && fits_y;

  // Evaluate queued dirty source chunks before deciding Path 1 vs Path 2.
  // If no light sources or active shade masks changed (e.g. non-luminous grass
  // brush strokes), has_dirty_chunks_ stays false and Path 1 skips all
  // LightCache recomputation and LightTexture sub-rect uploads.
  if (fits_in_tex && !floor_or_config_changed && !force_update_ &&
      !dirty_source_chunks_.empty()) {
    resolveDirtySourceChunks(map, current_floor, start_floor, end_floor);
  }

  // Path 1: Fast hit (steady, pan within overscan, zoom-in, or light-neutral edit)
  if (fits_in_tex && !floor_or_config_changed && !force_update_ &&
      !has_dirty_chunks_) {
    return {};
  }

  // Path 2: Dirty sub-rect update (brush edits / undo / redo with real light delta)
  if (fits_in_tex && !floor_or_config_changed && !force_update_ &&
      has_dirty_chunks_) {
    const int32_t sub_cmin_x = std::max(dirty_min_cx_, tex_chunk_start_x_);
    const int32_t sub_cmax_x = std::min(dirty_max_cx_, tex_chunk_end_x_);
    const int32_t sub_cmin_y = std::max(dirty_min_cy_, tex_chunk_start_y_);
    const int32_t sub_cmax_y = std::min(dirty_max_cy_, tex_chunk_end_y_);
    resetDirtyBox();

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
          copyChunkToBuffer(*g, cx, cy, sub_cmin_x, sub_cmin_y, sub_w,
                            subrect_scratch_);
        }
      }

      return PlannedUpload{
          .kind = UploadKind::SubRect,
          .x = (sub_cmin_x - tex_chunk_start_x_) * 32,
          .y = (sub_cmin_y - tex_chunk_start_y_) * 32,
          .w = sub_w,
          .h = sub_h,
      };
    }
    return {};
  }

  // Path 3: Chunk-aligned overscan window rebuild
  flushDirtySourcesBeforeFullRebuild(current_floor, start_floor, end_floor);
  cache_->ensureConfig(sig);

  const int base_chunks_x = req_cmax_x - req_cmin_x + 1;
  const int base_chunks_y = req_cmax_y - req_cmin_y + 1;
  const int margin = (!need_clamp_x && !need_clamp_y &&
                      base_chunks_x + 2 <= MAX_LIGHT_CHUNKS &&
                      base_chunks_y + 2 <= MAX_LIGHT_CHUNKS)
                         ? 1
                         : 0;

  int32_t cmin_x = req_cmin_x - margin;
  int32_t cmax_x = req_cmax_x + margin;
  int32_t cmin_y = req_cmin_y - margin;
  int32_t cmax_y = req_cmax_y + margin;
  tex_clamped_x_ = (clampCenterWindow(cmin_x, cmax_x) != 0);
  tex_clamped_y_ = (clampCenterWindow(cmin_y, cmax_y) != 0);

  tex_chunk_start_x_ = cmin_x;
  tex_chunk_end_x_ = cmax_x;
  tex_chunk_start_y_ = cmin_y;
  tex_chunk_end_y_ = cmax_y;
  tex_start_x_ = tex_chunk_start_x_ * 32;
  tex_start_y_ = tex_chunk_start_y_ * 32;
  tex_w_ = std::clamp((tex_chunk_end_x_ - tex_chunk_start_x_ + 1) * 32, 32,
                      MAX_LIGHT_TEX_DIM);
  tex_h_ = std::clamp((tex_chunk_end_y_ - tex_chunk_start_y_ + 1) * 32, 32,
                      MAX_LIGHT_TEX_DIM);

  last_sig_ = sig;
  has_last_sig_ = true;
  last_config_ = config;
  force_update_ = false;
  resetDirtyBox();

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

  return PlannedUpload{
      .kind = UploadKind::Full,
      .x = 0,
      .y = 0,
      .w = tex_w_,
      .h = tex_h_,
  };
}

void LightManager::prepare(const Domain::ChunkedMap &map, int viewport_width,
                           int viewport_height, float camera_x, float camera_y,
                           float zoom, int start_floor, int end_floor,
                           int current_floor, uint8_t ambient_level,
                           uint8_t ambient_color, SDL_GPUCopyPass *copy_pass,
                           GpuStagingRing &staging) {
  Domain::LightConfig config;
  config.enabled = true;
  config.ambient_level = ambient_level;
  config.ambient_color = ambient_color;
  prepare(map, viewport_width, viewport_height, camera_x, camera_y, zoom,
          current_floor, start_floor, end_floor, config, copy_pass, staging);
}

void LightManager::prepare(const Domain::ChunkedMap &map, int viewport_width,
                           int viewport_height, float camera_x, float camera_y,
                           float zoom, int current_floor, int start_floor,
                           int end_floor, const Domain::LightConfig &config,
                           SDL_GPUCopyPass *copy_pass,
                           GpuStagingRing &staging) {
  if (copy_pass == nullptr) {
    return;
  }
  const PlannedUpload plan =
      planLightUpdate(map, viewport_width, viewport_height, camera_x, camera_y,
                      zoom, current_floor, start_floor, end_floor, config);
  switch (plan.kind) {
  case UploadKind::None:
    break;
  case UploadKind::SubRect:
    if (!texture_->uploadSubRect(copy_pass, staging, subrect_scratch_.data(),
                                 plan.x, plan.y, plan.w, plan.h)) {
      tex_valid_ = false;
      force_update_ = true;
    }
    break;
  case UploadKind::Full:
    if (texture_->upload(copy_pass, staging, viewport_buffer_, plan.w,
                         plan.h)) {
      tex_valid_ = true;
    } else {
      tex_valid_ = false;
      force_update_ = true;
    }
    break;
  }
}

void LightManager::prepare(const Domain::ChunkedMap &map, int viewport_width,
                           int viewport_height, float camera_x, float camera_y,
                           float zoom, int start_floor, int end_floor,
                           int current_floor, uint8_t ambient_level,
                           uint8_t ambient_color, GpuDevice &device) {
  Domain::LightConfig config;
  config.enabled = true;
  config.ambient_level = ambient_level;
  config.ambient_color = ambient_color;
  prepare(map, viewport_width, viewport_height, camera_x, camera_y, zoom,
          current_floor, start_floor, end_floor, config, device);
}

void LightManager::prepare(const Domain::ChunkedMap &map, int viewport_width,
                           int viewport_height, float camera_x, float camera_y,
                           float zoom, int current_floor, int start_floor,
                           int end_floor, const Domain::LightConfig &config,
                           GpuDevice &device) {
  if (!device.isValid()) {
    return;
  }
  const PlannedUpload plan =
      planLightUpdate(map, viewport_width, viewport_height, camera_x, camera_y,
                      zoom, current_floor, start_floor, end_floor, config);
  switch (plan.kind) {
  case UploadKind::None:
    break;
  case UploadKind::SubRect:
    if (!texture_->uploadSubRect(device, subrect_scratch_.data(), plan.x,
                                 plan.y, plan.w, plan.h)) {
      tex_valid_ = false;
      force_update_ = true;
    }
    break;
  case UploadKind::Full:
    if (texture_->upload(device, viewport_buffer_, plan.w, plan.h)) {
      tex_valid_ = true;
    } else {
      tex_valid_ = false;
      force_update_ = true;
    }
    break;
  }
}

void LightManager::record(SDL_GPUCommandBuffer *cmd,
                          SDL_GPURenderPass *render_pass,
                          SDL_GPUTextureFormat target_format,
                          int viewport_width, int viewport_height,
                          float camera_x, float camera_y, float zoom) const {
  if (!initialized_ || !tex_valid_ || !texture_ || !texture_->isValid() ||
      !overlay_ || !last_config_.enabled || cmd == nullptr ||
      render_pass == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
    return;
  }
  if (viewport_width <= 0 || viewport_height <= 0 || zoom <= 0.0f ||
      !std::isfinite(zoom)) {
    return;
  }

  const float world_x = static_cast<float>(tex_start_x_) * 32.0f;
  const float world_y = static_cast<float>(tex_start_y_) * 32.0f;
  const float screen_x =
      (world_x - camera_x * 32.0f) * zoom + viewport_width / 2.0f;
  const float screen_y =
      (world_y - camera_y * 32.0f) * zoom + viewport_height / 2.0f;
  const float screen_w = static_cast<float>(tex_w_) * 32.0f * zoom;
  const float screen_h = static_cast<float>(tex_h_) * 32.0f * zoom;

  overlay_->apply(cmd, render_pass, texture_->handle(), target_format,
                  glm::vec4(screen_x, screen_y, screen_w, screen_h),
                  glm::vec2(viewport_width, viewport_height),
                  texture_->getUvScale(), texture_->getUvMin(),
                  texture_->getUvMax());
}

void LightManager::record(const GpuFrameContext &frame_ctx,
                          SDL_GPURenderPass *render_pass,
                          SDL_GPUTextureFormat target_format,
                          int viewport_width, int viewport_height,
                          float camera_x, float camera_y, float zoom) const {
  record(frame_ctx.commandBuffer(), render_pass, target_format, viewport_width,
         viewport_height, camera_x, camera_y, zoom);
}

} // namespace MapEditor::Rendering
