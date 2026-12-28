#pragma once

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace MapEditor::Domain {

template <typename Callback>
inline void forEachCoveringSpawn(const ChunkedMap &map, const Position &pos,
                                 int32_t maxRadius, bool isNpc,
                                 Callback &&fn) {
  if (maxRadius < 0) {
    return;
  }
  const FloorSpawnSummary &summary = map.getFloorSpawnSummary(pos.z);
  const bool splitSpawns = map.getFormatProfile().usesSplitSpawns();

  // Pass 1: finite-radius spawns bounded by the floor's actual maximum finite
  // radius (O(1) early-out when floor has no spawns, zero artificial 30 cap).
  const int32_t searchRadius = summary.max_finite_radius;
  if (searchRadius > 0) {
    const int32_t minChunkX = (pos.x - searchRadius) >> 5;
    const int32_t maxChunkX = (pos.x + searchRadius) >> 5;
    const int32_t minChunkY = (pos.y - searchRadius) >> 5;
    const int32_t maxChunkY = (pos.y + searchRadius) >> 5;

    for (int32_t cy = minChunkY; cy <= maxChunkY; ++cy) {
      for (int32_t cx = minChunkX; cx <= maxChunkX; ++cx) {
        const Chunk *chunk = map.getChunk(cx, cy, pos.z);
        if (!chunk || !chunk->hasSpawns()) {
          continue;
        }
        for (const Tile *spawnTile : chunk->getSpawnTiles()) {
          if (!spawnTile) {
            continue;
          }
          const Spawn *spawn = spawnTile->getSpawn();
          if (!spawn) {
            continue;
          }
          const int32_t r = spawn->effectiveRadius(isNpc, splitSpawns);
          if (r > 0 && Spawn::isWithinRadius(r, pos.x - spawnTile->getX(),
                                             pos.y - spawnTile->getY())) {
            fn(spawnTile, spawn);
          }
        }
      }
    }
  }
}

template <typename Callback>
inline void forEachCoveringSpawn(const ChunkedMap &map, const Position &pos,
                                 bool isNpc, Callback &&fn) {
  forEachCoveringSpawn(map, pos, 0, isNpc, std::forward<Callback>(fn));
}

template <typename Callback>
inline void forEachCoveringSpawnMutable(ChunkedMap &map, const Position &pos,
                                        int32_t maxRadius, bool isNpc,
                                        Callback &&fn) {
  if (maxRadius < 0) {
    return;
  }
  const FloorSpawnSummary &summary = map.getFloorSpawnSummary(pos.z);
  const bool splitSpawns = map.getFormatProfile().usesSplitSpawns();

  const int32_t searchRadius = summary.max_finite_radius;
  if (searchRadius > 0) {
    const int32_t minChunkX = (pos.x - searchRadius) >> 5;
    const int32_t maxChunkX = (pos.x + searchRadius) >> 5;
    const int32_t minChunkY = (pos.y - searchRadius) >> 5;
    const int32_t maxChunkY = (pos.y + searchRadius) >> 5;

    for (int32_t cy = minChunkY; cy <= maxChunkY; ++cy) {
      for (int32_t cx = minChunkX; cx <= maxChunkX; ++cx) {
        const Chunk *chunk = map.getChunk(cx, cy, pos.z);
        if (!chunk || !chunk->hasSpawns()) {
          continue;
        }
        for (const Tile *constSpawnTile : chunk->getSpawnTiles()) {
          if (!constSpawnTile) {
            continue;
          }
          Tile *spawnTile = map.getTile(constSpawnTile->getPosition());
          if (!spawnTile) {
            continue;
          }
          Spawn *spawn = spawnTile->getSpawn();
          if (!spawn) {
            continue;
          }
          const int32_t r = spawn->effectiveRadius(isNpc, splitSpawns);
          if (r > 0 && Spawn::isWithinRadius(r, pos.x - spawnTile->getX(),
                                             pos.y - spawnTile->getY())) {
            fn(spawnTile, spawn);
          }
        }
      }
    }
  }
}

template <typename Callback>
inline void forEachCoveringSpawnMutable(ChunkedMap &map, const Position &pos,
                                        bool isNpc, Callback &&fn) {
  forEachCoveringSpawnMutable(map, pos, 0, isNpc, std::forward<Callback>(fn));
}

[[nodiscard]] inline bool hasCoveringSpawn(const ChunkedMap &map,
                                           const Position &pos,
                                           int32_t maxRadius,
                                           bool isNpc = false) {
  bool found = false;
  forEachCoveringSpawn(map, pos, maxRadius, isNpc,
                       [&found](const Tile *, const Spawn *) { found = true; });
  return found;
}

[[nodiscard]] inline bool hasCoveringSpawn(const ChunkedMap &map,
                                           const Position &pos,
                                           bool isNpc = false) {
  return hasCoveringSpawn(map, pos, 0, isNpc);
}

} // namespace MapEditor::Domain
