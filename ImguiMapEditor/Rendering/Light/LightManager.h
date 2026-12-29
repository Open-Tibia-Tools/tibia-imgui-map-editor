#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/LightTypes.h"
#include "Rendering/Light/LightCache.h"
#include "Rendering/Light/LightGatherer.h"
#include "Rendering/Light/LightOverlay.h"
#include "Rendering/Light/LightTexture.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Services {
class ClientDataService;
}

namespace Rendering {

class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;

class LightManager {
public:
  explicit LightManager(Services::ClientDataService *client_data = nullptr);
  ~LightManager();

  LightManager(const LightManager &) = delete;
  LightManager &operator=(const LightManager &) = delete;

  [[nodiscard]] bool initialize(GpuDevice &device, GpuPipelineCache &pipelines);
  void shutdown() noexcept;
  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

  void setConfig(bool show_all_floors);

  void prepare(const Domain::ChunkedMap &map, int viewport_width,
               int viewport_height, float camera_x, float camera_y, float zoom,
               int current_floor, int start_floor, int end_floor,
               const Domain::LightConfig &config, SDL_GPUCopyPass *copy_pass,
               GpuStagingRing &staging);

  void prepare(const Domain::ChunkedMap &map, int viewport_width,
               int viewport_height, float camera_x, float camera_y, float zoom,
               int start_floor, int end_floor, int current_floor,
               uint8_t ambient_level, uint8_t ambient_color,
               SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging);

  void prepare(const Domain::ChunkedMap &map, int viewport_width,
               int viewport_height, float camera_x, float camera_y, float zoom,
               int current_floor, int start_floor, int end_floor,
               const Domain::LightConfig &config, GpuDevice &device);

  void prepare(const Domain::ChunkedMap &map, int viewport_width,
               int viewport_height, float camera_x, float camera_y, float zoom,
               int start_floor, int end_floor, int current_floor,
               uint8_t ambient_level, uint8_t ambient_color,
               GpuDevice &device);

  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format, int viewport_width,
              int viewport_height, float camera_x, float camera_y,
              float zoom) const;

  void record(const GpuFrameContext &frame_ctx, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format, int viewport_width,
              int viewport_height, float camera_x, float camera_y,
              float zoom) const;

  void invalidateTile(int32_t x, int32_t y);
  void invalidateChunk(int32_t chunk_x, int32_t chunk_y, int16_t floor);
  void invalidateAll();

  const LightCache *getCache() const { return cache_.get(); }

private:
  struct LightWorkerPool;
  struct alignas(64) ColdGridJob {
    int32_t cx = 0;
    int32_t cy = 0;
    CachedLightGrid grid{};
    std::vector<FloorLightLayer> layers;
  };

  enum class UploadKind : uint8_t {
    None = 0,
    SubRect,
    Full,
  };

  struct DirtySourceKey {
    int32_t cx = 0;
    int32_t cy = 0;
    int16_t floor = -1;
  };

  struct PlannedUpload {
    UploadKind kind = UploadKind::None;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
  };

  static void computeChunkLight(CachedLightGrid &grid,
                                const std::vector<Domain::LightSource> &lights,
                                const Domain::LightConfig &config,
                                int32_t chunk_x, int32_t chunk_y);

  void ensureWorkerPool();
  void resetWorkerPool() noexcept;

  [[nodiscard]] PlannedUpload
  planLightUpdate(const Domain::ChunkedMap &map, int viewport_width,
                  int viewport_height, float camera_x, float camera_y,
                  float zoom, int current_floor, int start_floor, int end_floor,
                  const Domain::LightConfig &config);

  void prepareSourcesAndComputeChunks(
      const Domain::ChunkedMap &map,
      const std::vector<std::pair<int32_t, int32_t>> &cold_coords,
      int current_floor, int start_floor, int end_floor,
      const Domain::LightConfig &config);

  void resolveDirtySourceChunks(const Domain::ChunkedMap &map,
                                int current_floor, int start_floor,
                                int end_floor);

  void flushDirtySourcesBeforeFullRebuild(int current_floor, int start_floor,
                                          int end_floor);

  void copyChunkToBuffer(const CachedLightGrid &grid, int32_t cx, int32_t cy,
                         int32_t base_cx, int32_t base_cy, int dst_width_tiles,
                         std::vector<uint8_t> &dst) const;

  void markDirtyChunkBox(int32_t cx, int32_t cy, int32_t pad);
  void markDirtyChunkRect(int32_t min_cx, int32_t min_cy, int32_t max_cx,
                          int32_t max_cy);
  void resetDirtyBox();

  Services::ClientDataService *client_data_ = nullptr;
  GpuDevice *device_ = nullptr;
  bool initialized_ = false;

  std::unique_ptr<LightCache> cache_;
  std::unique_ptr<LightTexture> texture_;
  std::unique_ptr<LightOverlay> overlay_;
  std::unique_ptr<LightGatherer> gatherer_;
  std::unique_ptr<LightWorkerPool> worker_pool_;

  std::vector<uint8_t> viewport_buffer_;
  std::vector<uint8_t> subrect_scratch_;
  std::vector<std::pair<int32_t, int32_t>> cold_coords_scratch_;
  std::vector<LightGatherer::ColdSourceJob> source_jobs_scratch_;
  std::vector<ColdGridJob> grid_jobs_scratch_;
  std::vector<DirtySourceKey> dirty_source_chunks_;
  std::vector<DirtySourceKey> expanded_dirty_sources_scratch_;
  std::vector<LightGatherer::ColdSourceJob> dirty_source_jobs_scratch_;

  int32_t tex_chunk_start_x_ = 0;
  int32_t tex_chunk_end_x_ = -1;
  int32_t tex_chunk_start_y_ = 0;
  int32_t tex_chunk_end_y_ = -1;
  int32_t tex_start_x_ = 0;
  int32_t tex_start_y_ = 0;
  int tex_w_ = 0;
  int tex_h_ = 0;
  bool tex_valid_ = false;
  bool tex_clamped_x_ = false;
  bool tex_clamped_y_ = false;

  bool has_dirty_chunks_ = false;
  int32_t dirty_min_cx_ = 0;
  int32_t dirty_max_cx_ = -1;
  int32_t dirty_min_cy_ = 0;
  int32_t dirty_max_cy_ = -1;

  int32_t last_chunk_pad_ = 1;
  int8_t show_all_floors_override_ = -1;
  bool has_last_sig_ = false;
  LightCacheConfig last_sig_{};
  Domain::LightConfig last_config_{};
  bool force_update_ = true;
};

} // namespace Rendering
} // namespace MapEditor
