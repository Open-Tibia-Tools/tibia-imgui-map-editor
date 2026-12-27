#pragma once

#include "Domain/Item.h"
#include <cstddef>
#include <utility>

namespace MapEditor::Services {

inline constexpr size_t kMaxContainerDepth = 256u;

/**
 * Recursively prunes null entries and children matching `should_remove` from
 * `container` using O(N) in-place read-write compaction per container level,
 * preserving the relative order of surviving children.
 */
template <typename Predicate>
[[nodiscard]] size_t pruneContainerChildren(Domain::Item &container,
                                            const Predicate &should_remove,
                                            size_t depth = 0u) {
  if (depth >= kMaxContainerDepth || !container.isContainer()) {
    return 0u;
  }

  auto &children = container.mutableContainerItems();
  size_t write_idx = 0u;
  size_t removed = 0u;

  for (size_t read_idx = 0u; read_idx < children.size(); ++read_idx) {
    auto &slot = children[read_idx];
    if (!slot || should_remove(*slot)) {
      ++removed;
      continue;
    }
    if (slot->isContainer()) {
      removed += pruneContainerChildren(*slot, should_remove, depth + 1u);
    }
    if (write_idx != read_idx) {
      children[write_idx] = std::move(slot);
    }
    ++write_idx;
  }

  if (write_idx < children.size()) {
    children.erase(children.begin() + static_cast<ptrdiff_t>(write_idx),
                   children.end());
  }
  return removed;
}

} // namespace MapEditor::Services
