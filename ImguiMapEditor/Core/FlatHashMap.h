#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace MapEditor::Core {

struct SplitMix64Hash {
  size_t operator()(uint64_t x) const noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return static_cast<size_t>(x ^ (x >> 31));
  }
  size_t operator()(uint32_t x) const noexcept {
    return (*this)(static_cast<uint64_t>(x));
  }
};

/**
 * High-performance open-addressing flat hash map using linear probing with
 * backward-shift deletion (zero tombstones, single contiguous allocation).
 * Designed for integer keys (uint32_t / uint64_t) in hot lookup/cache paths.
 */
template <typename Key, typename Value, typename Hash = SplitMix64Hash>
class FlatHashMap {
public:
  struct Slot {
    Key key{};
    Value value{};
    bool occupied = false;
  };

  FlatHashMap() = default;
  explicit FlatHashMap(size_t initial_capacity) { reserve(initial_capacity); }

  size_t size() const noexcept { return size_; }
  bool empty() const noexcept { return size_ == 0; }
  size_t capacity() const noexcept { return slots_.size(); }

  void clear() {
    for (auto &s : slots_) {
      if (s.occupied) {
        s.value = Value{};
        s.occupied = false;
      }
    }
    size_ = 0;
  }

  void resetAndRelease() {
    slots_.clear();
    slots_.shrink_to_fit();
    mask_ = 0;
    size_ = 0;
  }

  void reserve(size_t expected_elements) {
    if (expected_elements == 0)
      return;
    // Keep load factor <= 0.70
    const size_t needed = (expected_elements * 10u) / 7u + 1u;
    size_t cap = std::bit_ceil(std::max<size_t>(16u, needed));
    if (cap > slots_.size()) {
      rehash(cap);
    }
  }

  Value *find(const Key &key) noexcept {
    if (size_ == 0)
      return nullptr;
    size_t idx = hash_(key) & mask_;
    while (true) {
      Slot &s = slots_[idx];
      if (!s.occupied)
        return nullptr;
      if (s.key == key)
        return &s.value;
      idx = (idx + 1u) & mask_;
    }
  }

  const Value *find(const Key &key) const noexcept {
    if (size_ == 0)
      return nullptr;
    size_t idx = hash_(key) & mask_;
    while (true) {
      const Slot &s = slots_[idx];
      if (!s.occupied)
        return nullptr;
      if (s.key == key)
        return &s.value;
      idx = (idx + 1u) & mask_;
    }
  }

  bool contains(const Key &key) const noexcept { return find(key) != nullptr; }

  [[nodiscard]] std::optional<Key> firstKey() const noexcept {
    if (size_ == 0) {
      return std::nullopt;
    }
    for (const auto &s : slots_) {
      if (s.occupied) {
        return s.key;
      }
    }
    return std::nullopt;
  }

  template <typename... Args>
  std::pair<Value *, bool> tryEmplace(const Key &key, Args &&...args) {
    ensureCapacityForInsert();
    size_t idx = hash_(key) & mask_;
    while (true) {
      Slot &s = slots_[idx];
      if (!s.occupied) {
        s.key = key;
        s.value = Value(std::forward<Args>(args)...);
        s.occupied = true;
        ++size_;
        return {&s.value, true};
      }
      if (s.key == key) {
        return {&s.value, false};
      }
      idx = (idx + 1u) & mask_;
    }
  }

  Value &operator[](const Key &key) {
    return *tryEmplace(key).first;
  }

  bool erase(const Key &key) {
    if (size_ == 0)
      return false;
    size_t idx = hash_(key) & mask_;
    while (true) {
      Slot &s = slots_[idx];
      if (!s.occupied)
        return false;
      if (s.key == key) {
        eraseAt(idx);
        return true;
      }
      idx = (idx + 1u) & mask_;
    }
  }

  template <typename Func> void forEach(Func &&fn) const {
    if (size_ == 0)
      return;
    for (const auto &s : slots_) {
      if (s.occupied) {
        fn(s.key, s.value);
      }
    }
  }

  template <typename Func> void forEachMutable(Func &&fn) {
    if (size_ == 0)
      return;
    for (auto &s : slots_) {
      if (s.occupied) {
        fn(s.key, s.value);
      }
    }
  }

private:
  void ensureCapacityForInsert() {
    if (slots_.empty()) {
      rehash(16u);
    } else if ((size_ + 1u) * 10u > slots_.size() * 7u) {
      rehash(slots_.size() * 2u);
    }
  }

