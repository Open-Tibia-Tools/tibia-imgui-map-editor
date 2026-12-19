#pragma once

#include "Core/FlatHashMap.h"
#include <array>
#include <cstdint>
#include <vector>

namespace MapEditor {
namespace Rendering {

struct LightCacheConfig {
  uint8_t ambient_color = 215;
  uint8_t ambient_level = 255;
  int16_t start_floor = -1;
  int16_t end_floor = -1;
  int16_t current_floor = -1;
  bool show_all_floors = false;

  bool operator==(const LightCacheConfig &) const = default;
};

struct CachedLightGrid {
  static constexpr int SIZE = 32;
  std::array<uint32_t, SIZE * SIZE> pixels{};
  uint64_t key = 0;
  uint32_t lru_prev = UINT32_MAX;
  uint32_t lru_next = UINT32_MAX;
  uint32_t pool_index = UINT32_MAX;
  bool is_valid = false;
  bool uniform_ambient = false;
  bool active = false;
};

class LightCache {
public:
  static constexpr size_t MAX_ENTRIES = 8192u;
  static constexpr uint32_t INVALID_SLOT = UINT32_MAX;

  LightCache();
  ~LightCache();

  LightCache(const LightCache &) = delete;
  LightCache &operator=(const LightCache &) = delete;

  CachedLightGrid *getGrid(int32_t chunk_x, int32_t chunk_y, int16_t chunk_z);
  CachedLightGrid *getOrCreateGrid(int32_t chunk_x, int32_t chunk_y,
                                   int16_t chunk_z);

  bool ensureConfig(const LightCacheConfig &config);
  void invalidate(int32_t chunk_x, int32_t chunk_y, int16_t chunk_z);
  void invalidateRegion(int32_t min_chunk_x, int32_t min_chunk_y,
                        int32_t max_chunk_x, int32_t max_chunk_y,
                        int16_t chunk_z);
  void clear();

  size_t size() const { return index_map_.size(); }

private:
  static uint64_t chunkKey(int32_t x, int32_t y, int16_t z);

  void unlinkLRU(uint32_t idx);
  void touchLRU(uint32_t idx);
  void evictLRUIfNeeded(uint32_t protect_idx);
  void evictSlot(uint32_t idx);

  std::vector<CachedLightGrid> pool_;
  std::vector<uint32_t> free_pool_indices_;
  Core::FlatHashMap<uint64_t, uint32_t> index_map_;

  uint32_t lru_head_ = INVALID_SLOT; // Most recently used
  uint32_t lru_tail_ = INVALID_SLOT; // Least recently used
  LightCacheConfig config_{};
  bool has_config_ = false;
};

} // namespace Rendering
} // namespace MapEditor
