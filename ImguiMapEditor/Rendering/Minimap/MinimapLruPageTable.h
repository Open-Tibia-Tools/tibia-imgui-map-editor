#pragma once

#include "Rendering/Core/GpuDevice.h"
#include <cstddef>
#include <cstdint>
#include <list>
#include <unordered_map>

namespace MapEditor::Rendering {

/**
 * Overflow-safe integer floor division for negative coordinates (incl. INT32_MIN).
 */
[[nodiscard]] constexpr int32_t minimapFloorDiv(int32_t a, int32_t b) noexcept {
  const int32_t q = a / b;
  const int32_t r = a % b;
  return (r != 0 && ((r < 0) != (b < 0))) ? (q - 1) : q;
}

struct MinimapPageKey {
  uint64_t map_key = 0u;
  uint64_t client_key = 0u;
  int16_t floor = 0;
  int32_t page_x = 0;
  int32_t page_y = 0;

  bool operator==(const MinimapPageKey &o) const noexcept = default;
};

struct MinimapPageKeyHash {
  size_t operator()(const MinimapPageKey &k) const noexcept {
    size_t h = static_cast<size_t>(k.map_key ^ (k.map_key >> 32));
    h ^= static_cast<size_t>(k.client_key ^ (k.client_key >> 32)) +
         0x9e3779b9u + (h << 6) + (h >> 2);
    h ^= static_cast<size_t>(static_cast<uint16_t>(k.floor)) + 0x9e3779b9u +
         (h << 6) + (h >> 2);
    h ^= static_cast<size_t>(static_cast<uint32_t>(k.page_x)) + 0x9e3779b9u +
         (h << 6) + (h >> 2);
    h ^= static_cast<size_t>(static_cast<uint32_t>(k.page_y)) + 0x9e3779b9u +
         (h << 6) + (h >> 2);
    return h;
  }
};

/**
 * Shared LRU page table with deferred GPU texture release on eviction/clear.
 * Entry must expose `GpuTexture texture;` and `std::list<MinimapPageKey>::iterator lru_it;`.
 */
template <typename Entry, size_t MaxPages>
class MinimapLruPageTable {
public:
  void bindDevice(GpuDevice *device) {
    if (device_ != device) {
      clear();
      device_ = device;
    }
  }

  [[nodiscard]] size_t size() const noexcept { return entries_.size(); }

  [[nodiscard]] Entry *find(const MinimapPageKey &key) noexcept {
    auto it = entries_.find(key);
    return (it != entries_.end()) ? &it->second : nullptr;
  }

  void touch(Entry &entry, const MinimapPageKey &) noexcept {
    lru_order_.splice(lru_order_.begin(), lru_order_, entry.lru_it);
  }

  Entry &emplaceFront(const MinimapPageKey &key) {
    std::list<MinimapPageKey> node;
    node.push_front(key);
    auto [it, inserted] = entries_.try_emplace(key);
    if (!inserted) {
      touch(it->second, key);
      return it->second;
    }
    lru_order_.splice(lru_order_.begin(), node);
    it->second.lru_it = lru_order_.begin();
    return it->second;
  }

  void erase(const MinimapPageKey &key) {
    auto it = entries_.find(key);
    if (it == entries_.end()) {
      return;
    }
    if (device_ != nullptr && device_->isValid()) {
      device_->deferReleaseTexture(it->second.texture.releaseHandle());
    }
    lru_order_.erase(it->second.lru_it);
    entries_.erase(it);
  }

  void evictIfNeeded() {
    while (entries_.size() > MaxPages && !lru_order_.empty()) {
      const MinimapPageKey oldest = lru_order_.back();
      lru_order_.pop_back();
      if (auto it = entries_.find(oldest); it != entries_.end()) {
        if (device_ != nullptr && device_->isValid()) {
          device_->deferReleaseTexture(it->second.texture.releaseHandle());
        }
        entries_.erase(it);
      }
    }
  }

  void evictMap(uint64_t map_key) {
    for (auto it = entries_.begin(); it != entries_.end();) {
      if (it->first.map_key == map_key) {
        if (device_ != nullptr && device_->isValid()) {
          device_->deferReleaseTexture(it->second.texture.releaseHandle());
        }
        lru_order_.erase(it->second.lru_it);
        it = entries_.erase(it);
      } else {
        ++it;
      }
    }
  }

  void clear() {
    if (device_ != nullptr && device_->isValid()) {
      for (auto &[key, entry] : entries_) {
        device_->deferReleaseTexture(entry.texture.releaseHandle());
      }
    }
    entries_.clear();
    lru_order_.clear();
    device_ = nullptr;
  }

private:
  GpuDevice *device_ = nullptr;
  std::unordered_map<MinimapPageKey, Entry, MinimapPageKeyHash> entries_;
  std::list<MinimapPageKey> lru_order_;
};

} // namespace MapEditor::Rendering