  void rehash(size_t new_cap) {
    std::vector<Slot> old_slots = std::move(slots_);
    slots_ = std::vector<Slot>(new_cap);
    mask_ = new_cap - 1u;
    size_ = 0;

    for (auto &s : old_slots) {
      if (!s.occupied)
        continue;
      size_t idx = hash_(s.key) & mask_;
      while (slots_[idx].occupied) {
        idx = (idx + 1u) & mask_;
      }
      slots_[idx].key = std::move(s.key);
      slots_[idx].value = std::move(s.value);
      slots_[idx].occupied = true;
      ++size_;
    }
  }

  void eraseAt(size_t hole) {
    --size_;
    size_t curr = (hole + 1u) & mask_;
    while (slots_[curr].occupied) {
      const size_t ideal = hash_(slots_[curr].key) & mask_;
      const size_t dist_curr = (curr - ideal) & mask_;
      const size_t dist_hole = (hole - ideal) & mask_;
      if (dist_hole < dist_curr) {
        slots_[hole].key = std::move(slots_[curr].key);
        slots_[hole].value = std::move(slots_[curr].value);
        hole = curr;
      }
      curr = (curr + 1u) & mask_;
    }
    slots_[hole].value = Value{};
    slots_[hole].occupied = false;
  }

  std::vector<Slot> slots_;
  size_t mask_ = 0;
  size_t size_ = 0;
  Hash hash_{};
};

/**
 * High-performance open-addressing flat hash set for integer keys.
 */
template <typename Key, typename Hash = SplitMix64Hash>
class FlatHashSet {
public:
  FlatHashSet() = default;
  explicit FlatHashSet(size_t initial_capacity) { reserve(initial_capacity); }

  size_t size() const noexcept { return size_; }
  bool empty() const noexcept { return size_ == 0; }

  void clear() {
    for (auto &s : slots_) {
      s.occupied = false;
    }
    size_ = 0;
  }

  void reserve(size_t expected) {
    if (expected == 0)
      return;
    const size_t needed = (expected * 10u) / 7u + 1u;
    const size_t cap = std::bit_ceil(std::max<size_t>(16u, needed));
    if (cap > slots_.size()) {
      rehash(cap);
    }
  }

  bool contains(const Key &key) const noexcept {
    if (size_ == 0)
      return false;
    size_t idx = hash_(key) & mask_;
    while (true) {
      const Slot &s = slots_[idx];
      if (!s.occupied)
        return false;
      if (s.key == key)
        return true;
      idx = (idx + 1u) & mask_;
    }
  }

  bool insert(const Key &key) {
    if (slots_.empty()) {
      rehash(16u);
    } else if ((size_ + 1u) * 10u > slots_.size() * 7u) {
      rehash(slots_.size() * 2u);
    }
    size_t idx = hash_(key) & mask_;
    while (true) {
      Slot &s = slots_[idx];
      if (!s.occupied) {
        s.key = key;
        s.occupied = true;
        ++size_;
        return true;
      }
      if (s.key == key)
        return false;
      idx = (idx + 1u) & mask_;
    }
  }

  bool erase(const Key &key) {
    if (size_ == 0)
      return false;
    size_t idx = hash_(key) & mask_;
    while (true) {
      if (!slots_[idx].occupied)
        return false;
      if (slots_[idx].key == key) {
        --size_;
        size_t hole = idx;
        size_t curr = (hole + 1u) & mask_;
        while (slots_[curr].occupied) {
          const size_t ideal = hash_(slots_[curr].key) & mask_;
          const size_t dist_curr = (curr - ideal) & mask_;
          const size_t dist_hole = (hole - ideal) & mask_;
          if (dist_hole < dist_curr) {
            slots_[hole].key = slots_[curr].key;
            hole = curr;
          }
          curr = (curr + 1u) & mask_;
        }
        slots_[hole].occupied = false;
        return true;
      }
      idx = (idx + 1u) & mask_;
    }
  }

private:
  struct Slot {
    Key key{};
    bool occupied = false;
  };

  void rehash(size_t new_cap) {
    std::vector<Slot> old_slots = std::move(slots_);
    slots_ = std::vector<Slot>(new_cap);
    mask_ = new_cap - 1u;
    size_ = 0;
    for (const auto &s : old_slots) {
      if (!s.occupied)
        continue;
      size_t idx = hash_(s.key) & mask_;
      while (slots_[idx].occupied) {
        idx = (idx + 1u) & mask_;
      }
      slots_[idx].key = s.key;
      slots_[idx].occupied = true;
      ++size_;
    }
  }

  std::vector<Slot> slots_;
  size_t mask_ = 0;
  size_t size_ = 0;
  Hash hash_{};
};

} // namespace MapEditor::Core
