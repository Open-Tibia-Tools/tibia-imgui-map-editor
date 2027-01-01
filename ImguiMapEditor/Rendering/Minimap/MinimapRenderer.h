#pragma once

#include "Core/Config.h"
#include "Core/FloorVisibilityMode.h"
#include "Core/TextureHandle.h"
#include "Domain/MinimapColorTable.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuTexture.h"
#include "Rendering/Minimap/MinimapOverviewCache.h"
#include "Rendering/Minimap/MinimapPageCache.h"
#include "Rendering/Minimap/MinimapUploadBatch.h"
#include "Rendering/Minimap/MinimapViewport.h"
#include <SDL3/SDL_gpu.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {
namespace Domain {
class ChunkedMap;
}
namespace Services {
class ClientDataService;
}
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
  static constexpr int NUM_ZOOM_STEPS = MinimapViewport::NUM_ZOOM_STEPS;
  static constexpr int DEFAULT_ZOOM_STEP = MinimapViewport::DEFAULT_ZOOM_STEP;
  static constexpr double OVERVIEW_THRESHOLD_TPP = 6.0;
  static constexpr size_t FLOOR_COUNT =
      static_cast<size_t>(Config::Map::MAX_FLOOR - Config::Map::MIN_FLOOR + 1);
  static constexpr auto kZoomFactors = MinimapViewport::kZoomFactors;

  using VisibleWorldRect = MinimapViewport::VisibleWorldRect;

  struct RenderViewParams {
    const Domain::ChunkedMap *map = nullptr; // optional; falls back to map_
    const Services::ClientDataService *client_data = nullptr;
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

  void setMap(const Domain::ChunkedMap *map,
              const Services::ClientDataService *client_data);
  void setFramebufferScale(float sx, float sy) noexcept;
  void setViewportSize(int view_width, int view_height) noexcept;

  void setViewCenter(double x, double y);
  void panByPixels(double dx, double dy);
  void setFloor(int16_t floor);
  void setShowAllFloors(bool show_all);
  void setFloorVisibilityMode(Core::FloorVisibilityMode mode);
  void setUpdateDelayMs(int delay_ms);

  void zoomIn();
  void zoomOut();
  void setZoomStep(int step);
  [[nodiscard]] bool zoomAtScreenPoint(int delta_steps, double local_x,
                                       double local_y);

  void syncZoomToViewport(double vis_tiles_w, double vis_tiles_h,
                          int view_width, int view_height);
  void forceRefresh() noexcept { view_dirty_ = true; }

  void update(GpuFrameContext &frame_ctx, int view_width, int view_height);

  [[nodiscard]] bool renderViewTo(GpuFrameContext &frame_ctx,
                                  GpuRenderTarget &target, int view_width,
                                  int view_height,
                                  const RenderViewParams &params);

  bool captureCleanRgba(std::vector<uint8_t> &out_rgba, int &out_w, int &out_h);

  void forgetMap(const Domain::ChunkedMap *map);
  void forgetMap(uint64_t map_key);
  void releaseGpuResources();

  [[nodiscard]] Core::TextureHandle getTextureHandle() const noexcept;
  [[nodiscard]] SDL_GPUTexture *getTexture() const noexcept {
    return render_target_.isValid() ? render_target_.texture() : nullptr;
  }
  [[nodiscard]] const GpuRenderTarget &getRenderTarget() const noexcept {
    return render_target_;
  }
  [[nodiscard]] double getCenterX() const noexcept { return viewport_.center_x; }
  [[nodiscard]] double getCenterY() const noexcept { return viewport_.center_y; }
  [[nodiscard]] int16_t getFloor() const noexcept { return viewport_.floor; }
  [[nodiscard]] bool isShowAllFloors() const noexcept {
    return show_all_floors_;
  }
  [[nodiscard]] int getZoomStep() const noexcept { return viewport_.zoom_step; }
  [[nodiscard]] double getTilesPerPixel() const noexcept {
    return viewport_.getTilesPerPixel();
  }
  [[nodiscard]] std::string getZoomLabel() const {
    return viewport_.getZoomLabel();
  }
  [[nodiscard]] std::string getZoomRatioString() const {
    return viewport_.getZoomRatioString();
  }
  [[nodiscard]] VisibleWorldRect getVisibleWorldRect() const noexcept {
    return viewport_.getVisibleWorldRect();
  }

  void screenToWorld(double sx, double sy, int32_t &world_x,
                     int32_t &world_y) const {
    viewport_.screenToWorld(sx, sy, world_x, world_y);
  }
  void worldToScreen(double world_x, double world_y, float &sx,
                     float &sy) const {
    viewport_.worldToScreen(world_x, world_y, sx, sy);
  }
  void worldToScreen(int32_t world_x, int32_t world_y, int &sx, int &sy) const {
    viewport_.worldToScreen(world_x, world_y, sx, sy);
  }

  [[nodiscard]] size_t getCachedPageCount() const noexcept {
    return page_cache_.getCachedPageCount();
  }
  [[nodiscard]] size_t getCachedOverviewPageCount() const noexcept {
    return overview_cache_.getCachedPageCount();
  }
  [[nodiscard]] uint64_t getRenderPassCount() const noexcept {
    return render_pass_count_;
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

  struct StageResult {
    bool scene_ok = false;
    bool all_uploads_staged = false;
  };

  [[nodiscard]] static uint64_t
  makeClientKey(const Services::ClientDataService *client_data) noexcept;

  [[nodiscard]] bool ensurePaletteTexture(GpuStagingRing &staging);
  [[nodiscard]] bool ensureVertexBuffer(uint32_t required_bytes);
  [[nodiscard]] StageResult
  stageSceneAndUploads(GpuStagingRing &staging, int view_width, int view_height,
                       const RenderViewParams &params);
  void commitPendingUploads();
  void abortPendingUploads();
  void recordDraws(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
                   const GpuRenderTarget &target) const;
  void evictStaleClientCaches();
  void recordRenderedVersions() noexcept;

  [[nodiscard]] bool renderIntoTarget(SDL_GPUCommandBuffer *cmd,
                                      GpuStagingRing &staging,
                                      GpuRenderTarget &target, int view_width,
                                      int view_height,
                                      const RenderViewParams &params,
                                      bool commit_caches, bool &out_complete);
  [[nodiscard]] bool renderIntoTargetStandalone(GpuRenderTarget &target,
                                                int view_width,
                                                int view_height,
                                                const RenderViewParams &params,
                                                bool &out_complete);
  [[nodiscard]] RenderViewParams
  makeDefaultParams(bool allow_dirty_refresh) const noexcept;
  [[nodiscard]] bool evaluateUpdateSchedule(int view_width, int view_height,
                                            bool &out_allow_dirty_refresh);

  void appendQuad(float x0, float y0, float x1, float y1, float u0, float v0,
                  float u1, float v1, SDL_GPUTexture *index_texture,
                  int32_t mode, const glm::vec4 &solid_color);
  void prepareFloorChunked(GpuStagingRing &staging,
                           const Domain::ChunkedMap &map,
                           const Services::ClientDataService *client_data,
                           uint64_t map_key, uint64_t client_key, int16_t floor,
                           const VisibleWorldRect &vis, double tpp,
                           bool use_overview, bool allow_dirty_refresh,
                           bool &inout_all_staged);

  GpuDevice *device_ = nullptr;
  GpuPipelineCache *pipelines_ = nullptr;
  GpuStagingRing *staging_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  const Services::ClientDataService *client_data_ = nullptr;

  MinimapViewport viewport_;
  bool show_all_floors_ = true;
  Core::FloorVisibilityMode floor_visibility_mode_ =
      Core::FloorVisibilityMode::ClientVisible;
  int update_delay_ms_ = 16;

  float fb_scale_x_ = 1.0f;
  float fb_scale_y_ = 1.0f;
  bool view_dirty_ = true;
  std::optional<std::chrono::steady_clock::time_point> last_dirty_sync_;
  uint64_t last_rendered_map_id_ = 0u;
  uint64_t last_rendered_client_key_ = 0u;
  uint64_t render_pass_count_ = 0u;
  std::array<uint64_t, FLOOR_COUNT> last_rendered_floor_versions_{};

  GpuRenderTarget render_target_;
  GpuTexture palette_tex_;
  bool staged_new_palette_ = false;
  GpuBuffer vertex_buffer_;
  uint32_t vertex_buffer_capacity_ = 0u;

  MinimapPageCache page_cache_;
  MinimapOverviewCache overview_cache_;
  std::vector<MinimapVertex> vertices_scratch_;
  std::vector<DrawCommand> draws_scratch_;
  std::vector<PendingMinimapTextureUpload> pending_tex_uploads_;
  SDL_GPUTransferBuffer *staged_vb_transfer_ = nullptr;
  uint32_t staged_vb_offset_ = 0u;
  uint32_t staged_vb_bytes_ = 0u;
};

} // namespace Rendering
} // namespace MapEditor
