#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/Chunk.h"
#include "Domain/Position.h"
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace MapEditor::Domain {

struct ChunkCoord {
  int32_t x = 0;
  int32_t y = 0;
  int16_t z = 0;

  [[nodiscard]] constexpr bool
  operator==(const ChunkCoord &) const noexcept = default;

  [[nodiscard]] constexpr uint64_t pack() const noexcept {
    return packChunkKey(x, y, z);
  }
};

[[nodiscard]] constexpr ChunkCoord unpackChunkKey(uint64_t key) noexcept {
  uint32_t ux = static_cast<uint32_t>((key >> 36) & 0xFFFFFFFULL);
  if ((ux & 0x08000000u) != 0u) {
    ux |= 0xF0000000u;
  }
  uint32_t uy = static_cast<uint32_t>((key >> 8) & 0xFFFFFFFULL);
  if ((uy & 0x08000000u) != 0u) {
    uy |= 0xF0000000u;
  }
  const int16_t z = static_cast<int16_t>(static_cast<int8_t>(key & 0xFFULL));
  return ChunkCoord{static_cast<int32_t>(ux), static_cast<int32_t>(uy), z};
}

/**
 * 32x32 tile bitmask for a single chunk.
 * `rows` is a contiguous 128-byte uint32_t[32] layout (2 cache lines), directly
 * uploadable to SDL_GPU StructuredBuffer<uint> slots without reformatting.
 */
struct ChunkBitmask32 {
  static constexpr int kDim = Chunk::SIZE;
  static_assert(kDim == 32, "ChunkBitmask32 requires Chunk::SIZE == 32");

  std::array<uint32_t, 32> rows{};
  uint16_t count = 0;
  uint64_t rev = 0;

  [[nodiscard]] constexpr bool empty() const noexcept { return count == 0u; }
  [[nodiscard]] constexpr bool isFull() const noexcept {
    return count == 1024u;
  }
  [[nodiscard]] constexpr bool test(int local_x, int local_y) const noexcept {
    return ((rows[static_cast<size_t>(local_y)] >>
             static_cast<unsigned>(local_x)) &
            1u) != 0u;
  }
};

static_assert(sizeof(ChunkBitmask32::rows) == 128u,
              "ChunkBitmask32::rows must be exactly 128 bytes");

struct DirtyChunkDelta {
  ChunkCoord coord{};
  uint64_t rev = 0;
  bool removed = false;
};

/**
 * Sparse 3D chunk-indexed 32x32 tile bitmask set with tracked world AABB,
 * monotonic mask_id/generation versioning, bounded incremental dirty-chunk
 * ring, and branchless bitwise spatial ops (row-span stamping, 3x3 dilation,
 * 3x3 erosion, fresh-tile extraction, and bounded region popcount).
 */
class ChunkTileMask {
public:
  static constexpr size_t kDirtyRingCapacity = 4096u;
  static_assert((kDirtyRingCapacity & (kDirtyRingCapacity - 1u)) == 0u,
                "kDirtyRingCapacity must be a power of two");

  ChunkTileMask() = default;

  // --- Point mutations & queries --------------------------------------------

  bool set(const Position &pos) { return set(pos.x, pos.y, pos.z); }
  bool set(int32_t x, int32_t y, int16_t z);

  bool testAndSet(const Position &pos) { return set(pos.x, pos.y, pos.z); }
  bool testAndSet(int32_t x, int32_t y, int16_t z) { return set(x, y, z); }

  bool clear(const Position &pos) { return clear(pos.x, pos.y, pos.z); }
  bool clear(int32_t x, int32_t y, int16_t z);

  [[nodiscard]] bool contains(const Position &pos) const noexcept {
    return contains(pos.x, pos.y, pos.z);
  }
  [[nodiscard]] bool contains(int32_t x, int32_t y, int16_t z) const noexcept;

  // --- Bulk & bitwise spatial operations ------------------------------------

  bool setChunkMask(int32_t cx, int32_t cy, int16_t z,
                    const std::array<uint32_t, 32> &rows);

  bool orChunkMask(int32_t cx, int32_t cy, int16_t z,
                   const std::array<uint32_t, 32> &rows);

  /**
   * Stamps inclusive horizontal span [x0, x1] at row y on floor z, splitting
   * across 32-tile chunk boundaries with a single shifted uint32_t mask/chunk.
   */
  bool stampRowSpan(int32_t y, int32_t x0, int32_t x1, int16_t z);

  /**
   * Bit-blits all set tiles of `localMask` translated by `origin` into `*this`.
   */
  bool stampBitmaskAt(const ChunkTileMask &localMask, const Position &origin);

  bool unionWith(const ChunkTileMask &other);
  bool subtractWith(const ChunkTileMask &other);

  /**
   * Clears `outPositions` and appends every tile set in `*this` that is NOT
   * set in `painted`.
   */
  void extractFresh(const ChunkTileMask &painted,
                    std::vector<Position> &outPositions) const;

  /**
   * Populates `outFresh` with `(*this) \ painted`.
   */
  void extractFreshMask(const ChunkTileMask &painted,
                        ChunkTileMask &outFresh) const;

  /**
   * Exact 8-neighbor dilation of `*this` into `out` across chunk seams.
   */
  void dilate3x3(ChunkTileMask &out) const;

  /**
   * Exact 8-neighbor erosion of `*this` into `out` across chunk seams.
   */
  void erode3x3(ChunkTileMask &out) const;

  /**
   * Counts set tiles inside inclusive bounds [min_x, max_x] x [min_y, max_y]
   * on floor `z`, stopping early once `stop_after` is reached.
   */
  [[nodiscard]] size_t popcountInBounds(
      int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t z,
      size_t stop_after = std::numeric_limits<size_t>::max()) const noexcept;

  [[nodiscard]] size_t popcountInBounds(
      const ViewportTileBounds &bounds, int16_t z_min, int16_t z_max,
      size_t stop_after = std::numeric_limits<size_t>::max()) const noexcept;

  // --- Chunk access & incremental dirty-ring sync ---------------------------

  [[nodiscard]] const ChunkBitmask32 *findChunk(int32_t cx, int32_t cy,
                                                 int16_t z) const noexcept;
  [[nodiscard]] const ChunkBitmask32 *
  findChunk(const ChunkCoord &coord) const noexcept {
    return findChunk(coord.x, coord.y, coord.z);
  }

  /**
   * Pulls deduplicated chunk deltas modified since `(inOutMaskId, inOutCursor)`
   * into `out`. Returns `true` when incremental sync succeeded; returns `false`
   * (updating `inOutMaskId` and `inOutCursor` to current head) when a full
   * resync via `forEachChunk()` is required (new mask, `clear()`, or ring wrap).
   */
  [[nodiscard]] bool
  collectDirtyChunksSince(uint64_t &inOutMaskId, uint64_t &inOutCursor,
                          std::vector<DirtyChunkDelta> &out) const;

  template <typename Fn> void forEachChunk(Fn &&fn) const {
    chunks_.forEach([&fn](uint64_t key, const ChunkBitmask32 &mask) {
      fn(unpackChunkKey(key), mask);
    });
  }

  template <typename Fn> void forEachPosition(Fn &&fn) const {
    chunks_.forEach([&fn](uint64_t key, const ChunkBitmask32 &mask) {
      if (mask.count == 0u) {
        return;
      }
      const ChunkCoord coord = unpackChunkKey(key);
      const int32_t base_x = coord.x * Chunk::SIZE;
      const int32_t base_y = coord.y * Chunk::SIZE;
      for (int ly = 0; ly < ChunkBitmask32::kDim; ++ly) {
        uint32_t word = mask.rows[static_cast<size_t>(ly)];
        while (word != 0u) {
          const int lx = std::countr_zero(word);
          word &= (word - 1u);
          fn(Position{base_x + lx, base_y + ly, coord.z});
        }
      }
    });
  }

  // --- Lifecycle & metadata -------------------------------------------------

  void clear() noexcept;
  void reset() noexcept { clear(); }
  void resetAndRelease();

  [[nodiscard]] bool empty() const noexcept { return tile_count_ == 0u; }
  [[nodiscard]] size_t tileCount() const noexcept { return tile_count_; }
  [[nodiscard]] size_t chunkCount() const noexcept { return chunks_.size(); }
  [[nodiscard]] Position getMinTile() const noexcept { return min_tile_; }
  [[nodiscard]] Position getMaxTile() const noexcept { return max_tile_; }
  [[nodiscard]] uint64_t getMaskId() const noexcept { return mask_id_; }
  [[nodiscard]] uint64_t getGeneration() const noexcept { return generation_; }

private:
  [[nodiscard]] uint64_t bumpGeneration() noexcept;
  void recordDirty(const ChunkCoord &coord, uint64_t rev, bool removed);
  void commitAddedTiles(ChunkBitmask32 &chunk, const ChunkCoord &coord,
                        uint16_t added, int32_t min_x, int32_t max_x,
                        int32_t min_y, int32_t max_y);
  void expandBounds(int32_t min_x, int32_t max_x, int32_t min_y, int32_t max_y,
                    int16_t z) noexcept;
  [[nodiscard]] bool chunkTouchesBounds(int32_t cx, int32_t cy,
                                        int16_t z) const noexcept;
  void recomputeBounds() noexcept;

  Core::FlatHashMap<uint64_t, ChunkBitmask32> chunks_;
  std::vector<DirtyChunkDelta> dirty_ring_;
  uint64_t mask_id_ = 1u;
  uint64_t generation_ = 1u;
  uint64_t dirty_seq_ = 0u;
  size_t tile_count_ = 0u;
  Position min_tile_{0, 0, 0};
  Position max_tile_{0, 0, 0};
};

} // namespace MapEditor::Domain
