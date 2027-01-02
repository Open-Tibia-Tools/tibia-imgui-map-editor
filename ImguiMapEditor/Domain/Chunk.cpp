#include "ChunkedMap.h"
#include <algorithm>
#include <bit>
#include <limits>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Domain {

// ========== Chunk Implementation ==========

Tile *Chunk::getTile(int local_x, int local_y) const {
  if (local_x < 0 || local_x >= SIZE || local_y < 0 || local_y >= SIZE) {
    return nullptr;
  }
  return getTileUnsafe(local_x, local_y);
}

uint16_t Chunk::allocSlot() {
  if (!free_slots_.empty()) {
    const uint16_t s = free_slots_.back();
    free_slots_.pop_back();
    return s;
  }
  const uint16_t s = next_slot_++;
  const size_t page_idx = static_cast<size_t>(s >> PAGE_SHIFT);
  if (page_idx >= pages_.size()) {
    pages_.push_back(std::make_unique<TilePage>());
  }
  return s;
}

Tile *Chunk::emplaceTile(int local_x, int local_y, const Position &pos,
                         bool mark_dirty) {
  if (local_x < 0 || local_x >= SIZE || local_y < 0 || local_y >= SIZE) {
    return nullptr;
  }
  const int idx = toIndex(local_x, local_y);
  uint16_t slot = tile_indices_[idx];
  Tile *t = nullptr;
  if (slot != EMPTY_SLOT) {
    t = getTileBySlot(slot);
    if (t->hasSpawn()) spawn_count_--;
    creature_count_ -= static_cast<int>(t->getCreatureCount());
    updatePodiumCount(-static_cast<int32_t>(t->getPodiumCount()));
    *t = Tile(pos);
  } else {
    slot = allocSlot();
    tile_indices_[idx] = slot;
    occupancy_mask_[idx >> 6] |= (1ULL << (idx & 63));
    non_empty_count_++;
    t = getTileBySlot(slot);
    t->setPosition(pos);
  }
  t->setParentChunk(this);
  if (mark_dirty) {
    invalidateSpawns();
    setDirty(true);
  }
  return t;
}

void Chunk::setTile(int local_x, int local_y, std::unique_ptr<Tile> tile) {
  if (local_x < 0 || local_x >= SIZE || local_y < 0 || local_y >= SIZE) {
    return;
  }
  if (!tile) {
    (void)removeTile(local_x, local_y);
    return;
  }
  const int idx = toIndex(local_x, local_y);
  uint16_t slot = tile_indices_[idx];
  Tile *t = nullptr;
  if (slot != EMPTY_SLOT) {
    t = getTileBySlot(slot);
    if (t->hasSpawn()) spawn_count_--;
    creature_count_ -= static_cast<int>(t->getCreatureCount());
    updatePodiumCount(-static_cast<int32_t>(t->getPodiumCount()));
  } else {
    slot = allocSlot();
    tile_indices_[idx] = slot;
    occupancy_mask_[idx >> 6] |= (1ULL << (idx & 63));
    non_empty_count_++;
    t = getTileBySlot(slot);
  }
  if (tile->hasSpawn()) spawn_count_++;
  creature_count_ += static_cast<int>(tile->getCreatureCount());
  tile->refreshCachedPodiumCount();
  updatePodiumCount(static_cast<int32_t>(tile->getPodiumCount()));
  *t = std::move(*tile);
  t->setParentChunk(this);
  invalidateSpawns();
  setDirty(true);
}

