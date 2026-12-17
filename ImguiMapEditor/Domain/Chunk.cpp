#include "ChunkedMap.h"
#include <limits>
#include <algorithm>
#include <ranges>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Domain {

// ========== Chunk Implementation ==========

Tile *Chunk::getTile(int local_x, int local_y) const {
  if (local_x < 0 || local_x >= SIZE || local_y < 0 || local_y >= SIZE) {
    return nullptr;
  }
  return tiles_[toIndex(local_x, local_y)].get();
}

void Chunk::setTile(int local_x, int local_y, std::unique_ptr<Tile> tile) {
  if (local_x < 0 || local_x >= SIZE || local_y < 0 || local_y >= SIZE) {
    return;
  }

  int idx = toIndex(local_x, local_y);

  // Update count
  const bool had_tile = tiles_[idx] != nullptr;
  const bool has_tile = tile != nullptr;

  if (had_tile != has_tile) {
    non_empty_count_ += has_tile ? 1 : -1;
  }

  // Update spawn_count_
  // 1. Remove old tile spawn contribution
  if (tiles_[idx] && tiles_[idx]->hasSpawn()) {
    spawn_count_--;
  }
  // 2. Add new tile spawn contribution
  if (tile && tile->hasSpawn()) {
    spawn_count_++;
  }

  // Update creature_count_
  // 1. Remove old tile creature contribution
  if (tiles_[idx] && tiles_[idx]->hasCreature()) {
    creature_count_--;
  }
  // 2. Add new tile creature contribution
  if (tile && tile->hasCreature()) {
    creature_count_++;
  }

  if (tile) {
    tile->setParentChunk(this);
  }

  tiles_[idx] = std::move(tile);
  invalidateSpawns();
  setDirty(true);
}

std::unique_ptr<Tile> Chunk::removeTile(int local_x, int local_y) {
  if (local_x < 0 || local_x >= SIZE || local_y < 0 || local_y >= SIZE) {
    return nullptr;
  }

  int idx = toIndex(local_x, local_y);

  if (tiles_[idx]) {
    non_empty_count_--;
    invalidateSpawns();
    if (tiles_[idx]->hasSpawn())
      spawn_count_--;
    if (tiles_[idx]->hasCreature())
      creature_count_--;
    setDirty(true);
    return std::move(tiles_[idx]);
  }
  return nullptr;
}

std::vector<Tile *> Chunk::getNonEmptyTiles() const {
  std::vector<Tile *> result;
  result.reserve(non_empty_count_);

  for (const auto &tile : tiles_) {
    if (tile) {
      result.push_back(tile.get());
    }
  }

  return result;
}

const std::vector<Tile *> &Chunk::getSpawnTiles() const {
  if (spawns_dirty_) {
    updateSpawnCache();
  }
  return spawn_tiles_;
}

void Chunk::updateSpawnCache() const {
  spawn_tiles_.clear();
  for (const auto &tile : tiles_) {
    if (tile && tile->hasSpawn()) {
      spawn_tiles_.push_back(tile.get());
    }
  }
  spawns_dirty_ = false;
}

// ========== ChunkedFloor Implementation ==========

Tile *ChunkedFloor::getTile(int32_t x, int32_t y) const {
  int32_t chunk_x, chunk_y;
  int local_x, local_y;
  worldToChunk(x, y, chunk_x, chunk_y, local_x, local_y);

  Chunk *chunk = getChunk(chunk_x, chunk_y);
  if (!chunk) {
    return nullptr;
  }

  return chunk->getTile(local_x, local_y);
}

Tile *ChunkedFloor::getOrCreateTile(int32_t x, int32_t y) {
  int32_t chunk_x, chunk_y;
  int local_x, local_y;
  worldToChunk(x, y, chunk_x, chunk_y, local_x, local_y);

  Chunk *chunk = getOrCreateChunk(chunk_x, chunk_y);
  if (!chunk) {
    return nullptr;
  }

  Tile *tile = chunk->getTile(local_x, local_y);
  if (tile) {
    return tile;
  }

  // Create new tile
  // Use constructor instead of designated initializer as Position is not an aggregate
  Position pos(x, y, 0);

  auto new_tile = std::make_unique<Tile>(pos);
  Tile *ptr = new_tile.get();
  chunk->setTile(local_x, local_y, std::move(new_tile));

  return ptr;
}

void ChunkedFloor::setTile(int32_t x, int32_t y, std::unique_ptr<Tile> tile) {
  int32_t chunk_x, chunk_y;
  int local_x, local_y;
  worldToChunk(x, y, chunk_x, chunk_y, local_x, local_y);

  if (tile) {
    Chunk *chunk = getOrCreateChunk(chunk_x, chunk_y);
    if (chunk) {
      chunk->setTile(local_x, local_y, std::move(tile));
    }
  } else {
    // Removing tile
    Chunk *chunk = getChunk(chunk_x, chunk_y);
    if (chunk) {
      chunk->setTile(local_x, local_y, nullptr);
    }
  }
}

std::unique_ptr<Tile> ChunkedFloor::removeTile(int32_t x, int32_t y) {
  int32_t chunk_x, chunk_y;
  int local_x, local_y;
  worldToChunk(x, y, chunk_x, chunk_y, local_x, local_y);

  Chunk *chunk = getChunk(chunk_x, chunk_y);
  if (!chunk) {
    return nullptr;
  }

  return chunk->removeTile(local_x, local_y);
}

