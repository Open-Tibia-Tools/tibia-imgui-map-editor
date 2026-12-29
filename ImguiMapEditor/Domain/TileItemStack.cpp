#include "TileItemStack.h"
#include "ItemType.h"
#include <cstddef>
#include <limits>
#include <utility>

namespace MapEditor {
namespace Domain {

static_assert(sizeof(TileItemStack) ==
                  sizeof(std::vector<std::unique_ptr<Item>>),
              "TileItemStack must be a zero-overhead wrapper around items_");

const Item *TileItemStack::get(size_t index) const noexcept {
  return (index < items_.size()) ? items_[index].get() : nullptr;
}

Item *TileItemStack::get(size_t index) noexcept {
  return (index < items_.size()) ? items_[index].get() : nullptr;
}

void TileItemStack::addStacked(std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }

  const ItemType *type = item->getType();
  if (type && type->isOnTop()) {
    // Order 3 (OnTop) always sits at the tail after Common items.
    items_.push_back(std::move(item));
  } else if (type && type->isOnBottom()) {
    // Orders 1..2 (AlwaysOnBottom): FIFO within equal order.
    auto it = items_.begin();
    while (it != items_.end()) {
      const ItemType *it_type = (*it) ? (*it)->getType() : nullptr;
      if (!it_type || !it_type->isOnBottom()) {
        break;
      }
      if (type->alwaysOnTopOrder() < it_type->alwaysOnTopOrder()) {
        break;
      }
      ++it;
    }
    items_.insert(it, std::move(item));
  } else {
    // Common (order 0): insert after AlwaysOnBottom and before first OnTop
    // so TileItemStack preserves strict [Order1 | Order2 | Common | OnTop].
    auto it = items_.begin();
    while (it != items_.end()) {
      const ItemType *it_type = (*it) ? (*it)->getType() : nullptr;
      if (it_type && it_type->isOnTop()) {
        break;
      }
      ++it;
    }
    items_.insert(it, std::move(item));
  }
}

void TileItemStack::addBorder(std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }

  const ItemType *type = item->getType();
  if (type && type->isOnTop()) {
    auto it = items_.begin();
    while (it != items_.end()) {
      const ItemType *it_type = (*it) ? (*it)->getType() : nullptr;
      if (it_type && it_type->isOnTop()) {
        break;
      }
      ++it;
    }
    items_.insert(it, std::move(item));
    return;
  }

  const bool on_bottom = type && type->isOnBottom();
  const int8_t order = on_bottom ? type->alwaysOnTopOrder() : 0;
  auto it = items_.begin();
  while (it != items_.end()) {
    const ItemType *it_type = (*it) ? (*it)->getType() : nullptr;
    if (!it_type || it_type->isOnTop() || !it_type->isOnBottom()) {
      break;
    }
    if (on_bottom && it_type->alwaysOnTopOrder() >= order) {
      break;
    }
    ++it;
  }
  items_.insert(it, std::move(item));
}

StackRepositionResult TileItemStack::repositionIfTierChanged(size_t index) {
  if (index >= items_.size() || !items_[index]) {
    return StackRepositionResult{.index = index, .moved = false};
  }
  const int bucket = itemStackBucket(items_[index]->getType());
  const bool left_ok =
      (index == 0u) ||
      (itemStackBucket(items_[index - 1u]->getType()) <= bucket);
  const bool right_ok =
      (index + 1u >= items_.size()) ||
      (bucket <= itemStackBucket(items_[index + 1u]->getType()));
  if (left_ok && right_ok) {
    return StackRepositionResult{.index = index, .moved = false};
  }

  std::unique_ptr<Item> moving = std::move(items_[index]);
  items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(index));
  auto it = items_.begin();
  while (it != items_.end() && itemStackBucket((*it)->getType()) <= bucket) {
    ++it;
  }
  const size_t new_index = static_cast<size_t>(it - items_.begin());
  items_.insert(it, std::move(moving));
  return StackRepositionResult{.index = new_index, .moved = true};
}

void TileItemStack::insertAfterMaintainingTier(size_t anchor_index,
                                               std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }
  if (anchor_index < items_.size() && items_[anchor_index]) {
    const ItemType *anchor_type = items_[anchor_index]->getType();
    const ItemType *item_type = item->getType();
    if (itemStackBucket(anchor_type) == itemStackBucket(item_type) &&
        (!item_type || !item_type->isOnBottom() ||
         (anchor_type && anchor_type->isOnBottom() &&
          item_type->alwaysOnTopOrder() == anchor_type->alwaysOnTopOrder()))) {
      insert(anchor_index + 1u, std::move(item));
      return;
    }
  }
  addStacked(std::move(item));
}

void TileItemStack::insert(size_t index, std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }
  if (index >= items_.size()) {
    items_.push_back(std::move(item));
  } else {
    items_.insert(items_.begin() + static_cast<std::ptrdiff_t>(index),
                  std::move(item));
  }
}

void TileItemStack::pushBackDirect(std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }
  items_.push_back(std::move(item));
}

std::unique_ptr<Item> TileItemStack::remove(size_t index) {
  if (index >= items_.size()) {
    return nullptr;
  }
  auto item = std::move(items_[index]);
  items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(index));
  return item;
}

bool TileItemStack::hasBlockingItem() const noexcept {
  for (const auto &item : items_) {
    if (item) {
      if (const ItemType *type = item->getType(); type && type->isBlocking()) {
        return true;
      }
    }
  }
  return false;
}

uint16_t
TileItemStack::countPodiumOutfits(uint16_t initial_count) const noexcept {
  uint16_t count = initial_count;
  for (const auto &item : items_) {
    if (item && item->hasPodiumOutfit() &&
        count < std::numeric_limits<uint16_t>::max()) {
      ++count;
    }
  }
  return count;
}

TileItemStack TileItemStack::clone() const {
  TileItemStack copy;
  if (!items_.empty()) {
    copy.items_.reserve(items_.size());
    for (const auto &item : items_) {
      if (item) {
        copy.items_.push_back(item->clone());
      }
    }
  }
  return copy;
}

bool TileItemStack::hasSameState(const TileItemStack &other) const {
  if (items_.size() != other.items_.size()) {
    return false;
  }
  for (size_t i = 0; i < items_.size(); ++i) {
    const Item *a = items_[i].get();
    const Item *b = other.items_[i].get();
    if (!a && !b) {
      continue;
    }
    if (!a || !a->hasSameState(b)) {
      return false;
    }
  }
  return true;
}

} // namespace Domain
} // namespace MapEditor
