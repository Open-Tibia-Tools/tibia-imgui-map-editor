#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/LightTypes.h"
#include "Rendering/Light/LightCache.h"
#include "Rendering/Light/LightGatherer.h"
#include "Rendering/Light/LightOverlay.h"
#include "Rendering/Light/LightTexture.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Services {
class ClientDataService;
}

namespace Rendering {

class LightManager {
public:
  explicit LightManager(Services::ClientDataService *client_data,
                        std::filesystem::path shader_directory = {});
  ~LightManager();

  LightManager(const LightManager &) = delete;
  LightManager &operator=(const LightManager &) = delete;

  bool initialize();

  void setConfig(bool show_all_floors);

  void render(const Domain::ChunkedMap &map, int viewport_width,
              int viewport_height, float camera_x, float camera_y, float zoom,
              int current_floor, int start_floor, int end_floor,
              const Domain::LightConfig &config);

  void render(const Domain::ChunkedMap &map, int viewport_width,
              int viewport_height, float camera_x, float camera_y, float zoom,
              int start_floor, int end_floor, int current_floor,
              uint8_t ambient_level, uint8_t ambient_color);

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

  static void computeChunkLight(CachedLightGrid &grid,
                                const std::vector<Domain::LightSource> &lights,
                                const Domain::LightConfig &config,
                                int32_t chunk_x, int32_t chunk_y);

  void ensureWorkerPool();

  void prepareSourcesAndComputeChunks(
      const Domain::ChunkedMap &map,
      const std::vector<std::pair<int32_t, int32_t>> &cold_coords,
      int current_floor, int start_floor, int end_floor,
      const Domain::LightConfig &config);

  void copyChunkToBuffer(const CachedLightGrid &grid, int32_t cx, int32_t cy,
                         int32_t base_cx, int32_t base_cy, int dst_width_tiles,
                         std::vector<uint8_t> &dst) const;

  void applyOverlay(int viewport_width, int viewport_height, float camera_x,
                    float camera_y, float zoom);

  void markDirtyChunkBox(int32_t cx, int32_t cy, int32_t pad);
  void resetDirtyBox();

  Services::ClientDataService *client_data_ = nullptr;
  std::filesystem::path shader_directory_;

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
