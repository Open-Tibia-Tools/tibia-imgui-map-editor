#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <unordered_map>
#include <vector>

namespace MapEditor::Services {

struct SpriteFrame {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;

  [[nodiscard]] bool empty() const noexcept {
    return width <= 0 || height <= 0 || rgba.empty();
  }
  [[nodiscard]] size_t byteSize() const noexcept { return rgba.size(); }
};

class SpriteFrameCache {
public:
  static constexpr size_t kDefaultByteBudget = 64u * 1024u * 1024u;

  explicit SpriteFrameCache(size_t byte_budget = kDefaultByteBudget)
      : byte_budget_(byte_budget) {}

  void ensureGeneration(uint64_t generation);
  void clear();

  [[nodiscard]] const SpriteFrame *find(uint64_t key);
  const SpriteFrame &insert(uint64_t key, SpriteFrame frame);

  [[nodiscard]] size_t size() const noexcept { return entries_.size(); }
  [[nodiscard]] size_t bytesUsed() const noexcept { return bytes_used_; }
  [[nodiscard]] uint64_t generation() const noexcept { return generation_; }

private:
  void evictIfNeeded();

  struct Entry {
    uint64_t key = 0;
    SpriteFrame frame;
    std::list<uint64_t>::iterator lru_it;
  };

  size_t byte_budget_ = kDefaultByteBudget;
  size_t bytes_used_ = 0;
  uint64_t generation_ = 0;
  std::list<uint64_t> lru_order_;
  std::unordered_map<uint64_t, Entry> entries_;
};

} // namespace MapEditor::Services
