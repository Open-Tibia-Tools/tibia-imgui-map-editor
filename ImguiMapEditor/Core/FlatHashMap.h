#pragma once

#include <algorithm>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace MapEditor::Core {

[[nodiscard]] inline constexpr uint64_t splitMix64(uint64_t x) noexcept {
  x += 0x9e3779b97f4a7c15ULL;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

struct SplitMix64Hash {
  template <std::integral T>
  [[nodiscard]] size_t operator()(T x) const noexcept {
    return static_cast<size_t>(splitMix64(static_cast<uint64_t>(x)));
  }
};

namespace detail {

[[nodiscard]] inline constexpr size_t computeTableCapacity(
    size_t expected_elements) noexcept {
  const size_t needed = (expected_elements * 10u) / 7u + 1u;
  return std::bit_ceil(std::max<size_t>(16u, needed));
}

template <typename Slot, typename Key, typename Hash>
[[nodiscard]] std::optional<size_t>
findOccupiedSlot(const std::vector<Slot> &slots, size_t size, size_t mask,
                 const Hash &hash, const Key &key) noexcept {
  if (size == 0) {
    return std::nullopt;
  }
  size_t idx = hash(key) & mask;
  while (true) {
    const Slot &s = slots[idx];
    if (!s.occupied) {
      return std::nullopt;
    }
    if (s.key == key) {
      return idx;
    }
    idx = (idx + 1u) & mask;
  }
}

template <typename Slot, typename Hash, typename MoveIntoEmptyFn,
          typename ClearSlotFn>
void backwardShiftErase(std::vector<Slot> &slots, size_t mask, const Hash &hash,
                        size_t hole, MoveIntoEmptyFn &&moveIntoEmpty,
                        ClearSlotFn &&clearSlot) {
  clearSlot(slots[hole]);
  size_t curr = (hole + 1u) & mask;
  while (slots[curr].occupied) {
    const size_t ideal = hash(slots[curr].key) & mask;
    const size_t dist_curr = (curr - ideal) & mask;
    const size_t dist_hole = (hole - ideal) & mask;
    if (dist_hole < dist_curr) {
      moveIntoEmpty(slots[hole], slots[curr]);
      clearSlot(slots[curr]);
      hole = curr;
    }
    curr = (curr + 1u) & mask;
  }
}

} // namespace detail

/**
 * High-performance open-addressing flat hash map using linear probing with
 * backward-shift deletion (zero tombstones, single contiguous allocation,
 * proper in-place construction/destruction for arbitrary Value types).
 */
template <typename Key, typename Value, typename Hash = SplitMix64Hash>
class FlatHashMap {
public:
  struct Slot {
    Key key{};
    union {
      Value value;
    };
    bool occupied = false;

    Slot() noexcept {}
    ~Slot() { destroyValue(); }

    Slot(const Slot &other)
      requires(std::is_default_constructible_v<Key> &&
               std::is_copy_assignable_v<Key> &&
               std::is_copy_constructible_v<Value>)
        : occupied(false) {
      if (other.occupied) {
        key = other.key;
        emplaceValue(other.value);
      }
    }

    Slot &operator=(const Slot &other)
      requires(std::is_copy_assignable_v<Key> &&
               std::is_copy_constructible_v<Value>)
    {
      if (this != &other) {
        destroyValue();
        if (other.occupied) {
          key = other.key;
          emplaceValue(other.value);
        }
      }
      return *this;
    }

    Slot(Slot &&other) noexcept(std::is_nothrow_default_constructible_v<Key> &&
                                std::is_nothrow_move_assignable_v<Key> &&
                                std::is_nothrow_move_constructible_v<Value>)
        : occupied(false) {
      if (other.occupied) {
        key = std::move(other.key);
        emplaceValue(std::move(other.value));
      }
    }

    Slot &operator=(Slot &&other) noexcept(
        std::is_nothrow_move_assignable_v<Key> &&
        std::is_nothrow_move_constructible_v<Value>) {
      if (this != &other) {
        destroyValue();
        if (other.occupied) {
          key = std::move(other.key);
          emplaceValue(std::move(other.value));
        }
      }
      return *this;
    }

    template <typename... Args> void emplaceValue(Args &&...args) {
      std::construct_at(&value, std::forward<Args>(args)...);
      occupied = true;
    }

    void destroyValue() noexcept {
      if (occupied) {
        std::destroy_at(&value);
        occupied = false;
      }
    }
  };

  FlatHashMap() = default;
  explicit FlatHashMap(size_t initial_capacity) { reserve(initial_capacity); }
  FlatHashMap(const FlatHashMap &) = default;
  FlatHashMap &operator=(const FlatHashMap &) = default;

  FlatHashMap(FlatHashMap &&other) noexcept(
      std::is_nothrow_move_constructible_v<Hash>)
      : slots_(std::move(other.slots_)), mask_(other.mask_), size_(other.size_),
        hash_(std::move(other.hash_)) {
    other.slots_.clear();
    other.mask_ = 0;
    other.size_ = 0;
  }

  FlatHashMap &operator=(FlatHashMap &&other) noexcept(
      std::is_nothrow_move_assignable_v<Hash>) {
    if (this != &other) {
      slots_ = std::move(other.slots_);
      mask_ = other.mask_;
      size_ = other.size_;
      hash_ = std::move(other.hash_);
      other.slots_.clear();
      other.mask_ = 0;
      other.size_ = 0;
    }
    return *this;
  }

  [[nodiscard]] size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] size_t capacity() const noexcept { return slots_.size(); }

  void clear() noexcept {
    for (auto &s : slots_) {
      s.destroyValue();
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
    if (expected_elements == 0) {
      return;
    }
    const size_t cap = detail::computeTableCapacity(expected_elements);
    if (cap > slots_.size()) {
      rehash(cap);
    }
  }

  [[nodiscard]] Value *find(const Key &key) noexcept {
    const auto idx =
        detail::findOccupiedSlot(slots_, size_, mask_, hash_, key);
    return idx ? &slots_[*idx].value : nullptr;
  }

  [[nodiscard]] const Value *find(const Key &key) const noexcept {
    const auto idx =
        detail::findOccupiedSlot(slots_, size_, mask_, hash_, key);
    return idx ? &slots_[*idx].value : nullptr;
  }

  [[nodiscard]] bool contains(const Key &key) const noexcept {
    return find(key) != nullptr;
  }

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
        s.emplaceValue(std::forward<Args>(args)...);
        ++size_;
        return {&s.value, true};
      }
      if (s.key == key) {
        return {&s.value, false};
      }
      idx = (idx + 1u) & mask_;
    }
  }

  Value &operator[](const Key &key) { return *tryEmplace(key).first; }

  bool erase(const Key &key) {
    const auto idx =
        detail::findOccupiedSlot(slots_, size_, mask_, hash_, key);
    if (!idx) {
      return false;
    }
    --size_;
    detail::backwardShiftErase(
        slots_, mask_, hash_, *idx,
        [](Slot &dst, Slot &src) {
          dst.key = std::move(src.key);
          dst.emplaceValue(std::move(src.value));
        },
        [](Slot &s) noexcept { s.destroyValue(); });
    return true;
  }

  template <typename Func> void forEach(Func &&fn) const {
    if (size_ == 0) {
      return;
    }
    for (const auto &s : slots_) {
      if (s.occupied) {
        fn(s.key, s.value);
      }
    }
  }

  template <typename Func> void forEachMutable(Func &&fn) {
    if (size_ == 0) {
      return;
    }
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
      if (!s.occupied) {
        continue;
      }
      size_t idx = hash_(s.key) & mask_;
      while (slots_[idx].occupied) {
        idx = (idx + 1u) & mask_;
      }
      slots_[idx].key = std::move(s.key);
      slots_[idx].emplaceValue(std::move(s.value));
      ++size_;
    }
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
  FlatHashSet(const FlatHashSet &) = default;
  FlatHashSet &operator=(const FlatHashSet &) = default;

  FlatHashSet(FlatHashSet &&other) noexcept(
      std::is_nothrow_move_constructible_v<Hash>)
      : slots_(std::move(other.slots_)), mask_(other.mask_), size_(other.size_),
        hash_(std::move(other.hash_)) {
    other.slots_.clear();
    other.mask_ = 0;
    other.size_ = 0;
  }

  FlatHashSet &operator=(FlatHashSet &&other) noexcept(
      std::is_nothrow_move_assignable_v<Hash>) {
    if (this != &other) {
      slots_ = std::move(other.slots_);
      mask_ = other.mask_;
      size_ = other.size_;
      hash_ = std::move(other.hash_);
      other.slots_.clear();
      other.mask_ = 0;
      other.size_ = 0;
    }
    return *this;
  }

  [[nodiscard]] size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

  void clear() noexcept {
    for (auto &s : slots_) {
      s.occupied = false;
    }
    size_ = 0;
  }

  void reserve(size_t expected) {
    if (expected == 0) {
      return;
    }
    const size_t cap = detail::computeTableCapacity(expected);
    if (cap > slots_.size()) {
      rehash(cap);
    }
  }

  [[nodiscard]] bool contains(const Key &key) const noexcept {
    return detail::findOccupiedSlot(slots_, size_, mask_, hash_, key)
        .has_value();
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
      if (s.key == key) {
        return false;
      }
      idx = (idx + 1u) & mask_;
    }
  }

  bool erase(const Key &key) {
    const auto idx =
        detail::findOccupiedSlot(slots_, size_, mask_, hash_, key);
    if (!idx) {
      return false;
    }
    --size_;
    detail::backwardShiftErase(
        slots_, mask_, hash_, *idx,
        [](Slot &dst, Slot &src) {
          dst.key = std::move(src.key);
          dst.occupied = true;
        },
        [](Slot &s) noexcept { s.occupied = false; });
    return true;
  }

  template <typename Func> void forEach(Func &&fn) const {
    if (size_ == 0) {
      return;
    }
    for (const auto &s : slots_) {
      if (s.occupied) {
        fn(s.key);
      }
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
      if (!s.occupied) {
        continue;
      }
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
