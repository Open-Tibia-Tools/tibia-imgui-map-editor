#include "SpriteFrameCache.h"

namespace MapEditor::Services {

void SpriteFrameCache::ensureGeneration(uint64_t generation) {
  if (generation_ != generation) {
    clear();
    generation_ = generation;
  }
}

void SpriteFrameCache::clear() {
  entries_.clear();
  lru_order_.clear();
  bytes_used_ = 0;
}

const SpriteFrame *SpriteFrameCache::find(uint64_t key) {
  auto it = entries_.find(key);
  if (it == entries_.end()) {
    return nullptr;
  }
  lru_order_.splice(lru_order_.begin(), lru_order_, it->second.lru_it);
  return &it->second.frame;
}

const SpriteFrame &SpriteFrameCache::insert(uint64_t key, SpriteFrame frame) {
  if (auto it = entries_.find(key); it != entries_.end()) {
    bytes_used_ -= it->second.frame.byteSize();
    it->second.frame = std::move(frame);
    bytes_used_ += it->second.frame.byteSize();
    lru_order_.splice(lru_order_.begin(), lru_order_, it->second.lru_it);
    evictIfNeeded();
    return it->second.frame;
  }

  const size_t new_bytes = frame.byteSize();
  lru_order_.push_front(key);
  auto [it, inserted] = entries_.emplace(
      key, Entry{key, std::move(frame), lru_order_.begin()});
  (void)inserted;
  bytes_used_ += new_bytes;
  evictIfNeeded();
  return it->second.frame;
}

void SpriteFrameCache::evictIfNeeded() {
  while (bytes_used_ > byte_budget_ && !lru_order_.empty()) {
    const uint64_t oldest_key = lru_order_.back();
    lru_order_.pop_back();
    if (auto it = entries_.find(oldest_key); it != entries_.end()) {
      bytes_used_ -= it->second.frame.byteSize();
      entries_.erase(it);
    }
  }
}

} // namespace MapEditor::Services
