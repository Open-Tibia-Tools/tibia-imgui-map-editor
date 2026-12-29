#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/ChunkedMap.h"
#include "Domain/LightTypes.h"
#include <array>
#include <cstdint>
#include <vector>

namespace MapEditor {

namespace Services {
class ClientDataService;
}

namespace Rendering {

/**
 * Per-floor light sources and opaque shade bitmask aligned into a destination
 * 32x32 chunk grid for bottom-to-top OTClient-style light accumulation.
 */
struct FloorLightLayer {
  int16_t floor = 0;
  std::vector<Domain::LightSource> lights;
  std::array<uint32_t, 32> shade_mask{}; // row y, bit x = tileCanShade
  bool has_any_shade = false;
};

/**
 * Collects light sources and opaque shade masks from visible chunks.
 *
 * Maintains a content_version_-tracked per-chunk cache so each chunk is
 * scanned at most once across neighbor windows and multi-floor passes.
 */
class LightGatherer {
public:
  static constexpr size_t MAX_SOURCE_CHUNKS = 32768u;
  static constexpr int DEFAULT_MAX_RADIUS_GUESS = 31;

  struct SourceDiffResult {
    bool sources_changed = false;
    bool shade_changed = false;
    uint8_t affected_radius = 0;
  };

  struct ColdSourceJob {
    int32_t cx = 0;
    int32_t cy = 0;
    int16_t floor = 0;
    const Domain::Chunk *chunk = nullptr;
    const Domain::Chunk *chunk_above = nullptr;
    uint32_t above_content_version = 0;
    std::vector<Domain::LightSource> sources;
    std::array<uint32_t, 32> shade_mask{};
    bool has_any_shade = false;
    uint8_t max_radius = 0;
  };

  static int32_t floorOffsetTiles(int current_floor, int floor) noexcept;
  static int32_t computeChunkPad(int current_floor, int16_t start_floor,
                                 int16_t end_floor,
                                 int max_radius_guess = DEFAULT_MAX_RADIUS_GUESS) noexcept;

  static void extractChunkLights(const Domain::Chunk &chunk,
                                 const Services::ClientDataService *client_data,
                                 int16_t floor,
                                 std::vector<Domain::LightSource> &out);

  static void extractChunkData(const Domain::Chunk &chunk,
                               const Services::ClientDataService *client_data,
                               int16_t floor,
                               std::vector<Domain::LightSource> &out_sources,
                               std::array<uint32_t, 32> &out_shade_mask,
                               bool &out_has_any_shade,
                               uint8_t &out_max_radius,
                               const Domain::Chunk *chunk_above = nullptr);

  void collectColdSourceJobs(const Domain::ChunkedMap &map, int32_t min_cx,
                             int32_t min_cy, int32_t max_cx, int32_t max_cy,
                             int16_t start_floor, int16_t end_floor,
                             std::vector<ColdSourceJob> &out_jobs);

  void collectColdSourceJobs(const Domain::ChunkedMap &map, int32_t min_cx,
                             int32_t min_cy, int32_t max_cx, int32_t max_cy,
                             int current_floor, int16_t start_floor,
                             int16_t end_floor,
                             std::vector<ColdSourceJob> &out_jobs);

  void commitSourceJobs(std::vector<ColdSourceJob> &jobs);

  [[nodiscard]] SourceDiffResult commitSourceJobAndDiff(ColdSourceJob &job);

  void eraseCachedChunk(int32_t cx, int32_t cy, int16_t floor);

  void gatherForChunkFromCache(
      int32_t cx, int32_t cy, int16_t start_floor, int16_t end_floor,
      std::vector<Domain::LightSource> &out_lights) const;

  void gatherForChunkFromCache(
      int32_t cx, int32_t cy, int current_floor, int16_t start_floor,
      int16_t end_floor, std::vector<Domain::LightSource> &out_lights) const;

  void gatherLayersForChunkFromCache(
      int32_t cx, int32_t cy, int current_floor, int16_t start_floor,
      int16_t end_floor, std::vector<FloorLightLayer> &out_layers) const;

  int32_t getChunkPad(int current_floor, int16_t start_floor,
                      int16_t end_floor) const noexcept {
    return computeChunkPad(current_floor, start_floor, end_floor,
                           max_observed_radius_);
  }

  void clearSourceCache() {
    source_cache_.clear();
    max_observed_radius_ = DEFAULT_MAX_RADIUS_GUESS;
    source_cache_evicted_ = false;
  }

  void clear();

  void gatherForChunk(const Domain::ChunkedMap &map, int32_t chunk_x,
                      int32_t chunk_y, Services::ClientDataService *client_data,
                      int16_t floor);

  void gatherForChunkMultiFloor(const Domain::ChunkedMap &map, int32_t chunk_x,
                                int32_t chunk_y,
                                Services::ClientDataService *client_data,
                                int16_t start_floor, int16_t end_floor,
                                int current_floor = -1);

  const std::vector<Domain::LightSource> &getLights() const { return lights_; }
  size_t getLightCount() const { return lights_.size(); }

private:
  struct CachedChunkSources {
    uint32_t content_version = 0;
    uint32_t above_content_version = 0;
    std::vector<Domain::LightSource> sources;
    std::array<uint32_t, 32> shade_mask{};
    bool has_any_shade = false;
    uint8_t max_radius = 0;
  };

  static uint64_t chunkKey(int32_t x, int32_t y, int16_t z) {
    uint64_t key = 0;
    key |= (static_cast<uint64_t>(x + 0x800000) & 0xFFFFFFu) << 32;
    key |= (static_cast<uint64_t>(y + 0x800000) & 0xFFFFFFu) << 8;
    key |= static_cast<uint64_t>(static_cast<uint8_t>(z));
    return key;
  }

  void gatherLightsFromNeighborChunk(const Domain::ChunkedMap &map,
                                     int32_t target_cx, int32_t target_cy,
                                     Services::ClientDataService *client_data,
                                     int16_t floor, int32_t floor_offset);

  Core::FlatHashMap<uint64_t, CachedChunkSources> source_cache_;
  std::vector<Domain::LightSource> lights_;
  int max_observed_radius_ = DEFAULT_MAX_RADIUS_GUESS;
  bool source_cache_evicted_ = false;
};

} // namespace Rendering
} // namespace MapEditor
