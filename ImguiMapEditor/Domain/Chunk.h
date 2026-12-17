#pragma once
#include "Core/Config.h"
#include "House.h"
#include "Tile.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace MapEditor {
namespace Domain {

/**
 * A 32x32 chunk of tiles providing spatial locality for cache-efficient
 * iteration.
 *
 * PERFORMANCE BENEFIT:
 * - All 1024 tiles in a chunk are contiguous in memory
 * - Iterating visible tiles hits L2 cache instead of thrashing
 * - Chunk-level culling skips 1024 tiles with one bounds check
 */
class Chunk {
public:
  static constexpr int SIZE = Config::Performance::CHUNK_SIZE;
  static constexpr int TILE_COUNT = SIZE * SIZE;

  // World coordinates of chunk's top-left corner
  int32_t world_x = 0;
  int32_t world_y = 0;

  /**
   * Get tile at local coordinates within chunk.
   * @param local_x 0 to SIZE-1
   * @param local_y 0 to SIZE-1
   * @return Tile pointer, or nullptr if empty
   */
  Tile *getTile(int local_x, int local_y) const;

  /**
   * Unsafe tile access for hot paths (renderer).
   * CAUTION: No bounds check! Caller must ensure 0 <= x,y < SIZE.
   * @param local_x 0 to SIZE-1
   * @param local_y 0 to SIZE-1
   */
  inline Tile *getTileUnsafe(int local_x, int local_y) const {
    // Direct array access without bounds check for max performance
    // toIndex is simple math, inlined here for clarity
    // int idx = local_y * SIZE + local_x;
    return tiles_[local_y * SIZE + local_x].get();
  }

  /**
   * Set tile at local coordinates.
   * @param local_x 0 to SIZE-1
   * @param local_y 0 to SIZE-1
   * @param tile Tile to store (nullptr to remove)
   */
  void setTile(int local_x, int local_y, std::unique_ptr<Tile> tile);

  /**
   * Remove tile at local coordinates and return it.
   */
  std::unique_ptr<Tile> removeTile(int local_x, int local_y);

  /**
   * Get all non-empty tiles in this chunk.
   * Returns pointers for cache-friendly iteration.
   */
  std::vector<Tile *> getNonEmptyTiles() const;

  /**
   * Get all tiles with spawns in this chunk.
   * Uses internal cache for performance.
   */
  const std::vector<Tile *> &getSpawnTiles() const;

  /**
   * Invalidate spawn cache. Called by Tile when spawn changes.
   */
  void invalidateSpawns() { spawns_dirty_ = true; }

  /**
   * Iterate over all non-empty tiles with callback (const version).
   * Callback receives const Tile* since this is a const method.
   */
  template <typename Func> void forEachTile(Func &&callback) const {
    for (const auto &tile : tiles_) {
      if (tile) {
        callback(static_cast<const Tile *>(tile.get()));
      }
    }
  }

  /**
   * Iterate over all non-empty tiles with explicit local coordinates (const
   * version). PERFORMANCE: Avoids accessing tile memory to retrieve X/Y
   * coordinates (cache miss reduction). Callback receives (const Tile*, int
   * local_x, int local_y).
   */
  template <typename Func> void forEachTileWithCoords(Func &&callback) const {
    for (int i = 0; i < TILE_COUNT; ++i) {
      const auto &tile = tiles_[i];
      if (tile) {
        // TILE_COUNT is SIZE*SIZE. SIZE is 32.
        // Compiler will optimize division/modulo by constant power of 2 into
        // bit shifts/masks
        callback(static_cast<const Tile *>(tile.get()), i % SIZE, i / SIZE);
      }
    }
  }

  /**
   * Iterate over all non-empty tiles in DIAGONAL order (OTClient parity).
   * ISOMETRIC DEPTH: Tiles at NW are drawn first, tiles at SE drawn last.
   * This ensures correct painter algorithm depth ordering where SE tiles
   * visually overlap NW tiles.
   * Callback receives (const Tile*, int local_x, int local_y).
   */
  template <typename Func> void forEachTileDiagonal(Func &&callback) const {
    // OTClient diagonal iteration pattern (mapview.cpp:430-445)
    // Iterates in diagonal waves from top-left to bottom-right
    const int numDiagonals = SIZE + SIZE - 1;
    for (int diagonal = 0; diagonal < numDiagonals; ++diagonal) {
      int advance = (diagonal >= SIZE) ? (diagonal - SIZE + 1) : 0;
      for (int iy = diagonal - advance, ix = advance; iy >= 0 && ix < SIZE;
           --iy, ++ix) {
        const auto &tile = tiles_[iy * SIZE + ix];
        if (tile) {
          callback(static_cast<const Tile *>(tile.get()), ix, iy);
        }
      }
    }
  }

