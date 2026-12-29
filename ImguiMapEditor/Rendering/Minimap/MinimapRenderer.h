#pragma once

#include "Core/FloorVisibilityMode.h"
#include "Core/TextureHandle.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuTexture.h"
#include "Rendering/Minimap/IMinimapDataSource.h"
#include "Rendering/Minimap/MinimapColorTable.h"
#include "Rendering/Minimap/MinimapOverviewCache.h"
#include "Rendering/Minimap/MinimapPageCache.h"
#include <SDL3/SDL_gpu.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace MapEditor {
namespace Rendering {

class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;

/**
 * GPU-paged minimap renderer (SDL_GPU).
 * - Sparse 512x512 R8_UNORM pages (16x16 chunks) with Chunk::getContentVersion() sync
 * - Coarse 1:8 overview LOD layer for zoomed-out / Fit Map views on massive maps
 * - Exact 16 RME Redux zoom steps (16.0 .. 0.0625 tiles/pixel)
 * - Continuous double camera coordinates + cursor-anchored zoom
 * - Multi-floor compositing with 0.45 lower-floor dimming shade
 * - Top-down ortho projection matching SDL_GPU render target & GpuReadback orientation
 */
class MinimapRenderer {
public:
  static constexpr int NUM_ZOOM_STEPS = 16;
  static constexpr int DEFAULT_ZOOM_STEP = 8; // 1:1 (1.0 tile/pixel)
  static constexpr double OVERVIEW_THRESHOLD_TPP = 6.0;

  static constexpr std::array<double, NUM_ZOOM_STEPS> kZoomFactors = {
      16.0, 12.0, 8.0,   6.0,  4.0,   3.0,    2.0,   1.5,
      1.0,  0.75, 0.5,   0.375, 0.25, 0.1875, 0.125, 0.0625};

  struct VisibleWorldRect {
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
  };

  struct RenderViewParams {
    IMinimapDataSource *data_source = nullptr; // optional; falls back to data_source_
    double center_x = 0.0;
    double center_y = 0.0;
    int16_t floor = 7;
    int zoom_step = DEFAULT_ZOOM_STEP;
    bool show_all_floors = true;
    Core::FloorVisibilityMode floor_visibility_mode =
        Core::FloorVisibilityMode::ClientVisible;
    bool allow_dirty_refresh = true;
  };

  MinimapRenderer() = default;
  ~MinimapRenderer();

  MinimapRenderer(const MinimapRenderer &) = delete;
  MinimapRenderer &operator=(const MinimapRenderer &) = delete;

  [[nodiscard]] bool initialize(GpuDevice &device, GpuPipelineCache &pipelines,
                                GpuStagingRing &staging);
  void shutdown() noexcept;
  [[nodiscard]] bool isInitialized() const noexcept {
    return device_ != nullptr && pipelines_ != nullptr && staging_ != nullptr;
  }

  void setDataSource(IMinimapDataSource *source);
  IMinimapDataSource *getDataSource() const noexcept { return data_source_; }
  void setFramebufferScale(float sx, float sy) noexcept;
  [[nodiscard]] float getFramebufferScaleX() const noexcept {
    return fb_scale_x_;
  }
  [[nodiscard]] float getFramebufferScaleY() const noexcept {
    return fb_scale_y_;
  }

  void setViewCenter(double x, double y);
  void panByPixels(double dx, double dy);
  void setFloor(int16_t floor);
  void setShowAllFloors(bool show_all);
  void setFloorVisibilityMode(Core::FloorVisibilityMode mode);
  void setUpdateDelayMs(int delay_ms);

  void zoomIn();
  void zoomOut();
  void setZoomStep(int step);
  void zoomAtScreenPoint(int delta_steps, double local_x, double local_y);

  void syncZoomToViewport(double vis_tiles_w, double vis_tiles_h,
                          int view_width, int view_height);
  void forceRefresh() noexcept { view_dirty_ = true; }

  void update(GpuFrameContext &frame_ctx, int view_width, int view_height);
  void update(int view_width, int view_height);

  [[nodiscard]] bool renderViewTo(GpuFrameContext &frame_ctx,
                                  GpuRenderTarget &target, int view_width,
                                  int view_height,
                                  const RenderViewParams &params);
  [[nodiscard]] bool renderViewTo(GpuRenderTarget &target, int view_width,
                                  int view_height,
                                  const RenderViewParams &params);

  void prepare(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
               int view_width, int view_height,
               const RenderViewParams &params);
  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              const GpuRenderTarget &target) const;

  bool captureCleanRgba(std::vector<uint8_t> &out_rgba, int &out_w, int &out_h);

  void forgetMap(uint64_t map_key);
  void releaseGpuResources();

