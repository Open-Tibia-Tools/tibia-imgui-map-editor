#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/ChunkedMap.h"
#include "Domain/LightTypes.h"
#include <cstdint>
#include <vector>

namespace MapEditor {

namespace Services {
class ClientDataService;
}

namespace Rendering {

/**
 * Collects light sources from visible chunks.
 *
 * Maintains a content_version_-tracked per-chunk source cache so each chunk is
 * scanned at most once instead of 9x per floor across neighbor windows.
 */
class LightGatherer {
public:
  static constexpr size_t MAX_SOURCE_CHUNKS = 32768u;

  struct ColdSourceJob {
    int32_t cx = 0;
    int32_t cy = 0;
    int16_t floor = 0;
    const Domain::Chunk *chunk = nullptr;
    std::vector<Domain::LightSource> sources;
  };

  static void extractChunkLights(const Domain::Chunk &chunk,
                                 const Services::ClientDataService *client_data,
                                 int16_t floor,
                                 std::vector<Domain::LightSource> &out);

  void collectColdSourceJobs(const Domain::ChunkedMap &map, int32_t min_cx,
                             int32_t min_cy, int32_t max_cx, int32_t max_cy,
                             int16_t start_floor, int16_t end_floor,
                             std::vector<ColdSourceJob> &out_jobs);

  void commitSourceJobs(std::vector<ColdSourceJob> &jobs);

  void gatherForChunkFromCache(
      int32_t cx, int32_t cy, int16_t start_floor, int16_t end_floor,
      std::vector<Domain::LightSource> &out_lights) const;

  void clearSourceCache() { source_cache_.clear(); }

  void clear();

  void gatherForChunk(const Domain::ChunkedMap &map, int32_t chunk_x,
                      int32_t chunk_y, Services::ClientDataService *client_data,
                      int16_t floor);

  void gatherForChunkMultiFloor(const Domain::ChunkedMap &map, int32_t chunk_x,
                                int32_t chunk_y,
                                Services::ClientDataService *client_data,
                                int16_t start_floor, int16_t end_floor);

  const std::vector<Domain::LightSource> &getLights() const { return lights_; }
  size_t getLightCount() const { return lights_.size(); }

private:
  struct CachedChunkSources {
    uint32_t content_version = 0;
    std::vector<Domain::LightSource> sources;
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
};

} // namespace Rendering
} // namespace MapEditor
