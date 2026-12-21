#pragma once

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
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
  const int32_t minChunkX = (pos.x - maxRadius) >> 5;
  const int32_t maxChunkX = (pos.x + maxRadius) >> 5;
  const int32_t minChunkY = (pos.y - maxRadius) >> 5;
  const int32_t maxChunkY = (pos.y + maxRadius) >> 5;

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
        const int32_t r = spawn->effectiveRadius(isNpc);
        if (std::abs(pos.x - spawnTile->getX()) <= r &&
            std::abs(pos.y - spawnTile->getY()) <= r) {
          fn(spawnTile, spawn);
        }
      }
    }
  }
}

template <typename Callback>
inline void forEachCoveringSpawnMutable(ChunkedMap &map, const Position &pos,
                                        int32_t maxRadius, bool isNpc,
                                        Callback &&fn) {
  if (maxRadius < 0) {
    return;
  }
  const int32_t minChunkX = (pos.x - maxRadius) >> 5;
  const int32_t maxChunkX = (pos.x + maxRadius) >> 5;
  const int32_t minChunkY = (pos.y - maxRadius) >> 5;
  const int32_t maxChunkY = (pos.y + maxRadius) >> 5;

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
        const int32_t r = spawn->effectiveRadius(isNpc);
        if (std::abs(pos.x - spawnTile->getX()) <= r &&
            std::abs(pos.y - spawnTile->getY()) <= r) {
          fn(spawnTile, spawn);
        }
      }
    }
  }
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

} // namespace MapEditor::Domain
