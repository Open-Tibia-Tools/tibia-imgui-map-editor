#include "Rendering/Minimap/MinimapRenderer.h"

#include "Core/Config.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Visibility/FloorIterator.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

constexpr float kMinimapShadeAlpha = 0.45f;

struct alignas(16) MinimapFragUniforms {
  glm::vec4 solid_color{0.0f};
  int32_t mode = 0;
  int32_t pad[3]{0, 0, 0};
};
static_assert(sizeof(MinimapFragUniforms) == 32);

} // namespace

MinimapRenderer::~MinimapRenderer() { shutdown(); }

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

void MinimapRenderer::setDataSource(IMinimapDataSource *source) {
  if (data_source_ != source) {
    data_source_ = source;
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
  if (std::abs(center_x_ - x) > 1e-6 || std::abs(center_y_ - y) > 1e-6) {
    center_x_ = x;
    center_y_ = y;
    view_dirty_ = true;
  }
}

void MinimapRenderer::panByPixels(double dx, double dy) {
  const double tpp = getTilesPerPixel();
  setViewCenter(center_x_ - dx * tpp, center_y_ - dy * tpp);
}

void MinimapRenderer::setFloor(int16_t floor) {
  floor = std::clamp<int16_t>(floor, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR);
  if (floor_ != floor) {
    floor_ = floor;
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

void MinimapRenderer::setUpdateDelayMs(int delay_ms) { update_delay_ms_ = std::clamp(delay_ms, 50, 5000); }
void MinimapRenderer::zoomIn() { setZoomStep(zoom_step_ + 1); }
void MinimapRenderer::zoomOut() { setZoomStep(zoom_step_ - 1); }

void MinimapRenderer::setZoomStep(int step) {
  step = std::clamp(step, 0, NUM_ZOOM_STEPS - 1);
  if (zoom_step_ != step) {
    zoom_step_ = step;
    view_dirty_ = true;
  }
}

void MinimapRenderer::zoomAtScreenPoint(int delta_steps, double local_x,
                                        double local_y) {
  const int new_step =
      std::clamp(zoom_step_ + delta_steps, 0, NUM_ZOOM_STEPS - 1);
  if (new_step == zoom_step_) {
    return;
  }
  const double old_tpp = kZoomFactors[zoom_step_];
  const double new_tpp = kZoomFactors[new_step];
  const double off_x = local_x - static_cast<double>(view_width_) * 0.5;
  const double off_y = local_y - static_cast<double>(view_height_) * 0.5;
  const double world_x = center_x_ + off_x * old_tpp;
  const double world_y = center_y_ + off_y * old_tpp;

  zoom_step_ = new_step;
  center_x_ = world_x - off_x * new_tpp;
  center_y_ = world_y - off_y * new_tpp;
  view_dirty_ = true;
}

void MinimapRenderer::syncZoomToViewport(double vis_tiles_w,
                                         double vis_tiles_h, int view_width,
                                         int view_height) {
  if (vis_tiles_w <= 0.0 || vis_tiles_h <= 0.0 || view_width <= 0 ||
      view_height <= 0) {
    return;
  }
  const double base_tpp = std::max(vis_tiles_w / static_cast<double>(view_width),
                                   vis_tiles_h / static_cast<double>(view_height));
  const double target_tpp = base_tpp * 1.15;
  int best_step = 0;
  for (int i = NUM_ZOOM_STEPS - 1; i >= 0; --i) {
    if (kZoomFactors[i] >= target_tpp) {
      best_step = i;
      break;
    }
  }
  setZoomStep(best_step);
}

std::string MinimapRenderer::getZoomLabel() const { return std::to_string(zoom_step_ + 1); }

std::string MinimapRenderer::getZoomRatioString() const {
  const double tpp = getTilesPerPixel();
  if (tpp >= 1.0) {
    const int ratio = static_cast<int>(std::lround(tpp));
    return (std::abs(tpp - ratio) < 0.01) ? std::format("1:{}", ratio)
                                          : std::format("1:{:.1f}", tpp);
  }
  const double ppt = 1.0 / tpp;
  const int mag = static_cast<int>(std::lround(ppt));
  return (std::abs(ppt - mag) < 0.01) ? std::format("x{}", mag)
                                      : std::format("x{:.1f}", ppt);
}

MinimapRenderer::VisibleWorldRect
MinimapRenderer::computeVisibleWorldRect(double center_x, double center_y,
                                         int view_width, int view_height,
                                         double tpp) noexcept {
  const double half_w = static_cast<double>(view_width) * 0.5 * tpp;
  const double half_h = static_cast<double>(view_height) * 0.5 * tpp;
  return {center_x - half_w, center_y - half_h, center_x + half_w,
          center_y + half_h};
}

MinimapRenderer::VisibleWorldRect
MinimapRenderer::getVisibleWorldRect() const noexcept {
  return computeVisibleWorldRect(center_x_, center_y_, view_width_,
                                 view_height_, getTilesPerPixel());
}

void MinimapRenderer::screenToWorld(double sx, double sy, int32_t &world_x,
                                    int32_t &world_y) const {
  const VisibleWorldRect vis = getVisibleWorldRect();
  const double tpp = getTilesPerPixel();
  world_x = static_cast<int32_t>(std::floor(vis.min_x + sx * tpp));
  world_y = static_cast<int32_t>(std::floor(vis.min_y + sy * tpp));
}

void MinimapRenderer::worldToScreen(double world_x, double world_y, float &sx,
                                    float &sy) const {
  const VisibleWorldRect vis = getVisibleWorldRect();
  const double tpp = getTilesPerPixel();
  sx = static_cast<float>((world_x - vis.min_x) / tpp);
  sy = static_cast<float>((world_y - vis.min_y) / tpp);
}

void MinimapRenderer::worldToScreen(int32_t world_x, int32_t world_y, int &sx,
                                    int &sy) const {
  float fx = 0.0f;
  float fy = 0.0f;
  worldToScreen(static_cast<double>(world_x), static_cast<double>(world_y), fx,
                fy);
  sx = static_cast<int>(std::lround(fx));
  sy = static_cast<int>(std::lround(fy));
}

Core::TextureHandle MinimapRenderer::getTextureHandle() const noexcept {
  return render_target_.isValid()
             ? Core::TextureHandle::fromPtr(render_target_.texture())
             : Core::TextureHandle{};
}

bool MinimapRenderer::ensurePaletteTexture(SDL_GPUCopyPass *copy_pass,
                                           GpuStagingRing &staging) {
  if (palette_tex_.isValid()) {
    return true;
  }
  if (device_ == nullptr || !device_->isValid() || copy_pass == nullptr) {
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
  staging.unmapAll();

  SDL_GPUTextureTransferInfo src{alloc.transfer_buffer, alloc.offset, 256u, 1u};
  SDL_GPUTextureRegion dst{palette_tex_.handle(), 0u, 0u, 0u, 0u, 0u, 256u, 1u,
                           1u};
  SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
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
    SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data, uint64_t map_key,
    int16_t floor, const VisibleWorldRect &vis, double tpp, bool use_overview,
    bool allow_dirty_refresh) {
  const int32_t page_span = use_overview
                                ? MinimapOverviewCache::WORLD_PAGE_SIZE
                                : MinimapPageCache::PAGE_SIZE;
  const int32_t px_min = MinimapPageCache::floorDiv(
      static_cast<int32_t>(std::floor(vis.min_x)), page_span);
  const int32_t py_min = MinimapPageCache::floorDiv(
      static_cast<int32_t>(std::floor(vis.min_y)), page_span);
  const int32_t px_max = MinimapPageCache::floorDiv(
      static_cast<int32_t>(std::ceil(vis.max_x)), page_span);
  const int32_t py_max = MinimapPageCache::floorDiv(
      static_cast<int32_t>(std::ceil(vis.max_y)), page_span);

  SDL_GPUDevice *raw_dev = device_->handle();
  for (int32_t py = py_min; py <= py_max; ++py) {
    for (int32_t px = px_min; px <= px_max; ++px) {
      SDL_GPUTexture *tex =
          use_overview
              ? overview_cache_.syncAndGetPage(
                    raw_dev, copy_pass, staging, map, client_data, map_key,
                    floor, px, py, allow_dirty_refresh)
              : page_cache_.syncAndGetPage(raw_dev, copy_pass, staging, map,
                                           client_data, map_key, floor, px, py,
                                           allow_dirty_refresh);
      if (tex == nullptr) {
        continue;
      }
      const double wx0 = static_cast<double>(px) * page_span;
      const double wy0 = static_cast<double>(py) * page_span;
      const float sx0 = static_cast<float>((wx0 - vis.min_x) / tpp);
      const float sy0 = static_cast<float>((wy0 - vis.min_y) / tpp);
      const float sx1 = static_cast<float>((wx0 + page_span - vis.min_x) / tpp);
      const float sy1 = static_cast<float>((wy0 + page_span - vis.min_y) / tpp);
      appendQuad(sx0, sy0, sx1, sy1, 0.0f, 0.0f, 1.0f, 1.0f, tex, 0,
                 glm::vec4{0.0f});
    }
  }
}

void MinimapRenderer::prepareFloorFallback(SDL_GPUCopyPass *copy_pass,
                                           GpuStagingRing &staging,
                                           IMinimapDataSource &source,
                                           int view_width, int view_height,
                                           int16_t floor,
                                           const VisibleWorldRect &vis,
                                           double tpp) {
  if (floor < 0 || floor >= static_cast<int16_t>(fallback_textures_.size())) {
    return;
  }

  const size_t count =
      static_cast<size_t>(view_width) * static_cast<size_t>(view_height);
  fallback_buf_.resize(count);
  for (int y = 0; y < view_height; ++y) {
    const int32_t wy =
        static_cast<int32_t>(std::floor(vis.min_y + (y + 0.5) * tpp));
    for (int x = 0; x < view_width; ++x) {
      const int32_t wx =
          static_cast<int32_t>(std::floor(vis.min_x + (x + 0.5) * tpp));
      fallback_buf_[static_cast<size_t>(y) * static_cast<size_t>(view_width) +
                    static_cast<size_t>(x)] = source.getTileColor(wx, wy, floor);
    }
  }

  GpuTexture &fb_tex = fallback_textures_[static_cast<size_t>(floor)];
  if (!fb_tex.isValid() || fb_tex.width() != static_cast<uint32_t>(view_width) ||
      fb_tex.height() != static_cast<uint32_t>(view_height)) {
    if (!fb_tex.create2D(device_->handle(), static_cast<uint32_t>(view_width),
                         static_cast<uint32_t>(view_height),
                         SDL_GPU_TEXTUREFORMAT_R8_UNORM,
                         SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
      return;
    }
  }

  const uint32_t src_row_bytes = static_cast<uint32_t>(view_width);
  const uint32_t dst_row_bytes = (src_row_bytes + 255u) & ~255u;
  const uint32_t total_bytes =
      dst_row_bytes * static_cast<uint32_t>(view_height);
  const GpuStagingRing::Allocation alloc = staging.allocate(total_bytes, 512u);
  if (!alloc.isValid()) {
    return;
  }

  auto *dst_ptr = static_cast<uint8_t *>(alloc.cpu_ptr);
  if (dst_row_bytes == src_row_bytes) {
    std::memcpy(dst_ptr, fallback_buf_.data(), total_bytes);
  } else {
    for (uint32_t row = 0u; row < static_cast<uint32_t>(view_height); ++row) {
      std::memcpy(dst_ptr + static_cast<size_t>(row) * dst_row_bytes,
                  fallback_buf_.data() +
                      static_cast<size_t>(row) * src_row_bytes,
                  src_row_bytes);
    }
  }
  staging.unmapAll();

  SDL_GPUTextureTransferInfo src{alloc.transfer_buffer, alloc.offset,
                                 dst_row_bytes,
                                 static_cast<Uint32>(view_height)};
  SDL_GPUTextureRegion dst{fb_tex.handle(), 0u, 0u, 0u, 0u, 0u,
                           static_cast<Uint32>(view_width),
                           static_cast<Uint32>(view_height), 1u};
  SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
  appendQuad(0.0f, 0.0f, static_cast<float>(view_width),
             static_cast<float>(view_height), 0.0f, 0.0f, 1.0f, 1.0f,
             fb_tex.handle(), 0, glm::vec4{0.0f});
}

void MinimapRenderer::prepare(SDL_GPUCopyPass *copy_pass,
                              GpuStagingRing &staging, int view_width,
                              int view_height, const RenderViewParams &params) {
  vertices_scratch_.clear();
  draws_scratch_.clear();

  if (copy_pass == nullptr || !isInitialized() || view_width <= 0 ||
      view_height <= 0 || !ensurePaletteTexture(copy_pass, staging)) {
    return;
  }

  IMinimapDataSource *source =
      params.data_source ? params.data_source : data_source_;
  if (!source) {
    return;
  }

  const int clamped_zoom = std::clamp(params.zoom_step, 0, NUM_ZOOM_STEPS - 1);
  const int16_t clamped_floor = std::clamp<int16_t>(
      params.floor, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR);
  const double tpp = kZoomFactors[static_cast<size_t>(clamped_zoom)];
  const VisibleWorldRect vis = computeVisibleWorldRect(
      params.center_x, params.center_y, view_width, view_height, tpp);
  const FloorRange range = FloorIterator::calculateRangeWithToggle(
      clamped_floor, params.show_all_floors, params.floor_visibility_mode);
  const bool use_overview = tpp >= OVERVIEW_THRESHOLD_TPP;
  const Domain::ChunkedMap *chunked_map = source->getChunkedMap();
  const Services::ClientDataService *client_data = source->getClientData();
  const uint64_t map_key = source->getMapKey();

  for (int z = range.start_z; z >= clamped_floor; --z) {
    if (z == clamped_floor && params.show_all_floors &&
        clamped_floor < range.start_z) {
      appendQuad(0.0f, 0.0f, static_cast<float>(view_width),
                 static_cast<float>(view_height), 0.0f, 0.0f, 1.0f, 1.0f,
                 nullptr, 1, glm::vec4(0.0f, 0.0f, 0.0f, kMinimapShadeAlpha));
    }
    if (chunked_map) {
      prepareFloorChunked(copy_pass, staging, *chunked_map, client_data,
                          map_key, static_cast<int16_t>(z), vis, tpp,
                          use_overview, params.allow_dirty_refresh);
    } else {
      prepareFloorFallback(copy_pass, staging, *source, view_width, view_height,
                           static_cast<int16_t>(z), vis, tpp);
    }
  }

  if (vertices_scratch_.empty()) {
    return;
  }
  const uint32_t vb_bytes =
      static_cast<uint32_t>(vertices_scratch_.size() * sizeof(MinimapVertex));
  if (!ensureVertexBuffer(vb_bytes)) {
    draws_scratch_.clear();
    return;
  }
  const GpuStagingRing::Allocation alloc = staging.allocate(vb_bytes, 16u);
  if (!alloc.isValid()) {
    draws_scratch_.clear();
    return;
  }
  std::memcpy(alloc.cpu_ptr, vertices_scratch_.data(), vb_bytes);
  staging.unmapAll();

  SDL_GPUTransferBufferLocation src{alloc.transfer_buffer, alloc.offset};
  SDL_GPUBufferRegion dst{vertex_buffer_.get(), 0u, vb_bytes};
  SDL_UploadToGPUBuffer(copy_pass, &src, &dst, true);
}

void MinimapRenderer::record(SDL_GPUCommandBuffer *cmd,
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

  for (const DrawCommand &dc : draws_scratch_) {
    const MinimapFragUniforms frag{dc.solid_color, dc.mode, {0, 0, 0}};
    SDL_PushGPUFragmentUniformData(cmd, 0u, &frag, sizeof(frag));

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

bool MinimapRenderer::renderIntoTarget(SDL_GPUCommandBuffer *cmd,
                                       GpuStagingRing &staging,
                                       GpuRenderTarget &target, int view_width,
                                       int view_height,
                                       const RenderViewParams &params) {
  if (!isInitialized() || cmd == nullptr || view_width <= 0 ||
      view_height <= 0) {
    return false;
  }

  const int phys_w = std::max(1, static_cast<int>(std::lround(static_cast<double>(view_width) * fb_scale_x_)));
  const int phys_h = std::max(1, static_cast<int>(std::lround(static_cast<double>(view_height) * fb_scale_y_)));

  target.setDevice(device_->handle());
  target.setClearColorHint(0.0f, 0.0f, 0.0f, 1.0f);
  if (!target.resize(phys_w, phys_h, static_cast<float>(view_width), static_cast<float>(view_height))) {
    return false;
  }

  staging.unmapAll();
  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  if (copy_pass == nullptr) {
    spdlog::error("MinimapRenderer: SDL_BeginGPUCopyPass failed: {}", SDL_GetError());
    return false;
  }
  prepare(copy_pass, staging, view_width, view_height, params);
  SDL_EndGPUCopyPass(copy_pass);
  staging.unmapAll();

  const SDL_GPUColorTargetInfo color_target = target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *render_pass = SDL_BeginGPURenderPass(cmd, &color_target, 1u, nullptr);
  if (render_pass == nullptr) {
    spdlog::error("MinimapRenderer: SDL_BeginGPURenderPass failed: {}", SDL_GetError());
    return false;
  }
  record(cmd, render_pass, target);
  SDL_EndGPURenderPass(render_pass);
  return target.isValid();
}

bool MinimapRenderer::renderIntoTargetStandalone(GpuRenderTarget &target,
                                                 int view_width,
                                                 int view_height,
                                                 const RenderViewParams &params) {
  if (!isInitialized() || view_width <= 0 || view_height <= 0) {
    return false;
  }
  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device_->handle());
  if (cmd == nullptr) {
    spdlog::error("MinimapRenderer: SDL_AcquireGPUCommandBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  if (!renderIntoTarget(cmd, *staging_, target, view_width, view_height,
                        params)) {
    SDL_CancelGPUCommandBuffer(cmd);
    return false;
  }
  if (!SDL_SubmitGPUCommandBuffer(cmd)) {
    spdlog::error("MinimapRenderer: SDL_SubmitGPUCommandBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  return target.isValid();
}

MinimapRenderer::RenderViewParams
MinimapRenderer::makeDefaultParams(bool allow_dirty_refresh) const noexcept {
  return {data_source_, center_x_, center_y_, floor_, zoom_step_,
          show_all_floors_, floor_visibility_mode_, allow_dirty_refresh};
}

bool MinimapRenderer::evaluateUpdateSchedule(int view_width, int view_height,
                                             bool &out_dirty_tick) {
  if (view_width <= 0 || view_height <= 0 || !isInitialized()) {
    return false;
  }
  if (view_width != view_width_ || view_height != view_height_) {
    view_width_ = view_width;
    view_height_ = view_height;
    view_dirty_ = true;
  }

  const auto now = std::chrono::steady_clock::now();
  const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              now - last_dirty_sync_)
                              .count();
  out_dirty_tick = (last_dirty_sync_.time_since_epoch().count() == 0) ||
                   (elapsed_ms >= update_delay_ms_);

  if (!view_dirty_ && !out_dirty_tick) {
    return false;
  }
  if (out_dirty_tick) {
    last_dirty_sync_ = now;
  }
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
  return ring != nullptr &&
         renderIntoTarget(frame_ctx.commandBuffer(), *ring, target, view_width,
                          view_height, params);
}

bool MinimapRenderer::renderViewTo(GpuRenderTarget &target, int view_width,
                                   int view_height,
                                   const RenderViewParams &params) {
  return renderIntoTargetStandalone(target, view_width, view_height, params);
}

void MinimapRenderer::update(GpuFrameContext &frame_ctx, int view_width,
                             int view_height) {
  bool dirty_tick = false;
  if (!evaluateUpdateSchedule(view_width, view_height, dirty_tick)) {
    return;
  }
  if (frame_ctx.activeSwapchainRenderPass() != nullptr) {
    spdlog::error("MinimapRenderer::update: cannot render offscreen while "
                  "swapchain render pass is active");
    return;
  }
  GpuStagingRing *ring =
      frame_ctx.stagingRing() ? frame_ctx.stagingRing() : staging_;
  if (ring != nullptr &&
      renderIntoTarget(frame_ctx.commandBuffer(), *ring, render_target_,
                       view_width_, view_height_,
                       makeDefaultParams(dirty_tick))) {
    view_dirty_ = false;
  }
}

void MinimapRenderer::update(int view_width, int view_height) {
  bool dirty_tick = false;
  if (!evaluateUpdateSchedule(view_width, view_height, dirty_tick)) {
    return;
  }
  if (renderIntoTargetStandalone(render_target_, view_width_, view_height_,
                                 makeDefaultParams(dirty_tick))) {
    view_dirty_ = false;
  }
}

bool MinimapRenderer::captureCleanRgba(std::vector<uint8_t> &out_rgba,
                                       int &out_w, int &out_h) {
  if (view_width_ <= 0 || view_height_ <= 0 || !isInitialized()) {
    return false;
  }
  last_dirty_sync_ = std::chrono::steady_clock::now();
  if (!renderIntoTargetStandalone(render_target_, view_width_, view_height_,
                                  makeDefaultParams(true)) ||
      !render_target_.isValid()) {
    return false;
  }
  view_dirty_ = false;

  out_w = render_target_.getWidth();
  out_h = render_target_.getHeight();
  return GpuReadback::downloadTextureRgba(
      *device_, render_target_.texture(), static_cast<uint32_t>(out_w),
      static_cast<uint32_t>(out_h), out_rgba);
}

void MinimapRenderer::forgetMap(uint64_t map_key) {
  page_cache_.evictMap(map_key);
  overview_cache_.evictMap(map_key);
}

void MinimapRenderer::releaseGpuResources() {
  page_cache_.clear();
  overview_cache_.clear();
  for (GpuTexture &tex : fallback_textures_) {
    tex.reset();
  }
  palette_tex_.reset();
  vertex_buffer_.reset();
  vertex_buffer_capacity_ = 0u;
  render_target_.reset();
  vertices_scratch_.clear();
  draws_scratch_.clear();
  view_width_ = 0;
  view_height_ = 0;
  view_dirty_ = true;
}

} // namespace MapEditor::Rendering
