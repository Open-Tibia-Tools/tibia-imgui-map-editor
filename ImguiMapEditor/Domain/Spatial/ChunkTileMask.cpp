#include "Domain/Spatial/ChunkTileMask.h"

#include <algorithm>
#include <utility>

namespace MapEditor::Domain {

namespace {

using Rows32 = std::array<uint32_t, 32>;

[[nodiscard]] constexpr int localCoord(int32_t v) noexcept {
  return static_cast<int>(static_cast<uint32_t>(v) & 31u);
}

[[nodiscard]] constexpr uint32_t rowMaskBits(int lx0, int lx1) noexcept {
  const uint32_t width = static_cast<uint32_t>(lx1 - lx0 + 1);
  const uint32_t bits = (width >= 32u) ? 0xFFFFFFFFu : ((1u << width) - 1u);
  return bits << static_cast<uint32_t>(lx0);
}

struct ChunkRowBounds {
  uint16_t count = 0;
  int min_lx = 32;
  int max_lx = -1;
  int min_ly = 32;
  int max_ly = -1;
};

[[nodiscard]] ChunkRowBounds measureRows(const Rows32 &rows) noexcept {
  ChunkRowBounds out{};
  uint32_t or_all = 0u;
  for (int ly = 0; ly < 32; ++ly) {
    const uint32_t r = rows[static_cast<size_t>(ly)];
    if (r == 0u) continue;
    out.count = static_cast<uint16_t>(out.count + std::popcount(r));
    or_all |= r;
    if (out.min_ly == 32) out.min_ly = ly;
    out.max_ly = ly;
  }
  if (or_all != 0u) {
    out.min_lx = std::countr_zero(or_all);
    out.max_lx = 31 - std::countl_zero(or_all);
  }
  return out;
}

[[nodiscard]] constexpr uint32_t horizontalErodeRow(uint32_t row_w,
                                                    uint32_t row_c,
                                                    uint32_t row_e) noexcept {
  const uint32_t left = (row_c << 1u) | (row_w >> 31u);
  const uint32_t right = (row_c >> 1u) | (row_e << 31u);
  return left & row_c & right;
}

[[nodiscard]] Rows32 verticalDilateRows(const Rows32 &in) noexcept {
  Rows32 out{};
  for (size_t ly = 0; ly < 32u; ++ly) {
    uint32_t v = in[ly];
    if (ly > 0u) v |= in[ly - 1u];
    if (ly + 1u < 32u) v |= in[ly + 1u];
    out[ly] = v;
  }
  return out;
}

void orSingleRow(ChunkTileMask &out, int32_t cx, int32_t cy, int16_t z,
                 size_t ly, uint32_t bits) {
  if (bits == 0u) return;
  Rows32 single{};
  single[ly] = bits;
  (void)out.orChunkMask(cx, cy, z, single);
}

} // namespace

uint64_t ChunkTileMask::bumpGeneration() noexcept {
  if (++generation_ == 0u) generation_ = 1u;
  return generation_;
}

void ChunkTileMask::recordDirty(const ChunkCoord &coord, uint64_t rev,
                                bool removed) {
  const uint64_t seq = ++dirty_seq_;
  const size_t slot = static_cast<size_t>((seq - 1u) & (kDirtyRingCapacity - 1u));
  const DirtyChunkDelta delta{coord, rev, removed};
  if (dirty_ring_.size() < kDirtyRingCapacity) {
    dirty_ring_.push_back(delta);
  } else {
    dirty_ring_[slot] = delta;
  }
}

void ChunkTileMask::commitAddedTiles(ChunkBitmask32 &chunk,
                                     const ChunkCoord &coord, uint16_t added,
                                     int32_t min_x, int32_t max_x,
                                     int32_t min_y, int32_t max_y) {
  chunk.count = static_cast<uint16_t>(chunk.count + added);
  expandBounds(min_x, max_x, min_y, max_y, coord.z);
  tile_count_ += added;
  const uint64_t rev = bumpGeneration();
  chunk.rev = rev;
  recordDirty(coord, rev, false);
}

void ChunkTileMask::expandBounds(int32_t min_x, int32_t max_x, int32_t min_y,
                                 int32_t max_y, int16_t z) noexcept {
  if (tile_count_ == 0u) {
    min_tile_ = {min_x, min_y, z};
    max_tile_ = {max_x, max_y, z};
    return;
  }
  min_tile_.x = std::min(min_tile_.x, min_x);
  min_tile_.y = std::min(min_tile_.y, min_y);
  min_tile_.z = std::min(min_tile_.z, z);
  max_tile_.x = std::max(max_tile_.x, max_x);
  max_tile_.y = std::max(max_tile_.y, max_y);
  max_tile_.z = std::max(max_tile_.z, z);
}

bool ChunkTileMask::chunkTouchesBounds(int32_t cx, int32_t cy,
                                       int16_t z) const noexcept {
  const int32_t c_min_x = cx * Chunk::SIZE;
  const int32_t c_max_x = c_min_x + (Chunk::SIZE - 1);
  const int32_t c_min_y = cy * Chunk::SIZE;
  const int32_t c_max_y = c_min_y + (Chunk::SIZE - 1);
  return (min_tile_.x >= c_min_x && min_tile_.x <= c_max_x) ||
         (max_tile_.x >= c_min_x && max_tile_.x <= c_max_x) ||
         (min_tile_.y >= c_min_y && min_tile_.y <= c_max_y) ||
         (max_tile_.y >= c_min_y && max_tile_.y <= c_max_y) ||
         min_tile_.z == z || max_tile_.z == z;
}

void ChunkTileMask::recomputeBounds() noexcept {
  if (tile_count_ == 0u || chunks_.empty()) {
    min_tile_ = {0, 0, 0};
    max_tile_ = {0, 0, 0};
    return;
  }
  bool initialized = false;
  chunks_.forEach([&](uint64_t key, const ChunkBitmask32 &mask) {
    if (mask.count == 0u) return;
    const ChunkRowBounds b = measureRows(mask.rows);
    if (b.count == 0u) return;
    const ChunkCoord coord = unpackChunkKey(key);
    const int32_t bx = coord.x * Chunk::SIZE;
    const int32_t by = coord.y * Chunk::SIZE;
    if (!initialized) {
      min_tile_ = {bx + b.min_lx, by + b.min_ly, coord.z};
      max_tile_ = {bx + b.max_lx, by + b.max_ly, coord.z};
      initialized = true;
    } else {
      min_tile_.x = std::min(min_tile_.x, bx + b.min_lx);
      min_tile_.y = std::min(min_tile_.y, by + b.min_ly);
      min_tile_.z = std::min(min_tile_.z, coord.z);
      max_tile_.x = std::max(max_tile_.x, bx + b.max_lx);
      max_tile_.y = std::max(max_tile_.y, by + b.max_ly);
      max_tile_.z = std::max(max_tile_.z, coord.z);
    }
  });
  if (!initialized) {
    min_tile_ = {0, 0, 0};
    max_tile_ = {0, 0, 0};
  }
}

bool ChunkTileMask::set(int32_t x, int32_t y, int16_t z) {
  const int32_t cx = floorDivChunk(x);
  const int32_t cy = floorDivChunk(y);
  const uint32_t bit = 1u << static_cast<unsigned>(localCoord(x));
  const uint64_t key = packChunkKey(cx, cy, z);

  auto [chunk, inserted] = chunks_.tryEmplace(key);
  (void)inserted;
  uint32_t &row = chunk->rows[static_cast<size_t>(localCoord(y))];
  if ((row & bit) != 0u) return false;

  row |= bit;
  commitAddedTiles(*chunk, ChunkCoord{cx, cy, z}, 1u, x, x, y, y);
  return true;
}

bool ChunkTileMask::clear(int32_t x, int32_t y, int16_t z) {
  const int32_t cx = floorDivChunk(x);
  const int32_t cy = floorDivChunk(y);
  const uint64_t key = packChunkKey(cx, cy, z);
  ChunkBitmask32 *chunk = chunks_.find(key);
  if (!chunk) return false;

  const uint32_t bit = 1u << static_cast<unsigned>(localCoord(x));
  uint32_t &row = chunk->rows[static_cast<size_t>(localCoord(y))];
  if ((row & bit) == 0u) return false;

  row &= ~bit;
  --chunk->count;
  --tile_count_;
  const bool on_boundary =
      x == min_tile_.x || x == max_tile_.x || y == min_tile_.y ||
      y == max_tile_.y || z == min_tile_.z || z == max_tile_.z;

  const uint64_t rev = bumpGeneration();
  const bool removed = (chunk->count == 0u);
  if (removed) {
    chunks_.erase(key);
  } else {
    chunk->rev = rev;
  }
  recordDirty(ChunkCoord{cx, cy, z}, rev, removed);

  if (tile_count_ == 0u) {
    min_tile_ = {0, 0, 0};
    max_tile_ = {0, 0, 0};
  } else if (on_boundary) {
    recomputeBounds();
  }
  return true;
}

bool ChunkTileMask::contains(int32_t x, int32_t y, int16_t z) const noexcept {
  const ChunkBitmask32 *chunk = findChunk(floorDivChunk(x), floorDivChunk(y), z);
  return chunk != nullptr && chunk->test(localCoord(x), localCoord(y));
}

bool ChunkTileMask::setChunkMask(int32_t cx, int32_t cy, int16_t z,
                                 const Rows32 &rows) {
  const uint64_t key = packChunkKey(cx, cy, z);
  const ChunkRowBounds b = measureRows(rows);
  ChunkBitmask32 *existing = chunks_.find(key);

  if (b.count == 0u) {
    if (!existing) return false;
    const bool touched_bounds = chunkTouchesBounds(cx, cy, z);
    tile_count_ -= existing->count;
    chunks_.erase(key);
    const uint64_t rev = bumpGeneration();
    recordDirty(ChunkCoord{cx, cy, z}, rev, true);
    if (tile_count_ == 0u) {
      min_tile_ = {0, 0, 0};
      max_tile_ = {0, 0, 0};
    } else if (touched_bounds) {
      recomputeBounds();
    }
    return true;
  }

  if (existing && existing->rows == rows) return false;

  bool any_cleared = false;
  const uint16_t old_count = existing ? existing->count : 0u;
  if (existing) {
    for (size_t ly = 0; ly < 32u; ++ly) {
      if ((existing->rows[ly] & ~rows[ly]) != 0u) {
        any_cleared = true;
        break;
      }
    }
  }
  const bool touched_bounds = any_cleared && chunkTouchesBounds(cx, cy, z);
  if (!existing) {
    existing = chunks_.tryEmplace(key).first;
  }
  existing->rows = rows;
  existing->count = b.count;

  const int32_t bx = cx * Chunk::SIZE;
  const int32_t by = cy * Chunk::SIZE;
  if (!touched_bounds) {
    expandBounds(bx + b.min_lx, bx + b.max_lx, by + b.min_ly, by + b.max_ly, z);
  }
  tile_count_ = tile_count_ - old_count + b.count;
  const uint64_t rev = bumpGeneration();
  existing->rev = rev;
  recordDirty(ChunkCoord{cx, cy, z}, rev, false);
  if (touched_bounds) recomputeBounds();
  return true;
}

bool ChunkTileMask::orChunkMask(int32_t cx, int32_t cy, int16_t z,
                                const Rows32 &rows) {
  const uint64_t key = packChunkKey(cx, cy, z);
  ChunkBitmask32 *existing = chunks_.find(key);
  if (!existing) return setChunkMask(cx, cy, z, rows);

  uint16_t added = 0u;
  uint32_t added_or = 0u;
  int min_ly = 32;
  int max_ly = -1;
  for (int ly = 0; ly < 32; ++ly) {
    const uint32_t fresh = rows[static_cast<size_t>(ly)] &
                           ~existing->rows[static_cast<size_t>(ly)];
    if (fresh == 0u) continue;
    existing->rows[static_cast<size_t>(ly)] |= fresh;
    added = static_cast<uint16_t>(added + std::popcount(fresh));
    added_or |= fresh;
    if (min_ly == 32) min_ly = ly;
    max_ly = ly;
  }
  if (added == 0u) return false;

  const int32_t bx = cx * Chunk::SIZE;
  const int32_t by = cy * Chunk::SIZE;
  commitAddedTiles(*existing, ChunkCoord{cx, cy, z}, added,
                   bx + std::countr_zero(added_or),
                   bx + (31 - std::countl_zero(added_or)), by + min_ly,
                   by + max_ly);
  return true;
}

bool ChunkTileMask::stampRowSpan(int32_t y, int32_t x0, int32_t x1, int16_t z) {
  if (x0 > x1) return false;
  const int32_t cy = floorDivChunk(y);
  const int ly = localCoord(y);
  const int32_t cx0 = floorDivChunk(x0);
  const int32_t cx1 = floorDivChunk(x1);
  bool any_changed = false;

  for (int32_t cx = cx0; cx <= cx1; ++cx) {
    const int lx0 = (cx == cx0) ? localCoord(x0) : 0;
    const int lx1 = (cx == cx1) ? localCoord(x1) : 31;
    const uint32_t span_mask = rowMaskBits(lx0, lx1);
    const uint64_t key = packChunkKey(cx, cy, z);

    ChunkBitmask32 *chunk = chunks_.tryEmplace(key).first;
    uint32_t &row = chunk->rows[static_cast<size_t>(ly)];
    const uint32_t fresh = span_mask & ~row;
    if (fresh == 0u) continue;

    row |= fresh;
    const int32_t bx = cx * Chunk::SIZE;
    commitAddedTiles(*chunk, ChunkCoord{cx, cy, z},
                     static_cast<uint16_t>(std::popcount(fresh)),
                     bx + std::countr_zero(fresh),
                     bx + (31 - std::countl_zero(fresh)), y, y);
    any_changed = true;
  }
  return any_changed;
}

bool ChunkTileMask::stampBitmaskAt(const ChunkTileMask &localMask,
                                   const Position &origin) {
  if (localMask.empty()) return false;
  if (&localMask == this) {
    ChunkTileMask copy = localMask;
    return stampBitmaskAt(copy, origin);
  }

  bool any_changed = false;
  localMask.chunks_.forEach([&](uint64_t key, const ChunkBitmask32 &src) {
    if (src.count == 0u) return;
    const ChunkCoord sc = unpackChunkKey(key);
    const int16_t dst_z = static_cast<int16_t>(sc.z + origin.z);
    const int32_t base_wx = sc.x * Chunk::SIZE + origin.x;
    const int32_t base_wy = sc.y * Chunk::SIZE + origin.y;
    const int32_t dst_cx0 = floorDivChunk(base_wx);
    const int32_t dst_cy0 = floorDivChunk(base_wy);
    const int shift_x = localCoord(base_wx);
    const int shift_y = localCoord(base_wy);

    std::array<Rows32, 4> quads{}; // 0=TL, 1=TR, 2=BL, 3=BR
    uint8_t active = 0u;
    for (int ly = 0; ly < 32; ++ly) {
      const uint32_t r = src.rows[static_cast<size_t>(ly)];
      if (r == 0u) continue;
      const uint32_t lo = (shift_x == 0) ? r : (r << static_cast<unsigned>(shift_x));
      const uint32_t hi =
          (shift_x == 0) ? 0u : (r >> static_cast<unsigned>(32 - shift_x));
      const int dst_y = ly + shift_y;
      const size_t row_idx = static_cast<size_t>(dst_y < 32 ? dst_y : (dst_y - 32));
      const size_t q_base = (dst_y < 32) ? 0u : 2u;
      if (lo != 0u) {
        quads[q_base][row_idx] |= lo;
        active |= static_cast<uint8_t>(1u << q_base);
      }
      if (hi != 0u) {
        quads[q_base + 1u][row_idx] |= hi;
        active |= static_cast<uint8_t>(1u << (q_base + 1u));
      }
    }
    for (size_t q = 0; q < 4u; ++q) {
      if ((active & (1u << q)) != 0u) {
        any_changed |= orChunkMask(dst_cx0 + static_cast<int32_t>(q & 1u),
                                   dst_cy0 + static_cast<int32_t>(q >> 1u),
                                   dst_z, quads[q]);
      }
    }
  });
  return any_changed;
}

bool ChunkTileMask::unionWith(const ChunkTileMask &other) {
  if (other.empty() || &other == this) return false;
  bool any_changed = false;
  other.chunks_.forEach([&](uint64_t key, const ChunkBitmask32 &src) {
    if (src.count == 0u) return;
    const ChunkCoord c = unpackChunkKey(key);
    any_changed |= orChunkMask(c.x, c.y, c.z, src.rows);
  });
  return any_changed;
}

bool ChunkTileMask::subtractWith(const ChunkTileMask &other) {
  if (other.empty() || empty()) return false;
  if (&other == this) {
    clear();
    return true;
  }
  bool any_changed = false;
  other.chunks_.forEach([&](uint64_t key, const ChunkBitmask32 &sub) {
    if (sub.count == 0u) return;
    const ChunkBitmask32 *existing = chunks_.find(key);
    if (!existing) return;
    Rows32 next_rows{};
    bool changed = false;
    for (size_t ly = 0; ly < 32u; ++ly) {
      next_rows[ly] = existing->rows[ly] & ~sub.rows[ly];
      changed |= (next_rows[ly] != existing->rows[ly]);
    }
    if (changed) {
      const ChunkCoord c = unpackChunkKey(key);
      any_changed |= setChunkMask(c.x, c.y, c.z, next_rows);
    }
  });
  return any_changed;
}

void ChunkTileMask::extractFresh(const ChunkTileMask &painted,
                                 std::vector<Position> &outPositions) const {
  outPositions.clear();
  if (empty()) return;
  chunks_.forEach([&](uint64_t key, const ChunkBitmask32 &mask) {
    if (mask.count == 0u) return;
    const ChunkBitmask32 *p_chunk = painted.chunks_.find(key);
    if (p_chunk && p_chunk->isFull()) return;
    const ChunkCoord coord = unpackChunkKey(key);
    const int32_t bx = coord.x * Chunk::SIZE;
    const int32_t by = coord.y * Chunk::SIZE;
    for (int ly = 0; ly < 32; ++ly) {
      uint32_t fresh =
          p_chunk ? (mask.rows[static_cast<size_t>(ly)] &
                     ~p_chunk->rows[static_cast<size_t>(ly)])
                  : mask.rows[static_cast<size_t>(ly)];
      while (fresh != 0u) {
        const int lx = std::countr_zero(fresh);
        fresh &= (fresh - 1u);
        outPositions.emplace_back(bx + lx, by + ly, coord.z);
      }
    }
  });
}

void ChunkTileMask::extractFreshMask(const ChunkTileMask &painted,
                                     ChunkTileMask &outFresh) const {
  if (&outFresh == this || &outFresh == &painted) {
    ChunkTileMask tmp;
    extractFreshMask(painted, tmp);
    outFresh = std::move(tmp);
    return;
  }
  outFresh.clear();
  if (empty()) return;
  chunks_.forEach([&](uint64_t key, const ChunkBitmask32 &mask) {
    if (mask.count == 0u) return;
    const ChunkBitmask32 *p_chunk = painted.chunks_.find(key);
    if (p_chunk && p_chunk->isFull()) return;
    Rows32 fresh_rows{};
    bool any = false;
    for (size_t ly = 0; ly < 32u; ++ly) {
      const uint32_t f =
          p_chunk ? (mask.rows[ly] & ~p_chunk->rows[ly]) : mask.rows[ly];
      fresh_rows[ly] = f;
      any |= (f != 0u);
    }
    if (any) {
      const ChunkCoord c = unpackChunkKey(key);
      (void)outFresh.setChunkMask(c.x, c.y, c.z, fresh_rows);
    }
  });
}

void ChunkTileMask::dilate3x3(ChunkTileMask &out) const {
  if (&out == this) {
    ChunkTileMask tmp;
    dilate3x3(tmp);
    out = std::move(tmp);
    return;
  }
  out.clear();
  if (empty()) return;

  chunks_.forEach([&](uint64_t key, const ChunkBitmask32 &src) {
    if (src.count == 0u) return;
    const ChunkCoord c = unpackChunkKey(key);

    Rows32 h_rows{}, w_rows{}, e_rows{};
    bool any_w = false;
    bool any_e = false;
    for (size_t ly = 0; ly < 32u; ++ly) {
      const uint32_t r = src.rows[ly];
      h_rows[ly] = (r << 1u) | r | (r >> 1u);
      if ((r & 1u) != 0u) {
        w_rows[ly] = 0x80000000u;
        any_w = true;
      }
      if ((r & 0x80000000u) != 0u) {
        e_rows[ly] = 1u;
        any_e = true;
      }
    }

    (void)out.orChunkMask(c.x, c.y, c.z, verticalDilateRows(h_rows));
    orSingleRow(out, c.x, c.y - 1, c.z, 31u, h_rows[0]);
    orSingleRow(out, c.x, c.y + 1, c.z, 0u, h_rows[31]);
    if (any_w) {
      (void)out.orChunkMask(c.x - 1, c.y, c.z, verticalDilateRows(w_rows));
      orSingleRow(out, c.x - 1, c.y - 1, c.z, 31u, w_rows[0]);
      orSingleRow(out, c.x - 1, c.y + 1, c.z, 0u, w_rows[31]);
    }
    if (any_e) {
      (void)out.orChunkMask(c.x + 1, c.y, c.z, verticalDilateRows(e_rows));
      orSingleRow(out, c.x + 1, c.y - 1, c.z, 31u, e_rows[0]);
      orSingleRow(out, c.x + 1, c.y + 1, c.z, 0u, e_rows[31]);
    }
  });
}

void ChunkTileMask::erode3x3(ChunkTileMask &out) const {
  if (&out == this) {
    ChunkTileMask tmp;
    erode3x3(tmp);
    out = std::move(tmp);
    return;
  }
  out.clear();
  if (empty()) return;

  chunks_.forEach([&](uint64_t key, const ChunkBitmask32 &center) {
    if (center.count == 0u) return;
    const ChunkCoord c = unpackChunkKey(key);
    const auto *nw = findChunk(c.x - 1, c.y - 1, c.z);
    const auto *n = findChunk(c.x, c.y - 1, c.z);
    const auto *ne = findChunk(c.x + 1, c.y - 1, c.z);
    const auto *w = findChunk(c.x - 1, c.y, c.z);
    const auto *e = findChunk(c.x + 1, c.y, c.z);
    const auto *sw = findChunk(c.x - 1, c.y + 1, c.z);
    const auto *s = findChunk(c.x, c.y + 1, c.z);
    const auto *se = findChunk(c.x + 1, c.y + 1, c.z);

    const uint32_t h_above = horizontalErodeRow(
        nw ? nw->rows[31] : 0u, n ? n->rows[31] : 0u, ne ? ne->rows[31] : 0u);
    const uint32_t h_below = horizontalErodeRow(
        sw ? sw->rows[0] : 0u, s ? s->rows[0] : 0u, se ? se->rows[0] : 0u);

    Rows32 h_cur{};
    for (size_t ly = 0; ly < 32u; ++ly) {
      h_cur[ly] = horizontalErodeRow(w ? w->rows[ly] : 0u, center.rows[ly],
                                     e ? e->rows[ly] : 0u);
    }

    Rows32 eroded{};
    bool any = false;
    for (size_t ly = 0; ly < 32u; ++ly) {
      const uint32_t prev = (ly == 0u) ? h_above : h_cur[ly - 1u];
      const uint32_t next = (ly == 31u) ? h_below : h_cur[ly + 1u];
      const uint32_t v = prev & h_cur[ly] & next;
      eroded[ly] = v;
      any |= (v != 0u);
    }
    if (any) (void)out.setChunkMask(c.x, c.y, c.z, eroded);
  });
}

size_t ChunkTileMask::popcountInBounds(int32_t min_x, int32_t min_y,
                                       int32_t max_x, int32_t max_y, int16_t z,
                                       size_t stop_after) const noexcept {
  if (empty() || stop_after == 0u || min_x > max_x || min_y > max_y) return 0u;
  if (z < min_tile_.z || z > max_tile_.z || max_x < min_tile_.x ||
      min_x > max_tile_.x || max_y < min_tile_.y || min_y > max_tile_.y) {
    return 0u;
  }

  const int32_t cx0 = floorDivChunk(min_x);
  const int32_t cx1 = floorDivChunk(max_x);
  const int32_t cy0 = floorDivChunk(min_y);
  const int32_t cy1 = floorDivChunk(max_y);
  const uint64_t span_cx =
      static_cast<uint64_t>(static_cast<int64_t>(cx1) - cx0 + 1);
  const uint64_t span_cy =
      static_cast<uint64_t>(static_cast<int64_t>(cy1) - cy0 + 1);

  size_t total = 0u;
  auto accumulateChunk = [&](int32_t cx, int32_t cy,
                             const ChunkBitmask32 &chunk) noexcept {
    if (chunk.count == 0u) return;
    if (cx > cx0 && cx < cx1 && cy > cy0 && cy < cy1) {
      total += chunk.count;
      return;
    }
    const int lx0 = (cx == cx0) ? localCoord(min_x) : 0;
    const int lx1 = (cx == cx1) ? localCoord(max_x) : 31;
    const int ly0 = (cy == cy0) ? localCoord(min_y) : 0;
    const int ly1 = (cy == cy1) ? localCoord(max_y) : 31;
    const uint32_t x_mask = rowMaskBits(lx0, lx1);
    for (int ly = ly0; ly <= ly1; ++ly) {
      total += static_cast<size_t>(
          std::popcount(chunk.rows[static_cast<size_t>(ly)] & x_mask));
      if (total >= stop_after) return;
    }
  };

  if (span_cx <= 4096u && span_cy <= 4096u &&
      (span_cx * span_cy) <= chunks_.size()) {
    for (int32_t cy = cy0; cy <= cy1; ++cy) {
      for (int32_t cx = cx0; cx <= cx1; ++cx) {
        if (const ChunkBitmask32 *ch = findChunk(cx, cy, z)) {
          accumulateChunk(cx, cy, *ch);
          if (total >= stop_after) return total;
        }
      }
    }
    return total;
  }

  chunks_.forEach([&](uint64_t key, const ChunkBitmask32 &chunk) {
    if (total >= stop_after || chunk.count == 0u) return;
    const ChunkCoord c = unpackChunkKey(key);
    if (c.z == z && c.x >= cx0 && c.x <= cx1 && c.y >= cy0 && c.y <= cy1) {
      accumulateChunk(c.x, c.y, chunk);
    }
  });
  return total;
}

size_t ChunkTileMask::popcountInBounds(const ViewportTileBounds &bounds,
                                       int16_t z_min, int16_t z_max,
                                       size_t stop_after) const noexcept {
  if (empty() || stop_after == 0u || z_min > z_max) return 0u;
  const int16_t lo_z = std::max(z_min, min_tile_.z);
  const int16_t hi_z = std::min(z_max, max_tile_.z);
  size_t total = 0u;
  for (int16_t z = lo_z; z <= hi_z; ++z) {
    total += popcountInBounds(bounds.min_x, bounds.min_y, bounds.max_x,
                              bounds.max_y, z, stop_after - total);
    if (total >= stop_after) return total;
  }
  return total;
}

const ChunkBitmask32 *ChunkTileMask::findChunk(int32_t cx, int32_t cy,
                                               int16_t z) const noexcept {
  return chunks_.find(packChunkKey(cx, cy, z));
}

bool ChunkTileMask::collectDirtyChunksSince(
    uint64_t &inOutMaskId, uint64_t &inOutCursor,
    std::vector<DirtyChunkDelta> &out) const {
  out.clear();
  if (inOutMaskId != mask_id_) {
    inOutMaskId = mask_id_;
    inOutCursor = dirty_seq_;
    return false;
  }
  if (inOutCursor == dirty_seq_) return true;
  if (inOutCursor > dirty_seq_ ||
      (dirty_seq_ - inOutCursor) > kDirtyRingCapacity) {
    inOutMaskId = mask_id_;
    inOutCursor = dirty_seq_;
    return false;
  }

  Core::FlatHashSet<uint64_t> emitted_removed;
  for (uint64_t seq = dirty_seq_; seq > inOutCursor; --seq) {
    const size_t slot =
        static_cast<size_t>((seq - 1u) & (kDirtyRingCapacity - 1u));
    const DirtyChunkDelta &entry = dirty_ring_[slot];
    const ChunkBitmask32 *live = findChunk(entry.coord);
    if (entry.removed) {
      if (live != nullptr) continue;
      if (!emitted_removed.insert(entry.coord.pack())) continue;
      out.push_back(entry);
    } else {
      if (live == nullptr || live->rev != entry.rev) continue;
      out.push_back(entry);
    }
  }
  std::reverse(out.begin(), out.end());
  inOutCursor = dirty_seq_;
  return true;
}

void ChunkTileMask::clear() noexcept {
  const bool had_data = !chunks_.empty() || dirty_seq_ != 0u;
  chunks_.clear();
  dirty_ring_.clear();
  tile_count_ = 0u;
  dirty_seq_ = 0u;
  min_tile_ = {0, 0, 0};
  max_tile_ = {0, 0, 0};
  if (++mask_id_ == 0u) mask_id_ = 1u;
  if (had_data) (void)bumpGeneration();
}

void ChunkTileMask::resetAndRelease() {
  clear();
  chunks_.resetAndRelease();
  dirty_ring_.shrink_to_fit();
}

} // namespace MapEditor::Domain
