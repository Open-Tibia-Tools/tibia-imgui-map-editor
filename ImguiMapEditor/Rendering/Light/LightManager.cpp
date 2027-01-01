#include "Rendering/Light/LightManager.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Light/LightGatherer.h"
#include "Rendering/Light/LightOverlay.h"
#include "Rendering/Light/LightTexture.h"
#include "Rendering/Light/LightUpdateScheduler.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

constexpr int MAX_LIGHT_TEX_DIM = 4096;
constexpr int MAX_LIGHT_CHUNKS = MAX_LIGHT_TEX_DIM / 32;

inline int32_t clampCenterWindow(int32_t &cmin, int32_t &cmax) noexcept {
  const int32_t span = cmax - cmin + 1;
  if (span <= MAX_LIGHT_CHUNKS) {
    return 0;
  }
  const int32_t mid = cmin + (cmax - cmin) / 2;
  cmin = mid - (MAX_LIGHT_CHUNKS / 2);
  cmax = cmin + MAX_LIGHT_CHUNKS - 1;
  return 1;
}

void copyChunkToBuffer(const CachedLightGrid &grid, int32_t cx, int32_t cy,
                       int32_t base_cx, int32_t base_cy, int dst_width_tiles,
                       std::vector<uint8_t> &dst) noexcept {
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

} // namespace

LightManager::LightManager(const Services::ClientDataService *client_data)
    : client_data_(client_data) {}

LightManager::~LightManager() = default;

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
  scheduler_ = std::make_unique<LightUpdateScheduler>(client_data_);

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
  if (scheduler_) {
    scheduler_->reset();
  }
  if (overlay_) {
    overlay_->shutdown();
  }
  if (texture_) {
    texture_->shutdown();
  }
  scheduler_.reset();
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
}

void LightManager::setConfig(bool show_all_floors) {
  show_all_floors_override_ = show_all_floors ? 1 : 0;
}

