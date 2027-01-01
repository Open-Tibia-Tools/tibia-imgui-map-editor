#include "Rendering/Minimap/MinimapRenderer.h"

#include "Core/FloorIterator.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Services/ClientDataService.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

constexpr float kMinimapShadeAlpha = 0.45f;

struct alignas(16) MinimapFragUniforms {
  glm::vec4 solid_color{0.0f};
  int32_t mode = 0;
  std::array<int32_t, 3> pad{};
};
static_assert(sizeof(MinimapFragUniforms) == 32);

} // namespace

MinimapRenderer::~MinimapRenderer() { shutdown(); }

uint64_t MinimapRenderer::makeClientKey(
    const Services::ClientDataService *client_data) noexcept {
  if (!client_data) {
    return 0u;
  }
  const uint64_t ptr =
      static_cast<uint64_t>(reinterpret_cast<uintptr_t>(client_data));
  const uint64_t epoch = client_data->getCatalogEpoch();
  const uint64_t h = ptr ^ (epoch * 0x9e3779b97f4a7c15ULL + 0x9e3779b9ULL +
                            (ptr << 6) + (ptr >> 2));
  return (h == 0u) ? 1u : h;
}

bool MinimapRenderer::initialize(GpuDevice &device,
                                 GpuPipelineCache &pipelines,
                                 GpuStagingRing &staging) {
  if (device_ == &device && pipelines_ == &pipelines && staging_ == &staging &&
      palette_tex_.isValid()) {
    return true;
  }
  shutdown();

  if (!device.isValid() || !pipelines.isInitialized() ||
      !staging.isInitialized()) {
    spdlog::error("MinimapRenderer::initialize: invalid GPU dependencies");
    return false;
  }

  device_ = &device;
  pipelines_ = &pipelines;
  staging_ = &staging;
  render_target_.setDevice(device.handle());
  render_target_.setClearColorHint(0.0f, 0.0f, 0.0f, 1.0f);

  if (!palette_tex_.create2D(device.handle(), 256u, 1u,
                             SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                             SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
    shutdown();
    return false;
  }
  if (!device.uploadTextureImmediate(
          palette_tex_.handle(),
          Domain::MinimapColorTable::getPalette().data(), 256u, 1u, 4u)) {
    spdlog::error("MinimapRenderer: Failed to upload 256x1 palette texture");
    shutdown();
    return false;
  }
  return true;
}

void MinimapRenderer::shutdown() noexcept {
  releaseGpuResources();
  render_target_.setDevice(nullptr);
  device_ = nullptr;
  pipelines_ = nullptr;
  staging_ = nullptr;
}

void MinimapRenderer::setMap(const Domain::ChunkedMap *map,
                             const Services::ClientDataService *client_data) {
  const uint64_t next_map_id = map ? map->getInstanceId() : 0u;
  const uint64_t next_client_key = makeClientKey(client_data);
  if (map_ != map || client_data_ != client_data ||
      last_rendered_map_id_ != next_map_id ||
      last_rendered_client_key_ != next_client_key) {
    if (next_map_id != 0u && last_rendered_map_id_ == next_map_id &&
        last_rendered_client_key_ != next_client_key) {
      page_cache_.evictMap(next_map_id);
      overview_cache_.evictMap(next_map_id);
    }
    map_ = map;
    client_data_ = client_data;
    last_rendered_map_id_ = 0u;
    last_rendered_client_key_ = 0u;
    last_rendered_floor_versions_.fill(0u);
    view_dirty_ = true;
  }
}

void MinimapRenderer::setViewportSize(int view_width,
                                      int view_height) noexcept {
  if (viewport_.setViewportSize(view_width, view_height)) {
    view_dirty_ = true;
  }
}

void MinimapRenderer::setFramebufferScale(float sx, float sy) noexcept {
  const float next_x = (sx > 0.0f && std::isfinite(sx)) ? sx : 1.0f;
  const float next_y = (sy > 0.0f && std::isfinite(sy)) ? sy : 1.0f;
  if (std::abs(fb_scale_x_ - next_x) > 1e-4f ||
      std::abs(fb_scale_y_ - next_y) > 1e-4f) {
    fb_scale_x_ = next_x;
    fb_scale_y_ = next_y;
    view_dirty_ = true;
  }
}

void MinimapRenderer::setViewCenter(double x, double y) {
  if (viewport_.setViewCenter(x, y)) {
    view_dirty_ = true;
  }
}

void MinimapRenderer::panByPixels(double dx, double dy) {
  if (viewport_.panByPixels(dx, dy)) {
    view_dirty_ = true;
  }
}

void MinimapRenderer::setFloor(int16_t floor) {
  if (viewport_.setFloor(floor)) {
    view_dirty_ = true;
  }
}

void MinimapRenderer::setShowAllFloors(bool show_all) {
  if (show_all_floors_ != show_all) {
    show_all_floors_ = show_all;
    view_dirty_ = true;
  }
}

void MinimapRenderer::setFloorVisibilityMode(Core::FloorVisibilityMode mode) {
  if (floor_visibility_mode_ != mode) {
    floor_visibility_mode_ = mode;
    view_dirty_ = true;
  }
}

void MinimapRenderer::setUpdateDelayMs(int delay_ms) {
  update_delay_ms_ = std::clamp(delay_ms, 0, 5000);
}
void MinimapRenderer::zoomIn() {
  setZoomStep(viewport_.zoom_step + 1);
}
void MinimapRenderer::zoomOut() {
  setZoomStep(viewport_.zoom_step - 1);
}

void MinimapRenderer::setZoomStep(int step) {
  if (viewport_.setZoomStep(step)) {
    view_dirty_ = true;
  }
}

bool MinimapRenderer::zoomAtScreenPoint(int delta_steps, double local_x,
                                        double local_y) {
  if (!viewport_.zoomAtScreenPoint(delta_steps, local_x, local_y)) {
    return false;
  }
  view_dirty_ = true;
  return true;
}

void MinimapRenderer::syncZoomToViewport(double vis_tiles_w,
                                         double vis_tiles_h, int view_width,
                                         int view_height) {
  if (viewport_.syncZoomToViewport(vis_tiles_w, vis_tiles_h, view_width,
                                   view_height)) {
    view_dirty_ = true;
  }
}

Core::TextureHandle MinimapRenderer::getTextureHandle() const noexcept {
  return render_target_.isValid()
             ? Core::TextureHandle::fromPtr(render_target_.texture())
             : Core::TextureHandle{};
}

bool MinimapRenderer::ensurePaletteTexture(GpuStagingRing &staging) {
  if (palette_tex_.isValid()) {
    return true;
  }
  if (device_ == nullptr || !device_->isValid()) {
    return false;
  }
  if (!palette_tex_.create2D(device_->handle(), 256u, 1u,
                             SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                             SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
    return false;
  }

  constexpr uint32_t kPaletteBytes = 256u * 4u;
  const GpuStagingRing::Allocation alloc =
      staging.allocate(kPaletteBytes, 512u);
  if (!alloc.isValid()) {
    palette_tex_.reset();
    return false;
  }
  std::memcpy(alloc.cpu_ptr, Domain::MinimapColorTable::getPalette().data(),
              kPaletteBytes);
  staged_new_palette_ = true;
  pending_tex_uploads_.push_back(PendingMinimapTextureUpload{
      .transfer_buffer = alloc.transfer_buffer,
      .transfer_offset = alloc.offset,
      .pixels_per_row = 256u,
      .rows_per_layer = 1u,
      .texture = palette_tex_.handle(),
      .dst_x = 0u,
      .dst_y = 0u,
      .dst_w = 256u,
      .dst_h = 1u,
  });
  return true;
}

bool MinimapRenderer::ensureVertexBuffer(uint32_t required_bytes) {
  if (device_ == nullptr || !device_->isValid() || required_bytes == 0u) {
    return false;
  }
  if (vertex_buffer_.isValid() && vertex_buffer_capacity_ >= required_bytes) {
    return true;
  }

  const uint32_t new_capacity = std::max<uint32_t>(
      4096u, std::max(required_bytes, vertex_buffer_capacity_ * 2u));
  SDL_GPUBufferCreateInfo buf_info{};
  buf_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  buf_info.size = new_capacity;

  GpuBuffer created(device_->handle(),
                    SDL_CreateGPUBuffer(device_->handle(), &buf_info));
  if (!created) {
    spdlog::error("MinimapRenderer: SDL_CreateGPUBuffer({}) failed: {}",
                  new_capacity, SDL_GetError());
    return false;
  }

  vertex_buffer_ = std::move(created);
  vertex_buffer_capacity_ = new_capacity;
  return true;
}

void MinimapRenderer::appendQuad(float x0, float y0, float x1, float y1,
                                 float u0, float v0, float u1, float v1,
                                 SDL_GPUTexture *index_texture, int32_t mode,
                                 const glm::vec4 &solid_color) {
  const uint32_t first_vertex = static_cast<uint32_t>(vertices_scratch_.size());
  vertices_scratch_.push_back({x0, y0, u0, v0});
  vertices_scratch_.push_back({x1, y0, u1, v0});
  vertices_scratch_.push_back({x1, y1, u1, v1});
  vertices_scratch_.push_back({x0, y0, u0, v0});
  vertices_scratch_.push_back({x1, y1, u1, v1});
  vertices_scratch_.push_back({x0, y1, u0, v1});
  draws_scratch_.push_back(
      {first_vertex, 6u, index_texture, mode, solid_color});
}

void MinimapRenderer::prepareFloorChunked(
    GpuStagingRing &staging, const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data, uint64_t map_key,
    uint64_t client_key, int16_t floor, const VisibleWorldRect &vis, double tpp,
    bool use_overview, bool allow_dirty_refresh, bool &inout_all_staged) {
  const int32_t page_span = use_overview
                                ? MinimapOverviewCache::WORLD_PAGE_SIZE
                                : MinimapPageCache::PAGE_SIZE;
  const int32_t px_min =
      minimapFloorDiv(static_cast<int32_t>(std::floor(vis.min_x)), page_span);
  const int32_t py_min =
      minimapFloorDiv(static_cast<int32_t>(std::floor(vis.min_y)), page_span);
  const int32_t px_max =
      minimapFloorDiv(static_cast<int32_t>(std::ceil(vis.max_x)), page_span);
  const int32_t py_max =
      minimapFloorDiv(static_cast<int32_t>(std::ceil(vis.max_y)), page_span);

  for (int32_t py = py_min; py <= py_max; ++py) {
    for (int32_t px = px_min; px <= px_max; ++px) {
      SDL_GPUTexture *tex =
          use_overview
              ? overview_cache_.syncAndGetPage(
                    device_, staging, pending_tex_uploads_, map, client_data,
                    map_key, client_key, floor, px, py, allow_dirty_refresh,
                    inout_all_staged)
              : page_cache_.syncAndGetPage(
                    device_, staging, pending_tex_uploads_, map, client_data,
                    map_key, client_key, floor, px, py, allow_dirty_refresh,
                    inout_all_staged);
      if (tex == nullptr) {
        continue;
      }
      const double wx0 = static_cast<double>(px) * page_span;
      const double wy0 = static_cast<double>(py) * page_span;
      appendQuad(static_cast<float>((wx0 - vis.min_x) / tpp),
                 static_cast<float>((wy0 - vis.min_y) / tpp),
                 static_cast<float>((wx0 + page_span - vis.min_x) / tpp),
                 static_cast<float>((wy0 + page_span - vis.min_y) / tpp), 0.0f,
                 0.0f, 1.0f, 1.0f, tex, 0, glm::vec4{0.0f});
    }
  }
}

MinimapRenderer::StageResult MinimapRenderer::stageSceneAndUploads(
    GpuStagingRing &staging, int view_width, int view_height,
    const RenderViewParams &params) {
  vertices_scratch_.clear();
  draws_scratch_.clear();
  pending_tex_uploads_.clear();
  staged_new_palette_ = false;
  staged_vb_transfer_ = nullptr;
  staged_vb_offset_ = 0u;
  staged_vb_bytes_ = 0u;
  page_cache_.beginUploadBatch();
  overview_cache_.beginUploadBatch();

  if (!isInitialized() || view_width <= 0 || view_height <= 0 ||
      !ensurePaletteTexture(staging)) {
    return {false, false};
  }

  const Domain::ChunkedMap *chunked_map = params.map ? params.map : map_;
  if (!chunked_map) {
    return {true, true};
  }
  const Services::ClientDataService *client_data =
      params.map ? params.client_data : client_data_;
  const uint64_t map_key = chunked_map->getInstanceId();
  const uint64_t client_key = makeClientKey(client_data);

  const int clamped_zoom = std::clamp(params.zoom_step, 0, NUM_ZOOM_STEPS - 1);
  const int16_t clamped_floor = std::clamp<int16_t>(
      params.floor, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR);
  const double tpp = kZoomFactors[static_cast<size_t>(clamped_zoom)];
  const VisibleWorldRect vis = MinimapViewport::computeVisibleWorldRect(
      params.center_x, params.center_y, view_width, view_height, tpp);
  const Core::FloorVisibilityRange range =
      Core::FloorIterator::calculateRangeWithToggle(
          clamped_floor, params.show_all_floors, params.floor_visibility_mode);
  const bool use_overview = tpp >= OVERVIEW_THRESHOLD_TPP;

  bool all_uploads_staged = true;
  for (int z = range.start_z; z >= clamped_floor; --z) {
    if (z == clamped_floor && params.show_all_floors &&
        clamped_floor < range.start_z) {
      appendQuad(0.0f, 0.0f, static_cast<float>(view_width),
                 static_cast<float>(view_height), 0.0f, 0.0f, 1.0f, 1.0f,
                 nullptr, 1, glm::vec4(0.0f, 0.0f, 0.0f, kMinimapShadeAlpha));
    }
    prepareFloorChunked(staging, *chunked_map, client_data, map_key, client_key,
                        static_cast<int16_t>(z), vis, tpp, use_overview,
                        params.allow_dirty_refresh, all_uploads_staged);
  }

  if (vertices_scratch_.empty()) {
    return {true, all_uploads_staged};
  }
  const uint32_t vb_bytes =
      static_cast<uint32_t>(vertices_scratch_.size() * sizeof(MinimapVertex));
  if (!ensureVertexBuffer(vb_bytes)) {
    return {false, false};
  }
  const GpuStagingRing::Allocation alloc = staging.allocate(vb_bytes, 16u);
  if (!alloc.isValid()) {
    return {false, false};
  }
  std::memcpy(alloc.cpu_ptr, vertices_scratch_.data(), vb_bytes);
  staged_vb_transfer_ = alloc.transfer_buffer;
  staged_vb_offset_ = alloc.offset;
  staged_vb_bytes_ = vb_bytes;
  return {true, all_uploads_staged};
}

void MinimapRenderer::commitPendingUploads() {
  staged_new_palette_ = false;
  page_cache_.commitUploadBatch();
  overview_cache_.commitUploadBatch();
}

void MinimapRenderer::abortPendingUploads() {
  if (staged_new_palette_) {
    if (device_ != nullptr && device_->isValid()) {
      device_->deferReleaseTexture(palette_tex_.releaseHandle());
    } else {
      palette_tex_.reset();
    }
    staged_new_palette_ = false;
  }
  page_cache_.abortUploadBatch();
  overview_cache_.abortUploadBatch();
}

void MinimapRenderer::recordDraws(SDL_GPUCommandBuffer *cmd,
                                  SDL_GPURenderPass *render_pass,
                                  const GpuRenderTarget &target) const {
  if (draws_scratch_.empty() || cmd == nullptr || render_pass == nullptr ||
      !isInitialized() || !vertex_buffer_.isValid() ||
      !palette_tex_.isValid()) {
    return;
  }

  SDL_GPUGraphicsPipeline *pso =
      pipelines_->getOrCreate(PipelineId::Minimap, target.format());
  SDL_GPUSampler *nearest = device_->nearestClamp();
  if (pso == nullptr || nearest == nullptr) {
    return;
  }

  SDL_BindGPUGraphicsPipeline(render_pass, pso);
  const glm::mat4 proj = target.getProjection();
  SDL_PushGPUVertexUniformData(cmd, 0u, &proj, sizeof(proj));

  const SDL_GPUBufferBinding vb_binding{vertex_buffer_.get(), 0u};
  SDL_BindGPUVertexBuffers(render_pass, 0u, &vb_binding, 1u);

  int32_t last_mode = -1;
  glm::vec4 last_solid_color{0.0f};
  for (const DrawCommand &dc : draws_scratch_) {
    if (dc.mode != last_mode ||
        (dc.mode != 0 && dc.solid_color != last_solid_color)) {
      const MinimapFragUniforms frag{.solid_color = dc.solid_color,
                                     .mode = dc.mode};
      SDL_PushGPUFragmentUniformData(cmd, 0u, &frag, sizeof(frag));
      last_mode = dc.mode;
      last_solid_color = dc.solid_color;
    }

    SDL_GPUTexture *idx_tex = (dc.mode == 0 && dc.index_texture != nullptr)
                                  ? dc.index_texture
                                  : palette_tex_.handle();
    const std::array<SDL_GPUTextureSamplerBinding, 2> samplers = {{
        {idx_tex, nearest},
        {palette_tex_.handle(), nearest},
    }};
    SDL_BindGPUFragmentSamplers(render_pass, 0u, samplers.data(), 2u);
    SDL_DrawGPUPrimitives(render_pass, dc.vertex_count, 1u, dc.first_vertex,
                          0u);
  }
}

void MinimapRenderer::recordRenderedVersions() noexcept {
  if (!map_) {
    return;
  }
  last_rendered_map_id_ = map_->getInstanceId();
  last_rendered_client_key_ = makeClientKey(client_data_);
  const int16_t clamped_floor = std::clamp<int16_t>(
      viewport_.floor, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR);
  const Core::FloorVisibilityRange range =
      Core::FloorIterator::calculateRangeWithToggle(
          clamped_floor, show_all_floors_, floor_visibility_mode_);
  for (int z = range.start_z; z >= clamped_floor; --z) {
    last_rendered_floor_versions_[static_cast<size_t>(z)] =
        map_->getFloorContentVersion(static_cast<int16_t>(z));
  }
}

bool MinimapRenderer::renderIntoTarget(SDL_GPUCommandBuffer *cmd,
                                       GpuStagingRing &staging,
                                       GpuRenderTarget &target, int view_width,
                                       int view_height,
                                       const RenderViewParams &params,
                                       bool commit_caches, bool &out_complete) {
  out_complete = false;
  if (!isInitialized() || cmd == nullptr || view_width <= 0 ||
      view_height <= 0) {
    return false;
  }

  const int phys_w = std::max(
      1, static_cast<int>(std::lround(static_cast<double>(view_width) *
                                      fb_scale_x_)));
  const int phys_h = std::max(
      1, static_cast<int>(std::lround(static_cast<double>(view_height) *
                                      fb_scale_y_)));

  target.setDevice(device_->handle());
  target.setClearColorHint(0.0f, 0.0f, 0.0f, 1.0f);
  if (!target.resize(phys_w, phys_h, static_cast<float>(view_width),
                     static_cast<float>(view_height))) {
    return false;
  }

  const StageResult stage =
      stageSceneAndUploads(staging, view_width, view_height, params);
  const bool has_uploads =
      !pending_tex_uploads_.empty() ||
      (staged_vb_transfer_ != nullptr && staged_vb_bytes_ > 0u);
  staging.unmapAll();
  if (!stage.scene_ok) {
    abortPendingUploads();
    return false;
  }

  if (has_uploads) {
    SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
    if (copy_pass == nullptr) {
      spdlog::error("MinimapRenderer: SDL_BeginGPUCopyPass failed: {}",
                    SDL_GetError());
      abortPendingUploads();
      return false;
    }
    encodeMinimapTextureUploads(copy_pass, pending_tex_uploads_);
    if (staged_vb_transfer_ != nullptr && staged_vb_bytes_ > 0u &&
        vertex_buffer_.isValid()) {
      const SDL_GPUTransferBufferLocation src{staged_vb_transfer_,
                                              staged_vb_offset_};
      const SDL_GPUBufferRegion dst{vertex_buffer_.get(), 0u, staged_vb_bytes_};
      SDL_UploadToGPUBuffer(copy_pass, &src, &dst, true);
    }
    SDL_EndGPUCopyPass(copy_pass);
  }

  const SDL_GPUColorTargetInfo color_target =
      target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *render_pass =
      SDL_BeginGPURenderPass(cmd, &color_target, 1u, nullptr);
  if (render_pass == nullptr) {
    spdlog::error("MinimapRenderer: SDL_BeginGPURenderPass failed: {}",
                  SDL_GetError());
    abortPendingUploads();
    return false;
  }
  recordDraws(cmd, render_pass, target);
  SDL_EndGPURenderPass(render_pass);
  ++render_pass_count_;

  if (!target.isValid()) {
    abortPendingUploads();
    return false;
  }
  if (commit_caches) {
    commitPendingUploads();
  }
  out_complete = stage.all_uploads_staged;
  return true;
}

bool MinimapRenderer::renderIntoTargetStandalone(GpuRenderTarget &target,
                                                 int view_width,
                                                 int view_height,
                                                 const RenderViewParams &params,
                                                 bool &out_complete) {
  out_complete = false;
  if (!isInitialized() || view_width <= 0 || view_height <= 0) {
    return false;
  }
  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device_->handle());
  if (cmd == nullptr) {
    spdlog::error("MinimapRenderer: SDL_AcquireGPUCommandBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  bool complete = false;
  if (!renderIntoTarget(cmd, *staging_, target, view_width, view_height, params,
                        false, complete)) {
    SDL_CancelGPUCommandBuffer(cmd);
    return false;
  }
  if (!SDL_SubmitGPUCommandBuffer(cmd)) {
    spdlog::error("MinimapRenderer: SDL_SubmitGPUCommandBuffer failed: {}",
                  SDL_GetError());
    abortPendingUploads();
    return false;
  }
  commitPendingUploads();
  out_complete = complete;
  return target.isValid();
}

MinimapRenderer::RenderViewParams
MinimapRenderer::makeDefaultParams(bool allow_dirty_refresh) const noexcept {
  return {map_, client_data_, viewport_.center_x,
          viewport_.center_y, viewport_.floor, viewport_.zoom_step,
          show_all_floors_, floor_visibility_mode_, allow_dirty_refresh};
}

bool MinimapRenderer::evaluateUpdateSchedule(int view_width, int view_height,
                                             bool &out_allow_dirty_refresh) {
  out_allow_dirty_refresh = false;
  if (view_width <= 0 || view_height <= 0 || !isInitialized()) {
    return false;
  }
  if (viewport_.setViewportSize(view_width, view_height)) {
    view_dirty_ = true;
  }

  bool content_dirty = false;
  if (map_ != nullptr) {
    const uint64_t map_id = map_->getInstanceId();
    const uint64_t client_key = makeClientKey(client_data_);
    if (map_id != last_rendered_map_id_) {
      content_dirty = true;
    } else if (client_key != last_rendered_client_key_) {
      content_dirty = true;
      view_dirty_ = true;
    } else {
      const int16_t clamped_floor = std::clamp<int16_t>(
          viewport_.floor, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR);
      const Core::FloorVisibilityRange range =
          Core::FloorIterator::calculateRangeWithToggle(
              clamped_floor, show_all_floors_, floor_visibility_mode_);
      for (int z = range.start_z; z >= clamped_floor; --z) {
        if (map_->getFloorContentVersion(static_cast<int16_t>(z)) !=
            last_rendered_floor_versions_[static_cast<size_t>(z)]) {
          content_dirty = true;
          break;
        }
      }
    }
  }

  if (!view_dirty_ && !content_dirty) {
    return false;
  }
  if (view_dirty_) {
    out_allow_dirty_refresh = true;
    return true;
  }

  const auto now = std::chrono::steady_clock::now();
  const bool delay_elapsed =
      (update_delay_ms_ <= 0) || !last_dirty_sync_.has_value() ||
      (std::chrono::duration_cast<std::chrono::milliseconds>(
           now - *last_dirty_sync_)
           .count() >= update_delay_ms_);
  if (!delay_elapsed) {
    return false;
  }
  out_allow_dirty_refresh = true;
  return true;
}

bool MinimapRenderer::renderViewTo(GpuFrameContext &frame_ctx,
                                   GpuRenderTarget &target, int view_width,
                                   int view_height,
                                   const RenderViewParams &params) {
  if (frame_ctx.activeSwapchainRenderPass() != nullptr) {
    spdlog::error("MinimapRenderer::renderViewTo: cannot render offscreen while "
                  "swapchain render pass is active");
    return false;
  }
  GpuStagingRing *ring =
      frame_ctx.stagingRing() ? frame_ctx.stagingRing() : staging_;
  bool complete = false;
  return ring != nullptr &&
         renderIntoTarget(frame_ctx.commandBuffer(), *ring, target, view_width,
                          view_height, params, true, complete) &&
         complete;
}

void MinimapRenderer::evictStaleClientCaches() {
  if (map_ == nullptr) {
    return;
  }
  const uint64_t map_id = map_->getInstanceId();
  const uint64_t client_key = makeClientKey(client_data_);
  if (last_rendered_map_id_ == map_id &&
      client_key != last_rendered_client_key_) {
    page_cache_.evictMap(map_id);
    overview_cache_.evictMap(map_id);
    last_rendered_client_key_ = client_key;
    last_rendered_floor_versions_.fill(0u);
    view_dirty_ = true;
  }
}

void MinimapRenderer::update(GpuFrameContext &frame_ctx, int view_width,
                             int view_height) {
  bool allow_dirty_refresh = false;
  if (!evaluateUpdateSchedule(view_width, view_height, allow_dirty_refresh)) {
    return;
  }
  if (frame_ctx.activeSwapchainRenderPass() != nullptr) {
    spdlog::error("MinimapRenderer::update: cannot render offscreen while "
                  "swapchain render pass is active");
    return;
  }
  GpuStagingRing *ring =
      frame_ctx.stagingRing() ? frame_ctx.stagingRing() : staging_;
  if (ring == nullptr) {
    return;
  }
  evictStaleClientCaches();
  bool complete = false;
  if (renderIntoTarget(frame_ctx.commandBuffer(), *ring, render_target_,
                       viewport_.view_width, viewport_.view_height,
                       makeDefaultParams(allow_dirty_refresh), true,
                       complete) &&
      complete) {
    view_dirty_ = false;
    last_dirty_sync_ = std::chrono::steady_clock::now();
    if (allow_dirty_refresh) {
      recordRenderedVersions();
    }
  }
}

bool MinimapRenderer::captureCleanRgba(std::vector<uint8_t> &out_rgba,
                                       int &out_w, int &out_h) {
  if (viewport_.view_width <= 0 || viewport_.view_height <= 0 ||
      !isInitialized()) {
    return false;
  }
  evictStaleClientCaches();
  bool complete = false;
  if (!renderIntoTargetStandalone(render_target_, viewport_.view_width,
                                  viewport_.view_height,
                                  makeDefaultParams(true), complete) ||
      !render_target_.isValid()) {
    return false;
  }
  if (complete) {
    view_dirty_ = false;
    last_dirty_sync_ = std::chrono::steady_clock::now();
    recordRenderedVersions();
  }

  out_w = render_target_.getWidth();
  out_h = render_target_.getHeight();
  return GpuReadback::downloadTextureRgba(
      *device_, render_target_.texture(), static_cast<uint32_t>(out_w),
      static_cast<uint32_t>(out_h), out_rgba);
}

void MinimapRenderer::forgetMap(const Domain::ChunkedMap *map) {
  if (map) {
    forgetMap(map->getInstanceId());
  }
}

void MinimapRenderer::forgetMap(uint64_t map_key) {
  page_cache_.evictMap(map_key);
  overview_cache_.evictMap(map_key);
  if (last_rendered_map_id_ == map_key) {
    last_rendered_map_id_ = 0u;
    last_rendered_client_key_ = 0u;
    last_rendered_floor_versions_.fill(0u);
    view_dirty_ = true;
  }
}

void MinimapRenderer::releaseGpuResources() {
  page_cache_.clear();
  overview_cache_.clear();
  palette_tex_.reset();
  staged_new_palette_ = false;
  vertex_buffer_.reset();
  vertex_buffer_capacity_ = 0u;
  render_target_.reset();
  vertices_scratch_.clear();
  draws_scratch_.clear();
  pending_tex_uploads_.clear();
  staged_vb_transfer_ = nullptr;
  staged_vb_offset_ = 0u;
  staged_vb_bytes_ = 0u;
  // Preserve logical viewport dimensions across shutdown()/initialize().
  last_dirty_sync_.reset();
  last_rendered_map_id_ = 0u;
  last_rendered_client_key_ = 0u;
  last_rendered_floor_versions_.fill(0u);
  view_dirty_ = true;
}

} // namespace MapEditor::Rendering