std::unique_ptr<Tile> Chunk::removeTile(int local_x, int local_y) {
  if (local_x < 0 || local_x >= SIZE || local_y < 0 || local_y >= SIZE) {
    return nullptr;
  }
  const int idx = toIndex(local_x, local_y);
  const uint16_t slot = tile_indices_[idx];
  if (slot == EMPTY_SLOT) {
    return nullptr;
  }
  Tile *t = getTileBySlot(slot);
  non_empty_count_--;
  tile_indices_[idx] = EMPTY_SLOT;
  occupancy_mask_[idx >> 6] &= ~(1ULL << (idx & 63));
  if (t->hasSpawn()) spawn_count_--;
  creature_count_ -= static_cast<int>(t->getCreatureCount());
  updatePodiumCount(-static_cast<int32_t>(t->getPodiumCount()));
  auto out = std::make_unique<Tile>(std::move(*t));
  out->setParentChunk(nullptr);
  if (non_empty_count_ == 0) {
    pages_.clear();
    free_slots_.clear();
    next_slot_ = 0;
    podium_count_ = 0;
  } else {
    *t = Tile();
    free_slots_.push_back(slot);
  }
  invalidateSpawns();
  setDirty(true);
  return out;
}

void Chunk::mergeFrom(Chunk &src) {
  for (int w = 0; w < MASK_WORDS; ++w) {
    uint64_t smask = src.occupancy_mask_[w];
    while (smask != 0) {
      const int b = std::countr_zero(smask);
      smask &= (smask - 1);
      const int idx = (w << 6) | b;
      Tile *src_tile = src.getTileBySlot(src.tile_indices_[idx]);
      uint16_t dst_slot = tile_indices_[idx];
      Tile *dst_tile = nullptr;
      if (dst_slot != EMPTY_SLOT) {
        dst_tile = getTileBySlot(dst_slot);
        if (dst_tile->hasSpawn()) spawn_count_--;
        creature_count_ -= static_cast<int>(dst_tile->getCreatureCount());
        updatePodiumCount(-static_cast<int32_t>(dst_tile->getPodiumCount()));
      } else {
        dst_slot = allocSlot();
        tile_indices_[idx] = dst_slot;
        occupancy_mask_[w] |= (1ULL << b);
        non_empty_count_++;
        dst_tile = getTileBySlot(dst_slot);
      }
      if (src_tile->hasSpawn()) spawn_count_++;
      creature_count_ += static_cast<int>(src_tile->getCreatureCount());
      src_tile->refreshCachedPodiumCount();
      updatePodiumCount(static_cast<int32_t>(src_tile->getPodiumCount()));
      *dst_tile = std::move(*src_tile);
      dst_tile->setParentChunk(this);
      src.tile_indices_[idx] = EMPTY_SLOT;
    }
    src.occupancy_mask_[w] = 0;
  }
  src.pages_.clear();
  src.free_slots_.clear();
  src.next_slot_ = 0;
  src.non_empty_count_ = 0;
  src.spawn_count_ = 0;
  src.creature_count_ = 0;
  src.podium_count_ = 0;
  invalidateSpawns();
  setDirty(true);
}

void Chunk::setDirty(bool d) noexcept {
  dirty_ = d;
  if (d) {
    ++content_version_;
    if (parent_floor_) {
      parent_floor_->notifyChunkMutated(world_x, world_y);
    }
  }
}

void Chunk::invalidateSpawns() {
  spawns_dirty_ = true;
  if (parent_floor_) {
    parent_floor_->invalidateSpawnSummary();
  }
}

const std::vector<Tile *> &Chunk::getSpawnTiles() const {
  if (spawns_dirty_) updateSpawnCache();
  return spawn_tiles_;
}

int32_t Chunk::getMaxFiniteSpawnRadius() const {
  if (spawns_dirty_) updateSpawnCache();
  return max_finite_spawn_radius_;
}

