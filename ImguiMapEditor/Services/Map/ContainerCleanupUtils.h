#pragma once

#include "Domain/Item.h"
#include <cstddef>
#include <memory>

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

  size_t nested_removed = 0u;
  const size_t direct_removed = container.eraseContainerItemsIf(
      [&](const std::unique_ptr<Domain::Item> &slot) {
        if (!slot || should_remove(*slot)) {
          return true;
        }
        if (slot->isContainer()) {
          nested_removed +=
              pruneContainerChildren(*slot, should_remove, depth + 1u);
        }
        return false;
      });
  return direct_removed + nested_removed;
}

} // namespace MapEditor::Services