void LightManager::invalidateChunk(int32_t cx, int32_t cy, int16_t floor) {
  if (!cache_ || !gatherer_ || !scheduler_) {
    force_update_ = true;
    return;
  }
  // Avoid unbounded queue growth while lighting is disabled or across massive
  // bulk edits (e.g. full-map replace); fall back cleanly to full rebuild.
  // Otherwise defer LightCache eviction / LightTexture sub-rect upload until
  // planLightUpdate() verifies whether light sources or shade masks changed.
  const bool lighting_disabled = has_last_sig_ && !last_config_.enabled;
  if (!scheduler_->queueDirtySource(cx, cy, floor, lighting_disabled)) {
    gatherer_->clearSourceCache();
    cache_->clear();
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
  if (scheduler_) {
    scheduler_->clearPending();
  }
  if (cache_) {
    cache_->clear();
  }
  if (gatherer_) {
    gatherer_->clearSourceCache();
  }
}

std::optional<LightManager::ViewportRequest>
LightManager::buildViewportRequest(int viewport_width, int viewport_height,
                                   float camera_x, float camera_y, float zoom,
                                   int current_floor, int start_floor,
                                   int end_floor,
                                   const Domain::LightConfig &config) const {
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
    return std::nullopt;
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

  return ViewportRequest{
      .req_cmin_x = req_cmin_x,
      .req_cmax_x = req_cmax_x,
      .req_cmin_y = req_cmin_y,
      .req_cmax_y = req_cmax_y,
      .need_clamp_x = need_clamp_x,
      .need_clamp_y = need_clamp_y,
      .sig = sig,
      .floor_or_config_changed =
          !has_last_sig_ || !(sig == last_sig_) ||
          config.enabled != last_config_.enabled,
      .fits_in_tex = tex_valid_ && texture_->isValid() && fits_x && fits_y,
  };
}

void LightManager::computeAndBlitChunkRect(
    const Domain::ChunkedMap &map, const LightChunkRect &rect,
    int dst_width_tiles, int dst_height_tiles, int current_floor,
    int start_floor, int end_floor, const Domain::LightConfig &config,
    std::vector<uint8_t> &dst) {
  cold_coords_scratch_.clear();
  const int16_t cur_z = static_cast<int16_t>(current_floor);
  for (int32_t cy = rect.min_cy; cy <= rect.max_cy; ++cy) {
    for (int32_t cx = rect.min_cx; cx <= rect.max_cx; ++cx) {
      if (!cache_->getGrid(cx, cy, cur_z)) {
        cold_coords_scratch_.emplace_back(cx, cy);
      }
    }
  }

  scheduler_->computeColdChunks(map, *gatherer_, *cache_, cold_coords_scratch_,
                                current_floor, start_floor, end_floor, config);

  const size_t required_bytes =
      static_cast<size_t>(dst_width_tiles) *
      static_cast<size_t>(dst_height_tiles) * 4u;
  if (dst.size() < required_bytes) {
    dst.resize(required_bytes);
  }

  for (int32_t cy = rect.min_cy; cy <= rect.max_cy; ++cy) {
    for (int32_t cx = rect.min_cx; cx <= rect.max_cx; ++cx) {
      if (const CachedLightGrid *g = cache_->getGrid(cx, cy, cur_z)) {
        copyChunkToBuffer(*g, cx, cy, rect.min_cx, rect.min_cy,
                          dst_width_tiles, dst);
      }
    }
  }
}

LightManager::PlannedUpload LightManager::planDirtySubRectUpload(
    const Domain::ChunkedMap &map, int current_floor, int start_floor,
    int end_floor, const Domain::LightConfig &config) {
  const std::optional<LightChunkRect> dirty =
      scheduler_->consumeDirtyChunkRect();
  if (!dirty.has_value()) {
    return {};
  }

  const LightChunkRect sub_rect{
      .min_cx = std::max(dirty->min_cx, tex_chunk_start_x_),
      .min_cy = std::max(dirty->min_cy, tex_chunk_start_y_),
      .max_cx = std::min(dirty->max_cx, tex_chunk_end_x_),
      .max_cy = std::min(dirty->max_cy, tex_chunk_end_y_),
  };
  if (sub_rect.min_cx > sub_rect.max_cx || sub_rect.min_cy > sub_rect.max_cy) {
    return {};
  }

  const int sub_w = (sub_rect.max_cx - sub_rect.min_cx + 1) * 32;
  const int sub_h = (sub_rect.max_cy - sub_rect.min_cy + 1) * 32;
  computeAndBlitChunkRect(map, sub_rect, sub_w, sub_h, current_floor,
                          start_floor, end_floor, config, subrect_scratch_);

  return PlannedUpload{
      .kind = UploadKind::SubRect,
      .x = (sub_rect.min_cx - tex_chunk_start_x_) * 32,
      .y = (sub_rect.min_cy - tex_chunk_start_y_) * 32,
      .w = sub_w,
      .h = sub_h,
  };
}

LightManager::PlannedUpload LightManager::planFullWindowRebuild(
    const Domain::ChunkedMap &map, const ViewportRequest &req,
    int current_floor, int start_floor, int end_floor,
    const Domain::LightConfig &config) {
  scheduler_->flushDirtySourcesBeforeFullRebuild(
      *gatherer_, *cache_, current_floor, start_floor, end_floor);
  cache_->ensureConfig(req.sig);

  const int base_chunks_x = req.req_cmax_x - req.req_cmin_x + 1;
  const int base_chunks_y = req.req_cmax_y - req.req_cmin_y + 1;
  const int margin = (!req.need_clamp_x && !req.need_clamp_y &&
                      base_chunks_x + 2 <= MAX_LIGHT_CHUNKS &&
                      base_chunks_y + 2 <= MAX_LIGHT_CHUNKS)
                         ? 1
                         : 0;

  int32_t cmin_x = req.req_cmin_x - margin;
  int32_t cmax_x = req.req_cmax_x + margin;
  int32_t cmin_y = req.req_cmin_y - margin;
  int32_t cmax_y = req.req_cmax_y + margin;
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

  last_sig_ = req.sig;
  has_last_sig_ = true;
  last_config_ = config;
  force_update_ = false;
  scheduler_->clearDirtyChunkRect();

  const LightChunkRect full_rect{
      .min_cx = tex_chunk_start_x_,
      .min_cy = tex_chunk_start_y_,
      .max_cx = tex_chunk_end_x_,
      .max_cy = tex_chunk_end_y_,
  };
  computeAndBlitChunkRect(map, full_rect, tex_w_, tex_h_, current_floor,
                          start_floor, end_floor, config, viewport_buffer_);

  return PlannedUpload{
      .kind = UploadKind::Full,
      .x = 0,
      .y = 0,
      .w = tex_w_,
      .h = tex_h_,
  };
}

LightManager::PlannedUpload LightManager::planLightUpdate(
    const Domain::ChunkedMap &map, int viewport_width, int viewport_height,
    float camera_x, float camera_y, float zoom, int current_floor,
    int start_floor, int end_floor, const Domain::LightConfig &config) {
  if (!config.enabled) {
    last_config_.enabled = false;
    return {};
  }
  if (!initialized_ || !cache_ || !texture_ || !overlay_ || !gatherer_ ||
      !scheduler_) {
    return {};
  }
  if (viewport_width <= 0 || viewport_height <= 0 || zoom <= 0.0f ||
      !std::isfinite(zoom)) {
    return {};
  }

  const std::optional<ViewportRequest> req =
      buildViewportRequest(viewport_width, viewport_height, camera_x, camera_y,
                           zoom, current_floor, start_floor, end_floor, config);
  if (!req.has_value()) {
    return {};
  }

  if (req->fits_in_tex && !req->floor_or_config_changed && !force_update_) {
    // Evaluate queued dirty source chunks before deciding Path 1 vs Path 2.
    // If no light sources or active shade masks changed (e.g. non-luminous
    // brush strokes), dirty box stays empty and Path 1 skips recomputation.
    if (scheduler_->hasPendingDirtySources()) {
      const LightChunkRect tex_window{
          .min_cx = tex_chunk_start_x_,
          .min_cy = tex_chunk_start_y_,
          .max_cx = tex_chunk_end_x_,
          .max_cy = tex_chunk_end_y_,
      };
      scheduler_->resolveDirtySourceChunks(
          map, *gatherer_, *cache_, tex_window, current_floor, start_floor,
          end_floor);
    }

    // Path 1: Fast hit (steady, pan within overscan, zoom-in, or light-neutral)
    if (!scheduler_->hasDirtyChunks()) {
      return {};
    }

    // Path 2: Dirty sub-rect update (edits / undo / redo with real light delta)
    return planDirtySubRectUpload(map, current_floor, start_floor, end_floor,
                                  config);
  }

  // Path 3: Chunk-aligned overscan window rebuild
  return planFullWindowRebuild(map, *req, current_floor, start_floor, end_floor,
                               config);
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
  if (screen_w <= 0.0f || screen_h <= 0.0f) {
    return;
  }

  const glm::mat4 projection = glm::ortho(
      0.0f, static_cast<float>(viewport_width),
      static_cast<float>(viewport_height), 0.0f, -1.0f, 1.0f);
  glm::mat4 model(1.0f);
  model = glm::translate(model, glm::vec3(screen_x, screen_y, 0.0f));
  model = glm::scale(model, glm::vec3(screen_w, screen_h, 1.0f));

  overlay_->applyWithMvp(cmd, render_pass, texture_->handle(), target_format,
                         projection * model, texture_->getUvScale(),
                         texture_->getUvMin(), texture_->getUvMax());
}

} // namespace MapEditor::Rendering