void Chunk::updateSpawnCache() const {
  spawn_tiles_.clear();
  max_finite_spawn_radius_ = 0;
  if (spawn_count_ > 0) {
    spawn_tiles_.reserve(static_cast<size_t>(spawn_count_));
    for (int w = 0; w < MASK_WORDS; ++w) {
      uint64_t mask = occupancy_mask_[w];
      while (mask != 0) {
        const int bit = std::countr_zero(mask);
        mask &= (mask - 1);
        Tile *t = getTileBySlot(tile_indices_[(w << 6) | bit]);
        if (const Spawn *sp = t->getSpawn()) {
          spawn_tiles_.push_back(t);
          max_finite_spawn_radius_ =
              std::max(max_finite_spawn_radius_, sp->maxFiniteRadius());
        }
      }
    }
  }
  spawns_dirty_ = false;
}

// ========== ChunkedFloor Implementation ==========

void ChunkedFloor::rebindChunkParents() noexcept {
  forEachChunkMutable([this](Chunk *chunk) {
    if (chunk) {
      chunk->setParentFloor(this);
    }
  });
}

ChunkedFloor::ChunkedFloor(ChunkedFloor &&other) noexcept
    : pages_(std::move(other.pages_)),
      overflow_chunks_(std::move(other.overflow_chunks_)),
      content_version_(other.content_version_),
      overflow_content_version_(other.overflow_content_version_),
      next_superchunk_version_(other.next_superchunk_version_),
      spawn_summary_(other.spawn_summary_),
      spawn_summary_dirty_(other.spawn_summary_dirty_) {
  other.content_version_ = 1;
  other.overflow_content_version_ = 1;
  other.next_superchunk_version_ = 2;
  other.spawn_summary_ = {};
  other.spawn_summary_dirty_ = false;
  rebindChunkParents();
}

ChunkedFloor &ChunkedFloor::operator=(ChunkedFloor &&other) noexcept {
  if (this == &other) {
    return *this;
  }
  pages_ = std::move(other.pages_);
  overflow_chunks_ = std::move(other.overflow_chunks_);
  content_version_ = other.content_version_;
  overflow_content_version_ = other.overflow_content_version_;
  next_superchunk_version_ = other.next_superchunk_version_;
  spawn_summary_ = other.spawn_summary_;
  spawn_summary_dirty_ = other.spawn_summary_dirty_;
  other.content_version_ = 1;
  other.overflow_content_version_ = 1;
  other.next_superchunk_version_ = 2;
  other.spawn_summary_ = {};
  other.spawn_summary_dirty_ = false;
  rebindChunkParents();
  return *this;
}

Tile *ChunkedFloor::getTile(int32_t x, int32_t y) const {
  int32_t chunk_x, chunk_y;
  int local_x, local_y;
  worldToChunk(x, y, chunk_x, chunk_y, local_x, local_y);

  Chunk *chunk = getChunk(chunk_x, chunk_y);
  if (!chunk) {
    return nullptr;
  }
  return chunk->getTileUnsafe(local_x, local_y);
}