  [[nodiscard]] Core::TextureHandle getTextureHandle() const noexcept;
  [[nodiscard]] SDL_GPUTexture *getTexture() const noexcept {
    return render_target_.isValid() ? render_target_.texture() : nullptr;
  }
  [[nodiscard]] const GpuRenderTarget &getRenderTarget() const noexcept {
    return render_target_;
  }
  [[nodiscard]] double getCenterX() const noexcept { return center_x_; }
  [[nodiscard]] double getCenterY() const noexcept { return center_y_; }
  [[nodiscard]] int16_t getFloor() const noexcept { return floor_; }
  [[nodiscard]] bool isShowAllFloors() const noexcept {
    return show_all_floors_;
  }
  [[nodiscard]] int getZoomStep() const noexcept { return zoom_step_; }
  [[nodiscard]] double getTilesPerPixel() const noexcept {
    return kZoomFactors[zoom_step_];
  }
  [[nodiscard]] std::string getZoomLabel() const;
  [[nodiscard]] std::string getZoomRatioString() const;
  [[nodiscard]] std::string getZoomString() const { return getZoomRatioString(); }
  [[nodiscard]] VisibleWorldRect getVisibleWorldRect() const noexcept;

  void screenToWorld(double sx, double sy, int32_t &world_x,
                     int32_t &world_y) const;
  void worldToScreen(double world_x, double world_y, float &sx,
                     float &sy) const;
  void worldToScreen(int32_t world_x, int32_t world_y, int &sx, int &sy) const;

  [[nodiscard]] size_t getCachedPageCount() const noexcept {
    return page_cache_.getCachedPageCount();
  }
  [[nodiscard]] size_t getCachedOverviewPageCount() const noexcept {
    return overview_cache_.getCachedPageCount();
  }

private:
  struct MinimapVertex {
    float x = 0.0f;
    float y = 0.0f;
    float u = 0.0f;
    float v = 0.0f;
  };
  static_assert(sizeof(MinimapVertex) == 16);

  struct DrawCommand {
    uint32_t first_vertex = 0u;
    uint32_t vertex_count = 6u;
    SDL_GPUTexture *index_texture = nullptr;
    int32_t mode = 0; // 0 = indexed palette, 1 = solid shade
    glm::vec4 solid_color{0.0f};
  };

  [[nodiscard]] static VisibleWorldRect
  computeVisibleWorldRect(double center_x, double center_y, int view_width,
                          int view_height, double tpp) noexcept;

  [[nodiscard]] bool ensurePaletteTexture(SDL_GPUCopyPass *copy_pass,
                                          GpuStagingRing &staging);
  [[nodiscard]] bool ensureVertexBuffer(uint32_t required_bytes);

  [[nodiscard]] bool renderIntoTarget(SDL_GPUCommandBuffer *cmd,
                                      GpuStagingRing &staging,
                                      GpuRenderTarget &target, int view_width,
                                      int view_height,
                                      const RenderViewParams &params);
  [[nodiscard]] bool renderIntoTargetStandalone(GpuRenderTarget &target,
                                                int view_width,
                                                int view_height,
                                                const RenderViewParams &params);
  [[nodiscard]] RenderViewParams
  makeDefaultParams(bool allow_dirty_refresh) const noexcept;
  [[nodiscard]] bool evaluateUpdateSchedule(int view_width, int view_height,
                                            bool &out_dirty_tick);

  void appendQuad(float x0, float y0, float x1, float y1, float u0, float v0,
                  float u1, float v1, SDL_GPUTexture *index_texture,
                  int32_t mode, const glm::vec4 &solid_color);
  void prepareFloorChunked(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
                           const Domain::ChunkedMap &map,
                           const Services::ClientDataService *client_data,
                           uint64_t map_key, int16_t floor,
                           const VisibleWorldRect &vis, double tpp,
                           bool use_overview, bool allow_dirty_refresh);
  void prepareFloorFallback(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
                            IMinimapDataSource &source, int view_width,
                            int view_height, int16_t floor,
                            const VisibleWorldRect &vis, double tpp);

  GpuDevice *device_ = nullptr;
  GpuPipelineCache *pipelines_ = nullptr;
  GpuStagingRing *staging_ = nullptr;
  IMinimapDataSource *data_source_ = nullptr;

  double center_x_ = 0.0;
  double center_y_ = 0.0;
  int16_t floor_ = 7;
  int zoom_step_ = DEFAULT_ZOOM_STEP;
  bool show_all_floors_ = true;
  Core::FloorVisibilityMode floor_visibility_mode_ =
      Core::FloorVisibilityMode::ClientVisible;
  int update_delay_ms_ = 200;

  int view_width_ = 0;
  int view_height_ = 0;
  float fb_scale_x_ = 1.0f;
  float fb_scale_y_ = 1.0f;
  bool view_dirty_ = true;
  std::chrono::steady_clock::time_point last_dirty_sync_{};

  GpuRenderTarget render_target_;
  GpuTexture palette_tex_;
  std::array<GpuTexture, 16> fallback_textures_;
  GpuBuffer vertex_buffer_;
  uint32_t vertex_buffer_capacity_ = 0u;

  MinimapPageCache page_cache_;
  MinimapOverviewCache overview_cache_;
  std::vector<uint8_t> fallback_buf_;
  std::vector<MinimapVertex> vertices_scratch_;
  std::vector<DrawCommand> draws_scratch_;
};

} // namespace Rendering
} // namespace MapEditor
