#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/LightTypes.h"
#include "Rendering/Light/LightCache.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Services {
class ClientDataService;
}

namespace Rendering {

class GpuDevice;
class GpuPipelineCache;
class GpuStagingRing;
class LightGatherer;
class LightOverlay;
class LightTexture;
class LightUpdateScheduler;
struct LightChunkRect;

class LightManager {
public:
  explicit LightManager(const Services::ClientDataService *client_data = nullptr);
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

  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format, int viewport_width,
              int viewport_height, float camera_x, float camera_y,
              float zoom) const;

  void invalidateTile(int32_t x, int32_t y);
  void invalidateChunk(int32_t chunk_x, int32_t chunk_y, int16_t floor);
  void invalidateAll();

  const LightCache *getCache() const { return cache_.get(); }

private:
  enum class UploadKind : uint8_t {
    None = 0,
    SubRect,
    Full,
  };

  struct PlannedUpload {
    UploadKind kind = UploadKind::None;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
  };

  struct ViewportRequest {
    int32_t req_cmin_x = 0;
    int32_t req_cmax_x = 0;
    int32_t req_cmin_y = 0;
    int32_t req_cmax_y = 0;
    bool need_clamp_x = false;
    bool need_clamp_y = false;
    LightCacheConfig sig{};
    bool floor_or_config_changed = false;
    bool fits_in_tex = false;
  };

  [[nodiscard]] std::optional<ViewportRequest>
  buildViewportRequest(int viewport_width, int viewport_height, float camera_x,
                       float camera_y, float zoom, int current_floor,
                       int start_floor, int end_floor,
                       const Domain::LightConfig &config) const;

  [[nodiscard]] PlannedUpload
  planLightUpdate(const Domain::ChunkedMap &map, int viewport_width,
                  int viewport_height, float camera_x, float camera_y,
                  float zoom, int current_floor, int start_floor, int end_floor,
                  const Domain::LightConfig &config);

  [[nodiscard]] PlannedUpload
  planDirtySubRectUpload(const Domain::ChunkedMap &map, int current_floor,
                         int start_floor, int end_floor,
                         const Domain::LightConfig &config);

  [[nodiscard]] PlannedUpload
  planFullWindowRebuild(const Domain::ChunkedMap &map,
                        const ViewportRequest &req, int current_floor,
                        int start_floor, int end_floor,
                        const Domain::LightConfig &config);

  void computeAndBlitChunkRect(const Domain::ChunkedMap &map,
                               const LightChunkRect &rect, int dst_width_tiles,
                               int dst_height_tiles, int current_floor,
                               int start_floor, int end_floor,
                               const Domain::LightConfig &config,
                               std::vector<uint8_t> &dst);

  const Services::ClientDataService *client_data_ = nullptr;
  GpuDevice *device_ = nullptr;
  bool initialized_ = false;

  std::unique_ptr<LightCache> cache_;
  std::unique_ptr<LightTexture> texture_;
  std::unique_ptr<LightOverlay> overlay_;
  std::unique_ptr<LightGatherer> gatherer_;
  std::unique_ptr<LightUpdateScheduler> scheduler_;

  std::vector<uint8_t> viewport_buffer_;
  std::vector<uint8_t> subrect_scratch_;
  std::vector<std::pair<int32_t, int32_t>> cold_coords_scratch_;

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

  int8_t show_all_floors_override_ = -1;
  bool has_last_sig_ = false;
  LightCacheConfig last_sig_{};
  Domain::LightConfig last_config_{};
  bool force_update_ = true;
};

} // namespace Rendering
} // namespace MapEditor