Tile *ChunkedFloor::getOrCreateTile(int32_t x, int32_t y) {
  int32_t chunk_x, chunk_y;
  int local_x, local_y;
  worldToChunk(x, y, chunk_x, chunk_y, local_x, local_y);

  Chunk *chunk = getOrCreateChunk(chunk_x, chunk_y);
  if (!chunk) {
    return nullptr;
  }

  Tile *tile = chunk->getTileUnsafe(local_x, local_y);
  if (tile) {
    return tile;
  }
  return chunk->emplaceTile(local_x, local_y, Position(x, y, 0));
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

Chunk *ChunkedFloor::getOrCreateChunk(int32_t chunk_x, int32_t chunk_y) {
  if ((static_cast<uint32_t>(chunk_x) | static_cast<uint32_t>(chunk_y)) <
      static_cast<uint32_t>(FLAT_CHUNK_LIMIT)) {
    if (!pages_) {
      pages_ = std::make_unique<
          std::array<std::unique_ptr<Superchunk>, PAGE_DIM * PAGE_DIM>>();
    }
    const size_t page_idx =
        (static_cast<size_t>(chunk_y >> SUPERCHUNK_BITS) << PAGE_BITS) |
        static_cast<size_t>(chunk_x >> SUPERCHUNK_BITS);
    auto &sc = (*pages_)[page_idx];
    if (!sc) {
      sc = std::make_unique<Superchunk>();
      sc->content_version = next_superchunk_version_++;
    }
    const int lx = chunk_x & (SUPERCHUNK_DIM - 1);
    const int ly = chunk_y & (SUPERCHUNK_DIM - 1);
    const size_t local_idx =
        (static_cast<size_t>(ly) << SUPERCHUNK_BITS) | static_cast<size_t>(lx);
    auto &slot = sc->chunks[local_idx];
    if (!slot) {
      slot = std::make_unique<Chunk>();
      slot->world_x = chunk_x * Chunk::SIZE;
      slot->world_y = chunk_y * Chunk::SIZE;
      slot->setParentFloor(this);
      sc->col_masks[ly] |= (1u << lx);
      sc->row_mask |= (1u << ly);
      sc->occupied_count++;
    }
    return slot.get();
  }

  const uint64_t key = chunkKey(chunk_x, chunk_y);
  auto [slot_ptr, inserted] = overflow_chunks_.tryEmplace(key, nullptr);
  if (inserted) {
    auto chunk = std::make_unique<Chunk>();
    chunk->world_x = chunk_x * Chunk::SIZE;
    chunk->world_y = chunk_y * Chunk::SIZE;
    chunk->setParentFloor(this);
    *slot_ptr = std::move(chunk);
  }
  return slot_ptr->get();
}

void ChunkedFloor::insertOrMergeChunk(int32_t chunk_x, int32_t chunk_y,
                                      std::unique_ptr<Chunk> chunk) {
  if (!chunk || chunk->isEmpty()) {
    return;
  }

  auto mergeInto = [](Chunk *dst, Chunk *src) { dst->mergeFrom(*src); };

  if ((static_cast<uint32_t>(chunk_x) | static_cast<uint32_t>(chunk_y)) <
      static_cast<uint32_t>(FLAT_CHUNK_LIMIT)) {
    if (!pages_) {
      pages_ = std::make_unique<
          std::array<std::unique_ptr<Superchunk>, PAGE_DIM * PAGE_DIM>>();
    }
    const size_t page_idx =
        (static_cast<size_t>(chunk_y >> SUPERCHUNK_BITS) << PAGE_BITS) |
        static_cast<size_t>(chunk_x >> SUPERCHUNK_BITS);
    auto &sc = (*pages_)[page_idx];
    if (!sc) {
      sc = std::make_unique<Superchunk>();
      sc->content_version = next_superchunk_version_++;
    }
    const int lx = chunk_x & (SUPERCHUNK_DIM - 1);
    const int ly = chunk_y & (SUPERCHUNK_DIM - 1);
    const size_t local_idx =
        (static_cast<size_t>(ly) << SUPERCHUNK_BITS) | static_cast<size_t>(lx);
    auto &slot = sc->chunks[local_idx];
    if (!slot) {
      chunk->setParentFloor(this);
      slot = std::move(chunk);
      sc->col_masks[ly] |= (1u << lx);
      sc->row_mask |= (1u << ly);
      sc->occupied_count++;
      notifyChunkCoordMutated(chunk_x, chunk_y);
      if (slot->hasSpawns()) {
        invalidateSpawnSummary();
      }
    } else {
      mergeInto(slot.get(), chunk.get());
    }
    return;
  }

  const uint64_t key = chunkKey(chunk_x, chunk_y);
  auto [slot_ptr, inserted] = overflow_chunks_.tryEmplace(key, nullptr);
  if (inserted) {
    chunk->setParentFloor(this);
    const bool has_sp = chunk->hasSpawns();
    *slot_ptr = std::move(chunk);
    notifyChunkCoordMutated(chunk_x, chunk_y);
    if (has_sp) {
      invalidateSpawnSummary();
    }
  } else {
    mergeInto(slot_ptr->get(), chunk.get());
  }
}

void ChunkedFloor::getChunksInRegion(int32_t min_x, int32_t min_y,
                                     int32_t max_x, int32_t max_y,
                                     std::vector<Chunk *> &out_result) const {
  const int32_t min_chunk_x = min_x >> 5;
  const int32_t min_chunk_y = min_y >> 5;
  const int32_t max_chunk_x = max_x >> 5;
  const int32_t max_chunk_y = max_y >> 5;

  if (min_chunk_x > max_chunk_x || min_chunk_y > max_chunk_y) {
    return;
  }

  const size_t start_size = out_result.size();

  // Fast path: 2-level flat page directory for [0..2047]x[0..2047] chunks.
  // Traverses in strict row-major (cy ascending, cx ascending) NW->SE order.
  if (pages_) {
    const int32_t flat_min_x = std::max<int32_t>(0, min_chunk_x);
    const int32_t flat_max_x = std::min<int32_t>(FLAT_CHUNK_LIMIT - 1, max_chunk_x);
    const int32_t flat_min_y = std::max<int32_t>(0, min_chunk_y);
    const int32_t flat_max_y = std::min<int32_t>(FLAT_CHUNK_LIMIT - 1, max_chunk_y);

    if (flat_min_x <= flat_max_x && flat_min_y <= flat_max_y) {
      const int32_t p_min_x = flat_min_x >> SUPERCHUNK_BITS;
      const int32_t p_max_x = flat_max_x >> SUPERCHUNK_BITS;
      const int32_t p_min_y = flat_min_y >> SUPERCHUNK_BITS;
      const int32_t p_max_y = flat_max_y >> SUPERCHUNK_BITS;

      for (int32_t py = p_min_y; py <= p_max_y; ++py) {
        const int32_t ly_min =
            (py == p_min_y) ? (flat_min_y & (SUPERCHUNK_DIM - 1)) : 0;
        const int32_t ly_max = (py == p_max_y)
                                   ? (flat_max_y & (SUPERCHUNK_DIM - 1))
                                   : (SUPERCHUNK_DIM - 1);
        const uint32_t row_window =
            (ly_max == 31 ? ~0u : ((1u << (ly_max + 1)) - 1u)) &
            ~((1u << ly_min) - 1u);

        if (p_min_x == p_max_x) {
          // Single superchunk column: directly emit in row-major order
          const Superchunk *sc =
              (*pages_)[(static_cast<size_t>(py) << PAGE_BITS) |
                        static_cast<size_t>(p_min_x)]
                  .get();
          if (!sc || sc->occupied_count == 0)
            continue;
          const int32_t lx_min = flat_min_x & (SUPERCHUNK_DIM - 1);
          const int32_t lx_max = flat_max_x & (SUPERCHUNK_DIM - 1);
          const uint32_t col_window =
              (lx_max == 31 ? ~0u : ((1u << (lx_max + 1)) - 1u)) &
              ~((1u << lx_min) - 1u);
          uint32_t rm = sc->row_mask & row_window;
          while (rm != 0) {
            const int ry = std::countr_zero(rm);
            rm &= (rm - 1);
            uint32_t cm = sc->col_masks[ry] & col_window;
            const size_t row_base = static_cast<size_t>(ry) << SUPERCHUNK_BITS;
            while (cm != 0) {
              const int rx = std::countr_zero(cm);
              cm &= (cm - 1);
              Chunk *c = sc->chunks[row_base | static_cast<size_t>(rx)].get();
              if (c && !c->isEmpty()) {
                out_result.push_back(c);
              }
            }
          }
        } else {
          // Multiple superchunk columns: iterate rows across intersecting
          // superchunks to preserve strict (cy ascending, cx ascending) order.
          uint32_t combined_rows = 0;
          for (int32_t px = p_min_x; px <= p_max_x; ++px) {
            const Superchunk *sc =
                (*pages_)[(static_cast<size_t>(py) << PAGE_BITS) |
                          static_cast<size_t>(px)]
                    .get();
            if (sc && sc->occupied_count > 0) {
              combined_rows |= sc->row_mask;
            }
          }
          uint32_t rm = combined_rows & row_window;
          while (rm != 0) {
            const int ry = std::countr_zero(rm);
            rm &= (rm - 1);
            const size_t row_base = static_cast<size_t>(ry) << SUPERCHUNK_BITS;
            for (int32_t px = p_min_x; px <= p_max_x; ++px) {
              const Superchunk *sc =
                  (*pages_)[(static_cast<size_t>(py) << PAGE_BITS) |
                            static_cast<size_t>(px)]
                      .get();
              if (!sc || sc->occupied_count == 0)
                continue;
              const int32_t lx_min =
                  (px == p_min_x) ? (flat_min_x & (SUPERCHUNK_DIM - 1)) : 0;
              const int32_t lx_max = (px == p_max_x)
                                         ? (flat_max_x & (SUPERCHUNK_DIM - 1))
                                         : (SUPERCHUNK_DIM - 1);
              const uint32_t col_window =
                  (lx_max == 31 ? ~0u : ((1u << (lx_max + 1)) - 1u)) &
                  ~((1u << lx_min) - 1u);
              uint32_t cm = sc->col_masks[ry] & col_window;
              while (cm != 0) {
                const int rx = std::countr_zero(cm);
                cm &= (cm - 1);
                Chunk *c = sc->chunks[row_base | static_cast<size_t>(rx)].get();
                if (c && !c->isEmpty()) {
                  out_result.push_back(c);
                }
              }
            }
          }
        }
      }
    }
  }

  // Overflow chunks (negative or >= 2048 chunk coords)
  if (!overflow_chunks_.empty()) {
    const size_t before_overflow = out_result.size();
    overflow_chunks_.forEach(
        [&](uint64_t, const std::unique_ptr<Chunk> &chunk) {
          const int32_t cx = chunk->world_x >> 5;
          const int32_t cy = chunk->world_y >> 5;
          if (cx >= min_chunk_x && cx <= max_chunk_x && cy >= min_chunk_y &&
              cy <= max_chunk_y && !chunk->isEmpty()) {
            out_result.push_back(chunk.get());
          }
        });
    if (out_result.size() > before_overflow) {
      std::sort(out_result.begin() + static_cast<ptrdiff_t>(start_size),
                out_result.end(), [](const Chunk *a, const Chunk *b) {
                  if (a->world_y != b->world_y)
                    return a->world_y < b->world_y;
                  return a->world_x < b->world_x;
                });
    }
  }
}

const FloorSpawnSummary &ChunkedFloor::getSpawnSummary() const {
  if (spawn_summary_dirty_) {
    spawn_summary_.max_finite_radius = 0;
    forEachChunk([this](const Chunk *chunk) {
      if (!chunk || !chunk->hasSpawns()) {
        return;
      }
      spawn_summary_.max_finite_radius = std::max(
          spawn_summary_.max_finite_radius, chunk->getMaxFiniteSpawnRadius());
    });
    spawn_summary_dirty_ = false;
  }
  return spawn_summary_;
}

size_t ChunkedFloor::getTileCount() const {
  size_t count = 0;
  forEachChunk([&](const Chunk *chunk) {
    count += static_cast<size_t>(chunk->getNonEmptyCount());
  });
  return count;
}

void ChunkedFloor::clear() {
  pages_.reset();
  overflow_chunks_.clear();
  ++content_version_;
  ++overflow_content_version_;
  ++next_superchunk_version_;
  spawn_summary_.max_finite_radius = 0;
  spawn_summary_dirty_ = false;
}

} // namespace Domain
} // namespace MapEditor