  /**
   * Iterate over non-empty tiles in DIAGONAL order restricted to a local region.
   * COMBINED OPTIMIZATION: Correct isometric depth + Viewport culling.
   *
   * @param min_x Start local x (inclusive)
   * @param min_y Start local y (inclusive)
   * @param max_x End local x (exclusive)
   * @param max_y End local y (exclusive)
   */
  template <typename Func>
  void forEachTileDiagonalInRegion(int min_x, int min_y, int max_x, int max_y,
                                   Func &&callback) const {
    // Clamp bounds to chunk size
    const int start_x = std::max(0, min_x);
    const int end_x = std::min(SIZE, max_x); // exclusive
    const int start_y = std::max(0, min_y);
    const int end_y = std::min(SIZE, max_y); // exclusive

    if (start_x >= end_x || start_y >= end_y)
      return;

    // Range of diagonals that can touch the region
    const int start_diag = start_x + start_y;
    const int end_diag = (end_x - 1) + (end_y - 1);

    for (int diagonal = start_diag; diagonal <= end_diag; ++diagonal) {
      // Determine the range of X for this diagonal within the region
      // ix must be >= start_x
      // ix must be >= diagonal - end_y + 1 (derived from iy < end_y)
      const int ix_min = std::max(start_x, diagonal - end_y + 1);

      // ix must be <= end_x - 1
      // ix must be <= diagonal - start_y (derived from iy >= start_y)
      const int ix_max = std::min(end_x - 1, diagonal - start_y);

      for (int ix = ix_min; ix <= ix_max; ++ix) {
        const int iy = diagonal - ix;
        const auto &tile = tiles_[iy * SIZE + ix];
        if (tile) {
          callback(static_cast<const Tile *>(tile.get()), ix, iy);
        }
      }
    }
  }

  /**
   * Iterate over non-empty tiles within a specific local region (const
   * version). PERFORMANCE: Significantly reduces iteration count for partially
   * visible chunks.
   * @param min_x Start local x (inclusive)
   * @param min_y Start local y (inclusive)
   * @param max_x End local x (exclusive)
   * @param max_y End local y (exclusive)
   */
  template <typename Func>
  void forEachTileInRegion(int min_x, int min_y, int max_x, int max_y,
                           Func &&callback) const {
    int start_x = std::max(0, min_x);
    int end_x = std::min(SIZE, max_x);
    int start_y = std::max(0, min_y);
    int end_y = std::min(SIZE, max_y);

    for (int y = start_y; y < end_y; ++y) {
      int row_offset = y * SIZE;
      for (int x = start_x; x < end_x; ++x) {
        const auto &tile = tiles_[row_offset + x];
        if (tile) {
          callback(static_cast<const Tile *>(tile.get()));
        }
      }
    }
  }

  /**
   * Iterate over all non-empty tiles with callback (mutable version).
   * Callback receives Tile* for modifying tiles.
   */
  template <typename Func> void forEachTileMutable(Func &&callback) {
    for (auto &tile : tiles_) {
      if (tile) {
        callback(tile.get());
      }
    }
  }

  /**
   * Check if chunk is empty (no tiles).
   */
  bool isEmpty() const { return non_empty_count_ == 0; }

  /**
   * Get number of non-empty tiles.
   */
  int getNonEmptyCount() const { return non_empty_count_; }

  /**
   * Check if chunk contains any spawns.
   * PERFORMANCE: Used to skip spawn iteration in renderer.
   */
  bool hasSpawns() const { return spawn_count_ > 0; }

  /**
   * Update spawn count (internal or for direct notification).
   * @param delta +1 or -1
   */
  void updateSpawnCount(int delta) { spawn_count_ += delta; }

  /**
   * Get number of creatures in this chunk.
   * PERFORMANCE: Used to skip spawn iteration in renderer.
   */
  int getCreatureCount() const { return creature_count_; }

  /**
   * Update creature count (called by Tile::setCreature).
   * @param delta +1 or -1
   */
  void updateCreatureCount(int delta) { creature_count_ += delta; }

  // STATIC MESH CACHING (Phase 2 Optimization)
  // When dirty=true, rebuildChunkMesh() will regenerate static geometry.
  // Static = ground tiles, walls, non-animated decorations.
  // Animated items rendered separately via SpriteBatch.

  bool isDirty() const { return dirty_; }
  void setDirty(bool d = true) { dirty_ = d; }

  // GPU mesh handle for static geometry (0 = no cache)
  uint32_t cached_static_mesh_id = 0;
  int static_vertex_count = 0;

private:
  static int toIndex(int local_x, int local_y) {
    return local_y * SIZE + local_x;
  }

  // Rebuild the spawn cache if dirty
  void updateSpawnCache() const;

  // Dense array of tiles - cache-friendly!
  std::array<std::unique_ptr<Tile>, TILE_COUNT> tiles_;
  int non_empty_count_ = 0;
  int spawn_count_ = 0;
  int creature_count_ = 0;
  bool dirty_ = true; // Needs mesh rebuild

  // Spawn Cache
  mutable std::vector<Tile *> spawn_tiles_;
  mutable bool spawns_dirty_ = true;
};

} // namespace Domain
} // namespace MapEditor
