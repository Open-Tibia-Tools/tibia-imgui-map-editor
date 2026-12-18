#include "LightGatherer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"

namespace MapEditor {
namespace Rendering {

namespace {

constexpr int GROUND_LAYER = 7;

inline void collectLightsFromChunk(const Domain::Chunk *chunk,
                                   const Services::ClientDataService *client_data,
                                   int16_t floor, int32_t floor_offset,
                                   std::vector<Domain::LightSource> &out) {
  if (!chunk || chunk->isEmpty()) {
    return;
  }

  chunk->forEachTile([&](const Domain::Tile *tile) {
    if (!tile || tile->getZ() != floor) {
      return;
    }

    const int32_t adj_x = tile->getX() - floor_offset;
    const int32_t adj_y = tile->getY() - floor_offset;

    auto checkItem = [&](const Domain::Item *item) {
      if (!item) {
        return;
      }
      const Domain::ItemType *t = item->getType();
      if (!t && client_data) {
        t = client_data->getItemTypeByServerId(item->getServerId());
      }
      if (t && t->light_level > 0) {
        out.emplace_back(Domain::LightSource{
            .x = adj_x,
            .y = adj_y,
            .color = t->light_color,
            .intensity = t->light_level,
        });
      }
    };

    checkItem(tile->getGround());
    for (const auto &item_ptr : tile->getItems()) {
      checkItem(item_ptr.get());
    }
  });
}

} // namespace

void LightGatherer::extractChunkLights(
    const Domain::Chunk &chunk, const Services::ClientDataService *client_data,
    int16_t floor, std::vector<Domain::LightSource> &out) {
  out.clear();
  if (!client_data) {
    return;
  }
  collectLightsFromChunk(&chunk, client_data, floor, 0, out);
}

void LightGatherer::collectColdSourceJobs(
    const Domain::ChunkedMap &map, int32_t min_cx, int32_t min_cy,
    int32_t max_cx, int32_t max_cy, int16_t start_floor, int16_t end_floor,
    std::vector<ColdSourceJob> &out_jobs) {
  out_jobs.clear();
  for (int16_t floor = start_floor; floor >= end_floor; --floor) {
    for (int32_t cy = min_cy - 1; cy <= max_cy + 1; ++cy) {
      for (int32_t cx = min_cx - 1; cx <= max_cx + 1; ++cx) {
        const Domain::Chunk *chunk = map.getChunk(cx, cy, floor);
        const uint64_t key = chunkKey(cx, cy, floor);
        if (!chunk || chunk->isEmpty()) {
          if (CachedChunkSources *entry = source_cache_.find(key)) {
            entry->sources.clear();
            entry->content_version = 0;
          }
          continue;
        }
        const uint32_t ver = chunk->getContentVersion();
        if (const CachedChunkSources *entry = source_cache_.find(key)) {
          if (entry->content_version == ver) {
            continue;
          }
        }
        out_jobs.push_back(ColdSourceJob{cx, cy, floor, chunk, {}});
      }
    }
  }
}

void LightGatherer::commitSourceJobs(std::vector<ColdSourceJob> &jobs) {
  if (jobs.empty()) {
    return;
  }
  if (source_cache_.size() + jobs.size() > MAX_SOURCE_CHUNKS) {
    source_cache_.clear();
  }
  for (auto &job : jobs) {
    if (!job.chunk) {
      continue;
    }
    CachedChunkSources &entry =
        source_cache_[chunkKey(job.cx, job.cy, job.floor)];
    entry.content_version = job.chunk->getContentVersion();
    entry.sources.swap(job.sources);
  }
}

void LightGatherer::gatherForChunkFromCache(
    int32_t cx, int32_t cy, int16_t start_floor, int16_t end_floor,
    std::vector<Domain::LightSource> &out_lights) const {
  out_lights.clear();
  const bool multi_floor = (start_floor != end_floor);
  for (int16_t floor = start_floor; floor >= end_floor; --floor) {
    const int32_t floor_offset =
        (multi_floor && floor <= GROUND_LAYER) ? (GROUND_LAYER - floor) : 0;
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        const CachedChunkSources *entry =
            source_cache_.find(chunkKey(cx + dx, cy + dy, floor));
        if (!entry || entry->sources.empty()) {
          continue;
        }
        if (floor_offset == 0) {
          out_lights.insert(out_lights.end(), entry->sources.begin(),
                            entry->sources.end());
        } else {
          for (const auto &s : entry->sources) {
            out_lights.emplace_back(Domain::LightSource{
                .x = s.x - floor_offset,
                .y = s.y - floor_offset,
                .color = s.color,
                .intensity = s.intensity,
            });
          }
        }
      }
    }
  }
}

void LightGatherer::clear() { lights_.clear(); }

void LightGatherer::gatherForChunk(const Domain::ChunkedMap &map,
                                   int32_t chunk_x, int32_t chunk_y,
                                   Services::ClientDataService *client_data,
                                   int16_t floor) {
  if (!client_data) {
    return;
  }

  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      const Domain::Chunk *chunk =
          map.getChunk(chunk_x + dx, chunk_y + dy, floor);
      collectLightsFromChunk(chunk, client_data, floor, 0, lights_);
    }
  }
}

void LightGatherer::gatherForChunkMultiFloor(
    const Domain::ChunkedMap &map, int32_t chunk_x, int32_t chunk_y,
    Services::ClientDataService *client_data, int16_t start_floor,
    int16_t end_floor) {
  if (!client_data) {
    return;
  }

  for (int16_t floor = start_floor; floor >= end_floor; --floor) {
    const int32_t floor_offset =
        (floor <= GROUND_LAYER) ? (GROUND_LAYER - floor) : 0;
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        const Domain::Chunk *chunk =
            map.getChunk(chunk_x + dx, chunk_y + dy, floor);
        collectLightsFromChunk(chunk, client_data, floor, floor_offset,
                               lights_);
      }
    }
  }
}

void LightGatherer::gatherLightsFromNeighborChunk(
    const Domain::ChunkedMap &map, int32_t target_cx, int32_t target_cy,
    Services::ClientDataService *client_data, int16_t floor,
    int32_t floor_offset) {
  const Domain::Chunk *chunk = map.getChunk(target_cx, target_cy, floor);
  collectLightsFromChunk(chunk, client_data, floor, floor_offset, lights_);
}

} // namespace Rendering
} // namespace MapEditor
