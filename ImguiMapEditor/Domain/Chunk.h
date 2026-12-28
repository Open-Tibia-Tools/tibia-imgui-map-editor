#pragma once
#include "Core/Config.h"
#include "House.h"
#include "Tile.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace MapEditor {
namespace Domain {

class ChunkedFloor;

/**
 * A 32x32 chunk of tiles providing spatial locality for cache-efficient
 * iteration, occupancy bitmask skipping, and content version tracking.
 */
class Chunk {
public:
  static constexpr int SIZE = Config::Performance::CHUNK_SIZE;
  static constexpr int TILE_COUNT = SIZE * SIZE;
  static constexpr int MASK_WORDS = TILE_COUNT / 64;
  static constexpr int PAGE_SHIFT = 4;
  static constexpr int PAGE_SIZE = 1 << PAGE_SHIFT; // 16 contiguous tiles/page
  static constexpr uint16_t EMPTY_SLOT = 0xFFFFu;

  Chunk() { tile_indices_.fill(EMPTY_SLOT); }

  // World coordinates of chunk's top-left corner
  int32_t world_x = 0;
  int32_t world_y = 0;

  Tile *getTile(int local_x, int local_y) const;

  inline Tile *getTileUnsafe(int local_x, int local_y) const {
    const uint16_t slot = tile_indices_[local_y * SIZE + local_x];
    return (slot != EMPTY_SLOT) ? getTileBySlot(slot) : nullptr;
  }

  Tile *emplaceTile(int local_x, int local_y, const Position &pos,
                    bool mark_dirty = true);
  void setTile(int local_x, int local_y, std::unique_ptr<Tile> tile);
  std::unique_ptr<Tile> removeTile(int local_x, int local_y);
  void mergeFrom(Chunk &src);
  std::vector<Tile *> getNonEmptyTiles() const;
  const std::vector<Tile *> &getSpawnTiles() const;
  [[nodiscard]] int32_t getMaxFiniteSpawnRadius() const;

  void invalidateSpawns();
  void setParentFloor(ChunkedFloor *floor) noexcept { parent_floor_ = floor; }

  template <typename Func> void forEachTile(Func &&callback) const {
    if (non_empty_count_ == 0)
      return;
    for (int w = 0; w < MASK_WORDS; ++w) {
      uint64_t mask = occupancy_mask_[w];
      while (mask != 0) {
        const int bit = std::countr_zero(mask);
        mask &= (mask - 1);
        const int idx = (w << 6) | bit;
        callback(static_cast<const Tile *>(getTileBySlot(tile_indices_[idx])));
      }
    }
  }

  template <typename Func> void forEachTileWithCoords(Func &&callback) const {
    if (non_empty_count_ == 0)
      return;
    for (int w = 0; w < MASK_WORDS; ++w) {
      uint64_t mask = occupancy_mask_[w];
      while (mask != 0) {
        const int bit = std::countr_zero(mask);
        mask &= (mask - 1);
        const int idx = (w << 6) | bit;
        callback(static_cast<const Tile *>(getTileBySlot(tile_indices_[idx])),
                 idx & 31, idx >> 5);
      }
    }
  }

  /**
   * Iterate over all non-empty tiles in strict DIAGONAL order (OTClient parity).
   * NW tiles are visited first, SE tiles last — preserves painter's algorithm.
   */
  template <typename Func> void forEachTileDiagonal(Func &&callback) const {
    if (non_empty_count_ == 0)
      return;
    const auto &order = diagonalOrder();
    for (uint16_t idx : order) {
      const uint16_t slot = tile_indices_[idx];
      if (slot != EMPTY_SLOT) {
        callback(static_cast<const Tile *>(getTileBySlot(slot)),
                 static_cast<int>(idx & 31u), static_cast<int>(idx >> 5u));
      }
    }
  }

  template <typename Func>
  void forEachTileDiagonalInRegion(int min_x, int min_y, int max_x, int max_y,
                                   Func &&callback) const {
    if (non_empty_count_ == 0)
      return;
    const int start_x = std::max(0, min_x);
    const int end_x = std::min(SIZE, max_x);
    const int start_y = std::max(0, min_y);
    const int end_y = std::min(SIZE, max_y);

    if (start_x >= end_x || start_y >= end_y)
      return;

    const int start_diag = start_x + start_y;
    const int end_diag = (end_x - 1) + (end_y - 1);

    for (int diagonal = start_diag; diagonal <= end_diag; ++diagonal) {
      const int ix_min = std::max(start_x, diagonal - end_y + 1);
      const int ix_max = std::min(end_x - 1, diagonal - start_y);
      for (int ix = ix_min; ix <= ix_max; ++ix) {
        const int iy = diagonal - ix;
        if (const Tile *tile = getTileUnsafe(ix, iy)) {
          callback(tile, ix, iy);
        }
      }
    }
  }

