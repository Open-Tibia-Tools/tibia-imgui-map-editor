#include "LightCache.h"

namespace MapEditor {
namespace Rendering {

LightCache::LightCache() {
  index_map_.reserve(1024);
  pool_.reserve(1024);
}

LightCache::~LightCache() = default;

uint64_t LightCache::chunkKey(int32_t x, int32_t y, int16_t z) {
  uint64_t key = 0;
  key |= (static_cast<uint64_t>(x + 0x800000) & 0xFFFFFFu) << 32;
  key |= (static_cast<uint64_t>(y + 0x800000) & 0xFFFFFFu) << 8;
  key |= static_cast<uint64_t>(static_cast<uint8_t>(z));
  return key;
}

void LightCache::unlinkLRU(uint32_t idx) {
  CachedLightGrid &g = pool_[idx];
  if (g.lru_prev != INVALID_SLOT) {
    pool_[g.lru_prev].lru_next = g.lru_next;
  } else if (lru_head_ == idx) {
    lru_head_ = g.lru_next;
  }
  if (g.lru_next != INVALID_SLOT) {
    pool_[g.lru_next].lru_prev = g.lru_prev;
  } else if (lru_tail_ == idx) {
    lru_tail_ = g.lru_prev;
  }
  g.lru_prev = INVALID_SLOT;
  g.lru_next = INVALID_SLOT;
}

void LightCache::touchLRU(uint32_t idx) {
  if (lru_head_ == idx) {
    return;
  }
  unlinkLRU(idx);
  CachedLightGrid &g = pool_[idx];
  g.lru_prev = INVALID_SLOT;
  g.lru_next = lru_head_;
  if (lru_head_ != INVALID_SLOT) {
    pool_[lru_head_].lru_prev = idx;
  } else {
    lru_tail_ = idx;
  }
  lru_head_ = idx;
}

void LightCache::evictSlot(uint32_t idx) {
  CachedLightGrid &entry = pool_[idx];
  if (!entry.active) {
    return;
  }
  unlinkLRU(idx);
  index_map_.erase(entry.key);
  entry.active = false;
  entry.is_valid = false;
  entry.uniform_ambient = false;
  free_pool_indices_.push_back(idx);
}

void LightCache::evictLRUIfNeeded(uint32_t protect_idx) {
  while (index_map_.size() > MAX_ENTRIES && lru_tail_ != INVALID_SLOT) {
    uint32_t victim = lru_tail_;
    if (victim == protect_idx) {
      victim = pool_[victim].lru_prev;
      if (victim == INVALID_SLOT) {
        break;
      }
    }
    evictSlot(victim);
  }
}

CachedLightGrid *LightCache::getGrid(int32_t chunk_x, int32_t chunk_y,
                                     int16_t chunk_z) {
  if (uint32_t *idx = index_map_.find(chunkKey(chunk_x, chunk_y, chunk_z))) {
    CachedLightGrid &grid = pool_[*idx];
    if (grid.active && grid.is_valid) {
      touchLRU(*idx);
      return &grid;
    }
  }
  return nullptr;
}

CachedLightGrid *LightCache::getOrCreateGrid(int32_t chunk_x, int32_t chunk_y,
                                             int16_t chunk_z) {
  const uint64_t key = chunkKey(chunk_x, chunk_y, chunk_z);
  if (uint32_t *existing = index_map_.find(key)) {
    const uint32_t idx = *existing;
    touchLRU(idx);
    return &pool_[idx];
  }

  uint32_t idx = INVALID_SLOT;
  if (!free_pool_indices_.empty()) {
    idx = free_pool_indices_.back();
    free_pool_indices_.pop_back();
  } else {
    idx = static_cast<uint32_t>(pool_.size());
    pool_.emplace_back();
  }

  CachedLightGrid &entry = pool_[idx];
  entry.key = key;
  entry.lru_prev = INVALID_SLOT;
  entry.lru_next = INVALID_SLOT;
  entry.pool_index = idx;
  entry.is_valid = false;
  entry.uniform_ambient = false;
  entry.active = true;

  index_map_[key] = idx;
  touchLRU(idx);

  if (index_map_.size() > MAX_ENTRIES) {
    evictLRUIfNeeded(idx);
  }
  return &pool_[idx];
}

bool LightCache::ensureConfig(const LightCacheConfig &config) {
  if (has_config_ && config_ == config) {
    return false;
  }
  clear();
  config_ = config;
  has_config_ = true;
  return true;
}

void LightCache::invalidate(int32_t chunk_x, int32_t chunk_y, int16_t chunk_z) {
  if (uint32_t *idx = index_map_.find(chunkKey(chunk_x, chunk_y, chunk_z))) {
    pool_[*idx].is_valid = false;
  }
}

void LightCache::invalidateRegion(int32_t min_x, int32_t min_y, int32_t max_x,
                                  int32_t max_y, int16_t chunk_z) {
  for (int32_t y = min_y; y <= max_y; ++y) {
    for (int32_t x = min_x; x <= max_x; ++x) {
      if (uint32_t *idx = index_map_.find(chunkKey(x, y, chunk_z))) {
        pool_[*idx].is_valid = false;
      }
    }
  }
}

void LightCache::clear() {
  pool_.clear();
  free_pool_indices_.clear();
  index_map_.clear();
  lru_head_ = INVALID_SLOT;
  lru_tail_ = INVALID_SLOT;
  has_config_ = false;
}

} // namespace Rendering
} // namespace MapEditor
