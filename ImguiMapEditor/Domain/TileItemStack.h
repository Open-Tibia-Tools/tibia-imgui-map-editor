#pragma once

#include "Item.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace MapEditor {
namespace Domain {

struct StackRepositionResult {
  size_t index = 0;
  bool moved = false;
};

/**
 * Ordered container of stacked non-ground items on a tile.
 * Enforces RME stack-ordering parity:
 *   [AlwaysOnBottom (order ascending, FIFO) | Common (order 0) | OnTop (order 3)]
 */
class TileItemStack {
public:
  TileItemStack() = default;
  ~TileItemStack() = default;

  TileItemStack(TileItemStack &&) noexcept = default;
  TileItemStack &operator=(TileItemStack &&) noexcept = default;
  TileItemStack(const TileItemStack &) = delete;
  TileItemStack &operator=(const TileItemStack &) = delete;

  [[nodiscard]] const std::vector<std::unique_ptr<Item>> &
  items() const noexcept {
    return items_;
  }
  [[nodiscard]] size_t size() const noexcept { return items_.size(); }
  [[nodiscard]] bool empty() const noexcept { return items_.empty(); }

  [[nodiscard]] const Item *get(size_t index) const noexcept;
  [[nodiscard]] Item *get(size_t index) noexcept;

  /**
   * Insert a non-ground item maintaining [Order1 | Order2 | Common | OnTop]
   * with FIFO ordering within equal `alwaysOnTopOrder` buckets.
   */
  void addStacked(std::unique_ptr<Item> item);

  /**
   * Insert a border item: `isOnTop()` borders prepend to the start of the
   * `OnTop` bucket; `isOnBottom()` borders prepend to the start of their
   * `alwaysOnTopOrder` bucket; other borders insert after the `isOnBottom()`
   * prefix.
   */
  void addBorder(std::unique_ptr<Item> item);

  /**
   * Re-position a stacked item in-place if its `itemStackBucket()` changed.
   * Preserves `instance_id` and reports the resulting index and whether it
   * moved.
   */
  [[nodiscard]] StackRepositionResult repositionIfTierChanged(size_t index);

  /**
   * Insert `item` immediately after `anchor_index` only when doing so preserves
   * the contiguous `isOnBottom()` prefix and `itemStackBucket()` ordering;
   * otherwise delegates to `addStacked()`.
   */
  void insertAfterMaintainingTier(size_t anchor_index,
                                  std::unique_ptr<Item> item);

  void insert(size_t index, std::unique_ptr<Item> item);
  void pushBackDirect(std::unique_ptr<Item> item);
  std::unique_ptr<Item> remove(size_t index);
  void clear() noexcept { items_.clear(); }

  template <typename Predicate> size_t removeIf(Predicate &&predicate) {
    size_t removed = 0;
    auto it = items_.begin();
    while (it != items_.end()) {
      if (predicate(it->get())) {
        it = items_.erase(it);
        ++removed;
      } else {
        ++it;
      }
    }
    return removed;
  }

  template <typename Fn> void forEachMutable(Fn &&fn) {
    for (auto &item : items_) {
      if (item) {
        fn(*item);
      }
    }
  }

  [[nodiscard]] bool hasBlockingItem() const noexcept;
  [[nodiscard]] uint16_t
  countPodiumOutfits(uint16_t initial_count = 0) const noexcept;

  [[nodiscard]] TileItemStack clone() const;
  [[nodiscard]] bool hasSameState(const TileItemStack &other) const;

private:
  std::vector<std::unique_ptr<Item>> items_;
};

} // namespace Domain
} // namespace MapEditor