  template <typename Func>
  void forEachTileInRegion(int min_x, int min_y, int max_x, int max_y,
                           Func &&callback) const {
    if (non_empty_count_ == 0)
      return;
    const int start_x = std::max(0, min_x);
    const int end_x = std::min(SIZE, max_x);
    const int start_y = std::max(0, min_y);
    const int end_y = std::min(SIZE, max_y);

    for (int y = start_y; y < end_y; ++y) {
      for (int x = start_x; x < end_x; ++x) {
        if (const Tile *tile = getTileUnsafe(x, y)) {
          callback(tile);
        }
      }
    }
  }

  template <typename Func> void forEachTileMutable(Func &&callback) {
    if (non_empty_count_ == 0)
      return;
    for (int w = 0; w < MASK_WORDS; ++w) {
      uint64_t mask = occupancy_mask_[w];
      while (mask != 0) {
        const int bit = std::countr_zero(mask);
        mask &= (mask - 1);
        const int idx = (w << 6) | bit;
        callback(getTileBySlot(tile_indices_[idx]));
      }
    }
  }

  bool isEmpty() const { return non_empty_count_ == 0; }
  int getNonEmptyCount() const { return non_empty_count_; }

  bool hasSpawns() const { return spawn_count_ > 0; }
  void updateSpawnCount(int delta) { spawn_count_ += delta; }

  int getCreatureCount() const { return creature_count_; }
  [[nodiscard]] bool hasCreatures() const noexcept { return creature_count_ > 0; }
  void updateCreatureCount(int delta) { creature_count_ += delta; }

  [[nodiscard]] uint16_t getPodiumCount() const noexcept {
    return podium_count_;
  }
  [[nodiscard]] bool hasPodiumOutfits() const noexcept {
    return podium_count_ > 0u;
  }
  void updatePodiumCount(int32_t delta) noexcept {
    const int32_t next = static_cast<int32_t>(podium_count_) + delta;
    podium_count_ = static_cast<uint16_t>(
        std::clamp<int32_t>(next, 0, std::numeric_limits<uint16_t>::max()));
  }

  bool isDirty() const { return dirty_; }
  void setDirty(bool d = true) {
    dirty_ = d;
    if (d) {
      ++content_version_;
    }
  }

  uint32_t getContentVersion() const { return content_version_; }

  uint32_t cached_static_mesh_id = 0;
  int static_vertex_count = 0;

private:
  static constexpr int toIndex(int local_x, int local_y) {
    return local_y * SIZE + local_x;
  }

  static const std::array<uint16_t, TILE_COUNT> &diagonalOrder() {
    static const std::array<uint16_t, TILE_COUNT> table = []() {
      std::array<uint16_t, TILE_COUNT> out{};
      size_t k = 0;
      const int num_diagonals = SIZE + SIZE - 1;
      for (int diagonal = 0; diagonal < num_diagonals; ++diagonal) {
        const int advance = (diagonal >= SIZE) ? (diagonal - SIZE + 1) : 0;
        for (int iy = diagonal - advance, ix = advance; iy >= 0 && ix < SIZE;
             --iy, ++ix) {
          out[k++] = static_cast<uint16_t>(iy * SIZE + ix);
        }
      }
      return out;
    }();
    return table;
  }

  struct TilePage {
    std::array<Tile, PAGE_SIZE> slots;
  };

  inline Tile *getTileBySlot(uint16_t slot) const {
    return &pages_[slot >> PAGE_SHIFT]->slots[slot & (PAGE_SIZE - 1)];
  }

  uint16_t allocSlot();
  void updateSpawnCache() const;

  std::array<uint16_t, TILE_COUNT> tile_indices_;
  std::vector<std::unique_ptr<TilePage>> pages_;
  std::vector<uint16_t> free_slots_;
  uint16_t next_slot_ = 0;
  std::array<uint64_t, MASK_WORDS> occupancy_mask_{};
  int non_empty_count_ = 0;
  int spawn_count_ = 0;
  int creature_count_ = 0;
  uint16_t podium_count_ = 0;
  uint32_t content_version_ = 1;
  bool dirty_ = true;

  mutable std::vector<Tile *> spawn_tiles_;
  mutable int32_t max_finite_spawn_radius_ = 0;
  mutable bool spawns_dirty_ = true;
  ChunkedFloor *parent_floor_ = nullptr;
};

[[nodiscard]] constexpr int32_t floorDivChunk(int32_t v) noexcept {
  return (v >= 0) ? (v / Chunk::SIZE)
                  : ((v - (Chunk::SIZE - 1)) / Chunk::SIZE);
}

[[nodiscard]] constexpr uint64_t packChunkKey(int32_t cx, int32_t cy,
                                              int16_t z) noexcept {
  const uint64_t ux =
      static_cast<uint64_t>(static_cast<uint32_t>(cx)) & 0xFFFFFFFULL;
  const uint64_t uy =
      static_cast<uint64_t>(static_cast<uint32_t>(cy)) & 0xFFFFFFFULL;
  const uint64_t uz =
      static_cast<uint64_t>(static_cast<uint16_t>(z)) & 0xFFULL;
  return (ux << 36) | (uy << 8) | uz;
}

} // namespace Domain
} // namespace MapEditor
