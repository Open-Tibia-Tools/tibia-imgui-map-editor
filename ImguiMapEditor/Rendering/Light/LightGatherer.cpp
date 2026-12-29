#include "Rendering/Light/LightGatherer.h"
#include "Core/Config.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "IO/Loader/SourceFragments.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <cstdlib>

namespace MapEditor {
namespace Rendering {

namespace {

inline int32_t floorDiv32(int32_t v) noexcept { return v >> 5; }

inline bool tileCanShadeFast(const Domain::Tile *tile,
                             const Services::ClientDataService *client_data) {
  if (!tile) {
    return false;
  }

  // Matches FloorVisibilityCalculator::tileCanShade while reusing cached
  // Item::getType() pointers when available.
  if (const Domain::Item *ground = tile->getGround()) {
    const Domain::ItemType *gt = ground->getType();
    if (!gt && client_data) {
      gt = client_data->getItemTypeByServerId(ground->getServerId());
    }
    if (gt && !gt->hasFlag(Domain::ItemFlag::Translucent) &&
        (gt->hasFlag(Domain::ItemFlag::FullTile) || gt->isGround())) {
      return true;
    }
  }

  for (const auto &item : tile->getItems()) {
    if (!item) {
      continue;
    }
    const Domain::ItemType *it = item->getType();
    if (!it && client_data) {
      it = client_data->getItemTypeByServerId(item->getServerId());
    }
    if (it && it->hasFlag(Domain::ItemFlag::FullTile) &&
        !it->hasFlag(Domain::ItemFlag::Translucent)) {
      return true;
    }
  }

  return false;
}

inline bool tileHasTranslucentLight(const Domain::Tile *tile,
                                    const Services::ClientDataService *client_data) {
  if (!tile) return false;
  auto isTrans = [&](const Domain::Item *item) -> bool {
    if (!item) return false;
    const Domain::ItemType *t = item->getType();
    if (!t && client_data) t = client_data->getItemTypeByServerId(item->getServerId());
    return t && t->hasFlag(Domain::ItemFlag::Translucent);
  };
  if (isTrans(tile->getGround())) return true;
  for (const auto &item : tile->getItems()) {
    if (isTrans(item.get())) return true;
  }
  return false;
}

inline void collectDataFromChunk(const Domain::Chunk *chunk,
                                 const Services::ClientDataService *client_data,
                                 int16_t floor, int32_t floor_offset,
                                 std::vector<Domain::LightSource> &out_sources,
                                 std::array<uint32_t, 32> *out_shade_mask,
                                 bool *out_has_any_shade,
                                 uint8_t *out_max_radius,
                                 const Domain::Chunk *chunk_above = nullptr) {
  if (floor == Config::Map::GROUND_LAYER + 1 && chunk_above && !chunk_above->isEmpty()) {
    chunk_above->forEachTile([&](const Domain::Tile *above_tile) {
      if (above_tile && above_tile->getZ() == Config::Map::GROUND_LAYER &&
          tileHasTranslucentLight(above_tile, client_data)) {
        out_sources.emplace_back(Domain::LightSource{
            .x = above_tile->getX() - floor_offset,
            .y = above_tile->getY() - floor_offset,
            .color = 215,
            .intensity = 1,
        });
        if (out_max_radius && 1 > *out_max_radius) {
          *out_max_radius = 1;
        }
      }
    });
  }
  if (!chunk || chunk->isEmpty()) {
    return;
  }

  chunk->forEachTile([&](const Domain::Tile *tile) {
    if (!tile || tile->getZ() != floor) {
      return;
    }

    const int32_t adj_x = tile->getX() - floor_offset;
    const int32_t adj_y = tile->getY() - floor_offset;

    if (out_shade_mask && tileCanShadeFast(tile, client_data)) {
      const int32_t lx = tile->getX() - chunk->world_x;
      const int32_t ly = tile->getY() - chunk->world_y;
      if (lx >= 0 && lx < 32 && ly >= 0 && ly < 32) {
        (*out_shade_mask)[ly] |= (1u << lx);
        if (out_has_any_shade) {
          *out_has_any_shade = true;
        }
      }
    }

    auto checkItem = [&](const Domain::Item *item) {
      if (!item) {
        return;
      }
      const Domain::ItemType *t = item->getType();
      if (!t && client_data) {
        t = client_data->getItemTypeByServerId(item->getServerId());
      }
      if (t && t->light_level > 0) {
        out_sources.emplace_back(Domain::LightSource{
            .x = adj_x,
            .y = adj_y,
            .color = t->light_color,
            .intensity = t->light_level,
        });
        if (out_max_radius && t->light_level > *out_max_radius) {
          *out_max_radius = t->light_level;
        }
      }
    };

    checkItem(tile->getGround());
    for (const auto &item_ptr : tile->getItems()) {
      checkItem(item_ptr.get());
    }

    if (client_data && tile->hasCreature()) {
      tile->forEachCreature([&](const Domain::Creature &creature) {
        if (creature.outfit.lookType > 0) {
          if (const IO::ClientItem *outfit_data =
                  client_data->getOutfitData(creature.outfit.lookType)) {
            if (outfit_data->light_level > 0) {
              const uint8_t intensity = static_cast<uint8_t>(
                  std::min<uint16_t>(outfit_data->light_level, 255u));
              const uint8_t color = static_cast<uint8_t>(
                  std::min<uint16_t>(outfit_data->light_color, 255u));
              out_sources.emplace_back(Domain::LightSource{
                  .x = adj_x,
                  .y = adj_y,
                  .color = color,
                  .intensity = intensity,
              });
              if (out_max_radius && intensity > *out_max_radius) {
                *out_max_radius = intensity;
              }
            }
          }
        }
      });
    }
  });
}

} // namespace

int32_t LightGatherer::floorOffsetTiles(int current_floor, int floor) noexcept {
  if (floor <= Config::Map::GROUND_LAYER) {
    return Config::Map::GROUND_LAYER - floor;
  }
  return current_floor - floor;
}

int32_t LightGatherer::computeChunkPad(int current_floor, int16_t start_floor,
                                       int16_t end_floor,
                                       int max_radius_guess) noexcept {
  int32_t max_abs_offset = 0;
  for (int16_t floor = start_floor; floor >= end_floor; --floor) {
    max_abs_offset = std::max(max_abs_offset,
                              std::abs(floorOffsetTiles(current_floor, floor)));
  }
  const int32_t radius = std::max(0, max_radius_guess);
  return std::clamp((radius + max_abs_offset + 31) / 32, 1, 4);
}

void LightGatherer::extractChunkLights(
    const Domain::Chunk &chunk, const Services::ClientDataService *client_data,
    int16_t floor, std::vector<Domain::LightSource> &out) {
  out.clear();
  if (!client_data) {
    return;
  }
  collectDataFromChunk(&chunk, client_data, floor, 0, out, nullptr, nullptr,
                       nullptr);
}

void LightGatherer::extractChunkData(
    const Domain::Chunk &chunk, const Services::ClientDataService *client_data,
    int16_t floor, std::vector<Domain::LightSource> &out_sources,
    std::array<uint32_t, 32> &out_shade_mask, bool &out_has_any_shade,
    uint8_t &out_max_radius, const Domain::Chunk *chunk_above) {
  out_sources.clear();
  out_shade_mask.fill(0u);
  out_has_any_shade = false;
  out_max_radius = 0;
  if (!client_data) {
    return;
  }
  collectDataFromChunk(&chunk, client_data, floor, 0, out_sources,
                       &out_shade_mask, &out_has_any_shade, &out_max_radius,
                       chunk_above);
}

void LightGatherer::collectColdSourceJobs(
    const Domain::ChunkedMap &map, int32_t min_cx, int32_t min_cy,
    int32_t max_cx, int32_t max_cy, int16_t start_floor, int16_t end_floor,
    std::vector<ColdSourceJob> &out_jobs) {
  collectColdSourceJobs(map, min_cx, min_cy, max_cx, max_cy, end_floor,
                        start_floor, end_floor, out_jobs);
}

void LightGatherer::collectColdSourceJobs(
    const Domain::ChunkedMap &map, int32_t min_cx, int32_t min_cy,
    int32_t max_cx, int32_t max_cy, int current_floor, int16_t start_floor,
    int16_t end_floor, std::vector<ColdSourceJob> &out_jobs) {
  out_jobs.clear();
  const int32_t pad = getChunkPad(current_floor, start_floor, end_floor);
  for (int16_t floor = start_floor; floor >= end_floor; --floor) {
    for (int32_t cy = min_cy - pad; cy <= max_cy + pad; ++cy) {
      for (int32_t cx = min_cx - pad; cx <= max_cx + pad; ++cx) {
        const Domain::Chunk *chunk = map.getChunk(cx, cy, floor);
        const Domain::Chunk *chunk_above =
            (floor == Config::Map::GROUND_LAYER + 1)
                ? map.getChunk(cx, cy, Config::Map::GROUND_LAYER)
                : nullptr;
        const bool has_cur = chunk && !chunk->isEmpty();
        const bool has_above = chunk_above && !chunk_above->isEmpty();
        const uint64_t key = chunkKey(cx, cy, floor);
        if (!has_cur && !has_above) {
          if (CachedChunkSources *entry = source_cache_.find(key)) {
            entry->sources.clear();
            entry->shade_mask.fill(0u);
            entry->has_any_shade = false;
            entry->content_version = 0;
            entry->above_content_version = 0;
          }
          continue;
        }
        const uint32_t ver = has_cur ? chunk->getContentVersion() : 0u;
        const uint32_t above_ver = has_above ? chunk_above->getContentVersion() : 0u;
        if (const CachedChunkSources *entry = source_cache_.find(key)) {
          if (entry->content_version == ver && entry->above_content_version == above_ver) {
            continue;
          }
        }
        out_jobs.push_back(ColdSourceJob{
            cx, cy, floor, chunk, chunk_above, above_ver, {}, {}, false, 0});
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
    max_observed_radius_ = DEFAULT_MAX_RADIUS_GUESS;
    source_cache_evicted_ = true;
  }
  for (auto &job : jobs) {
    if (!job.chunk && !job.chunk_above) {
      continue;
    }
    CachedChunkSources &entry =
        source_cache_[chunkKey(job.cx, job.cy, job.floor)];
    entry.content_version = job.chunk ? job.chunk->getContentVersion() : 0u;
    entry.above_content_version = job.above_content_version;
    entry.sources.swap(job.sources);
    entry.shade_mask = job.shade_mask;
    entry.has_any_shade = job.has_any_shade;
    entry.max_radius = job.max_radius;
    if (static_cast<int>(job.max_radius) > max_observed_radius_) {
      max_observed_radius_ = static_cast<int>(job.max_radius);
    }
  }
}

LightGatherer::SourceDiffResult
LightGatherer::commitSourceJobAndDiff(ColdSourceJob &job) {
  auto sourcesEqual = [](const std::vector<Domain::LightSource> &a,
                         const std::vector<Domain::LightSource> &b) noexcept {
    if (a.size() != b.size()) {
      return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
      if (a[i].x != b[i].x || a[i].y != b[i].y || a[i].color != b[i].color ||
          a[i].intensity != b[i].intensity) {
        return false;
      }
    }
    return true;
  };

  const uint64_t key = chunkKey(job.cx, job.cy, job.floor);
  if (static_cast<int>(job.max_radius) > max_observed_radius_) {
    max_observed_radius_ = static_cast<int>(job.max_radius);
  }

  if (CachedChunkSources *existing = source_cache_.find(key)) {
    const bool sources_changed = !sourcesEqual(existing->sources, job.sources);
    const bool shade_changed =
        (existing->has_any_shade != job.has_any_shade) ||
        (job.has_any_shade && existing->shade_mask != job.shade_mask);
    const uint8_t affected_radius =
        std::max(existing->max_radius, job.max_radius);

    existing->content_version = job.chunk ? job.chunk->getContentVersion() : 0u;
    existing->above_content_version = job.above_content_version;
    existing->sources.swap(job.sources);
    existing->shade_mask = job.shade_mask;
    existing->has_any_shade = job.has_any_shade;
    existing->max_radius = job.max_radius;
    return SourceDiffResult{sources_changed, shade_changed, affected_radius};
  }

  const bool sources_changed = source_cache_evicted_ || !job.sources.empty();
  const bool shade_changed = source_cache_evicted_ || job.has_any_shade;
  const uint8_t affected_radius =
      source_cache_evicted_
          ? static_cast<uint8_t>(std::max<int>(job.max_radius,
                                               std::min(max_observed_radius_, 255)))
          : job.max_radius;

  if (job.chunk || job.chunk_above) {
    if (source_cache_.size() + 1u > MAX_SOURCE_CHUNKS) {
      source_cache_.clear();
      max_observed_radius_ = DEFAULT_MAX_RADIUS_GUESS;
      source_cache_evicted_ = true;
    }
    CachedChunkSources &entry = source_cache_[key];
    entry.content_version = job.chunk ? job.chunk->getContentVersion() : 0u;
    entry.above_content_version = job.above_content_version;
    entry.sources.swap(job.sources);
    entry.shade_mask = job.shade_mask;
    entry.has_any_shade = job.has_any_shade;
    entry.max_radius = job.max_radius;
  }

  return SourceDiffResult{sources_changed, shade_changed, affected_radius};
}

void LightGatherer::eraseCachedChunk(int32_t cx, int32_t cy, int16_t floor) {
  source_cache_.erase(chunkKey(cx, cy, floor));
}

void LightGatherer::gatherForChunkFromCache(
    int32_t cx, int32_t cy, int16_t start_floor, int16_t end_floor,
    std::vector<Domain::LightSource> &out_lights) const {
  gatherForChunkFromCache(cx, cy, end_floor, start_floor, end_floor,
                          out_lights);
}

void LightGatherer::gatherForChunkFromCache(
    int32_t cx, int32_t cy, int current_floor, int16_t start_floor,
    int16_t end_floor, std::vector<Domain::LightSource> &out_lights) const {
  out_lights.clear();
  const int32_t pad = getChunkPad(current_floor, start_floor, end_floor);
  const int32_t dest_x0 = cx * 32;
  const int32_t dest_y0 = cy * 32;
  for (int16_t floor = start_floor; floor >= end_floor; --floor) {
    const int32_t floor_offset = floorOffsetTiles(current_floor, floor);
    for (int32_t dy = -pad; dy <= pad; ++dy) {
      for (int32_t dx = -pad; dx <= pad; ++dx) {
        const CachedChunkSources *entry =
            source_cache_.find(chunkKey(cx + dx, cy + dy, floor));
        if (!entry || entry->sources.empty()) {
          continue;
        }
        for (const auto &s : entry->sources) {
          const int32_t sx = s.x - floor_offset;
          const int32_t sy = s.y - floor_offset;
          const int32_t r = s.intensity;
          if (sx + r < dest_x0 || sx - r > dest_x0 + 31 ||
              sy + r < dest_y0 || sy - r > dest_y0 + 31) {
            continue;
          }
          out_lights.emplace_back(Domain::LightSource{
              .x = sx,
              .y = sy,
              .color = s.color,
              .intensity = s.intensity,
          });
        }
      }
    }
  }
}

void LightGatherer::gatherLayersForChunkFromCache(
    int32_t cx, int32_t cy, int current_floor, int16_t start_floor,
    int16_t end_floor, std::vector<FloorLightLayer> &out_layers) const {
  if (start_floor < end_floor) {
    out_layers.clear();
    return;
  }

  const size_t layer_count = static_cast<size_t>(start_floor - end_floor + 1);
  out_layers.resize(layer_count);

  const int32_t pad = getChunkPad(current_floor, start_floor, end_floor);
  const int32_t dest_x0 = cx * 32;
  const int32_t dest_y0 = cy * 32;

  size_t layer_idx = 0;
  for (int16_t floor = start_floor; floor >= end_floor; --floor, ++layer_idx) {
    FloorLightLayer &layer = out_layers[layer_idx];
    layer.floor = floor;
    layer.lights.clear();
    layer.shade_mask.fill(0u);
    layer.has_any_shade = false;

    const int32_t floor_offset = floorOffsetTiles(current_floor, floor);

    // Gather shifted lights affecting this destination chunk.
    for (int32_t dy = -pad; dy <= pad; ++dy) {
      for (int32_t dx = -pad; dx <= pad; ++dx) {
        const CachedChunkSources *entry =
            source_cache_.find(chunkKey(cx + dx, cy + dy, floor));
        if (!entry || entry->sources.empty()) {
          continue;
        }
        for (const auto &s : entry->sources) {
          const int32_t sx = s.x - floor_offset;
          const int32_t sy = s.y - floor_offset;
          const int32_t r = s.intensity;
          if (sx + r < dest_x0 || sx - r > dest_x0 + 31 ||
              sy + r < dest_y0 || sy - r > dest_y0 + 31) {
            continue;
          }
          layer.lights.emplace_back(Domain::LightSource{
              .x = sx,
              .y = sy,
              .color = s.color,
              .intensity = s.intensity,
          });
        }
      }
    }

    // Gather shifted shade mask only for floors above the bottom layer.
    if (layer_idx > 0) {
      const int32_t src_x0 = dest_x0 + floor_offset;
      const int32_t src_y0 = dest_y0 + floor_offset;
      const int32_t scmin_x = floorDiv32(src_x0);
      const int32_t scmax_x = floorDiv32(src_x0 + 31);
      const int32_t scmin_y = floorDiv32(src_y0);
      const int32_t scmax_y = floorDiv32(src_y0 + 31);

      for (int32_t scy = scmin_y; scy <= scmax_y; ++scy) {
        const int32_t entry_dy0 = scy * 32 - src_y0;
        const int32_t dst_y_min = std::max(0, entry_dy0);
        const int32_t dst_y_max = std::min(31, entry_dy0 + 31);
        for (int32_t scx = scmin_x; scx <= scmax_x; ++scx) {
          const CachedChunkSources *entry =
              source_cache_.find(chunkKey(scx, scy, floor));
          if (!entry || !entry->has_any_shade) {
            continue;
          }
          const int32_t entry_dx0 = scx * 32 - src_x0;
          if (entry_dx0 <= -32 || entry_dx0 >= 32) {
            continue;
          }
          for (int32_t ly = dst_y_min; ly <= dst_y_max; ++ly) {
            const uint32_t src_row = entry->shade_mask[ly - entry_dy0];
            if (src_row == 0u) {
              continue;
            }
            const uint32_t shifted = (entry_dx0 == 0)
                                         ? src_row
                                         : (entry_dx0 > 0
                                                ? (src_row << entry_dx0)
                                                : (src_row >> (-entry_dx0)));
            layer.shade_mask[ly] |= shifted;
          }
          layer.has_any_shade = true;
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

  const int32_t floor_offset = floorOffsetTiles(floor, floor);
  const int32_t pad = computeChunkPad(floor, floor, floor, max_observed_radius_);
  for (int32_t dy = -pad; dy <= pad; ++dy) {
    for (int32_t dx = -pad; dx <= pad; ++dx) {
      const Domain::Chunk *chunk =
          map.getChunk(chunk_x + dx, chunk_y + dy, floor);
      const Domain::Chunk *chunk_above =
          (floor == Config::Map::GROUND_LAYER + 1)
              ? map.getChunk(chunk_x + dx, chunk_y + dy, Config::Map::GROUND_LAYER)
              : nullptr;
      collectDataFromChunk(chunk, client_data, floor, floor_offset, lights_,
                           nullptr, nullptr, nullptr, chunk_above);
    }
  }
}

void LightGatherer::gatherForChunkMultiFloor(
    const Domain::ChunkedMap &map, int32_t chunk_x, int32_t chunk_y,
    Services::ClientDataService *client_data, int16_t start_floor,
    int16_t end_floor, int current_floor) {
  if (!client_data) {
    return;
  }

  const int effective_current = (current_floor >= 0) ? current_floor : end_floor;
  const int32_t pad = computeChunkPad(effective_current, start_floor, end_floor,
                                      max_observed_radius_);
  for (int16_t floor = start_floor; floor >= end_floor; --floor) {
    const int32_t floor_offset = floorOffsetTiles(effective_current, floor);
    for (int32_t dy = -pad; dy <= pad; ++dy) {
      for (int32_t dx = -pad; dx <= pad; ++dx) {
        const Domain::Chunk *chunk =
            map.getChunk(chunk_x + dx, chunk_y + dy, floor);
        const Domain::Chunk *above =
            (floor == Config::Map::GROUND_LAYER + 1)
                ? map.getChunk(chunk_x + dx, chunk_y + dy, Config::Map::GROUND_LAYER)
                : nullptr;
        collectDataFromChunk(chunk, client_data, floor, floor_offset, lights_,
                             nullptr, nullptr, nullptr, above);
      }
    }
  }
}

void LightGatherer::gatherLightsFromNeighborChunk(
    const Domain::ChunkedMap &map, int32_t target_cx, int32_t target_cy,
    Services::ClientDataService *client_data, int16_t floor,
    int32_t floor_offset) {
  const Domain::Chunk *chunk = map.getChunk(target_cx, target_cy, floor);
  collectDataFromChunk(chunk, client_data, floor, floor_offset, lights_,
                       nullptr, nullptr, nullptr);
}

} // namespace Rendering
} // namespace MapEditor