Chunk *ChunkedFloor::getChunk(int32_t chunk_x, int32_t chunk_y) const {
  uint64_t key = chunkKey(chunk_x, chunk_y);
  auto it = chunks_.find(key);
  if (it != chunks_.end()) {
    return it->second.get();
  }
  return nullptr;
}

Chunk *ChunkedFloor::getOrCreateChunk(int32_t chunk_x, int32_t chunk_y) {
  uint64_t key = chunkKey(chunk_x, chunk_y);
  auto it = chunks_.find(key);
  if (it != chunks_.end()) {
    return it->second.get();
  }

  // Create new chunk
  auto chunk = std::make_unique<Chunk>();
  chunk->world_x = chunk_x * Chunk::SIZE;
  chunk->world_y = chunk_y * Chunk::SIZE;

  Chunk *ptr = chunk.get();
  chunks_[key] = std::move(chunk);

  return ptr;
}

void ChunkedFloor::getChunksInRegion(int32_t min_x, int32_t min_y,
                                     int32_t max_x, int32_t max_y,
                                     std::vector<Chunk *> &out_result) const {
  // Convert to chunk coordinates
  int32_t min_chunk_x = min_x >> 5; // floor(min_x / 32)
  int32_t min_chunk_y = min_y >> 5;
  int32_t max_chunk_x = max_x >> 5;
  int32_t max_chunk_y = max_y >> 5;

  // Validate bounds to prevent logic errors (inverted bounds)
  // If min > max, the region is empty.
  if (min_chunk_x > max_chunk_x || min_chunk_y > max_chunk_y) {
    return;
  }

  // Reserve approximate capacity
  // Note: bounds validation above ensures (max - min + 1) is always positive
  // (>= 1) Cast to size_t BEFORE multiplication to prevent signed integer
  // overflow with large coordinate ranges.
  size_t width = static_cast<size_t>(max_chunk_x - min_chunk_x + 1);
  size_t height = static_cast<size_t>(max_chunk_y - min_chunk_y + 1);

  // Check for potential overflow in multiplication (width * height)
  // If width * height would overflow size_t, we skip reservation to avoid
  // bad_alloc. This is extremely unlikely with realistic map sizes but robust
  // against edge cases.
  if (width > 0 && height > std::numeric_limits<size_t>::max() / width) {
    // Overflow would occur: skip reserve, vector will grow automatically if
    // needed
  } else {
    size_t region_area = width * height;
    size_t total_chunks = chunks_.size();

    // Optimization: Don't reserve more than the total number of existing chunks
    size_t reserve_count = std::min(region_area, total_chunks);

    if (out_result.capacity() < out_result.size() + reserve_count) {
      out_result.reserve(out_result.size() + reserve_count);
    }

    // BOLT OPTIMIZATION: Hybrid Iteration Strategy
    // If the query region (viewport) is significantly larger than the number of
    // populated chunks, it's faster to iterate the sparse map of existing
    // chunks than to check every coordinate in the dense grid. Factor 2
    // accounts for unordered_map iteration overhead vs hash lookup.
    if (total_chunks * 2 < region_area) {
      // Sparse Iteration: O(TotalChunks)
      // C++20: Iterate over values (chunks) directly using ranges
      for (const auto &chunk : chunks_ | std::views::values) {
        int32_t cx = chunk->world_x >> 5;
        int32_t cy = chunk->world_y >> 5;

        // Simple bounds check
        if (cx >= min_chunk_x && cx <= max_chunk_x && cy >= min_chunk_y &&
            cy <= max_chunk_y) {
          if (!chunk->isEmpty()) {
            out_result.push_back(chunk.get());
          }
        }
      }
    } else {
      // Dense Iteration: O(RegionArea)
      // C++20: Use iota views for coordinate ranges
      auto y_range = std::views::iota(min_chunk_y, max_chunk_y + 1);
      auto x_range = std::views::iota(min_chunk_x, max_chunk_x + 1);

      for (int32_t cy : y_range) {
        for (int32_t cx : x_range) {
          Chunk *chunk = getChunk(cx, cy);
          if (chunk && !chunk->isEmpty()) {
            out_result.push_back(chunk);
          }
        }
      }
    }
  }
}

size_t ChunkedFloor::getTileCount() const {
  size_t count = 0;
  for (const auto &[key, chunk] : chunks_) {
    count += chunk->getNonEmptyCount();
  }
  return count;
}

void ChunkedFloor::clear() { chunks_.clear(); }

// ========== ChunkedMap Implementation ==========

Tile *ChunkedMap::getTile(int32_t x, int32_t y, int16_t z) const {
  if (z < FLOOR_MIN || z > FLOOR_MAX) {
    return nullptr;
  }
  return floors_[z].getTile(x, y);
}

Tile *ChunkedMap::getTile(const Position &pos) const {
  return getTile(pos.x, pos.y, pos.z);
}

Tile *ChunkedMap::getOrCreateTile(int32_t x, int32_t y, int16_t z) {
  if (z < FLOOR_MIN || z > FLOOR_MAX) {
    return nullptr;
  }

  Tile *tile = floors_[z].getOrCreateTile(x, y);
  if (tile) {
    tile->setPosition(Position(x, y, z));
  }
  return tile;
}

Tile *ChunkedMap::getOrCreateTile(const Position &pos) {
  return getOrCreateTile(pos.x, pos.y, pos.z);
}

} // namespace Domain
} // namespace MapEditor
