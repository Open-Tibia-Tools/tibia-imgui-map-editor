#pragma once

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/Tile.h"
#include "Services/Replace/ReplacePlanService.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::Services::Replace::Detail {

constexpr uint16_t kMaxContainerTraversalDepth = 128u;

[[nodiscard]] inline int itemStackTierRank(const Domain::ItemType *type) noexcept {
  const auto tier = Domain::getItemStackTier(type);
  if (tier.onBottom && !tier.onTop) {
    return static_cast<int>(tier.order);
  }
  if (tier.onTop) {
    return 1000;
  }
  return 500;
}

[[nodiscard]] inline Domain::Item *
findItemByInstanceRecursive(Domain::Item &root, uint64_t instance_id,
                            uint16_t depth = 0u) noexcept {
  if (depth >= kMaxContainerTraversalDepth) {
    return nullptr;
  }
  if (root.getInstanceId() == instance_id) {
    return &root;
  }
  if (!root.isContainer()) {
    return nullptr;
  }
  for (auto &child : root.getContainerItems()) {
    if (!child) {
      continue;
    }
    if (Domain::Item *found = findItemByInstanceRecursive(
            *child, instance_id, static_cast<uint16_t>(depth + 1u))) {
      return found;
    }
  }
  return nullptr;
}

[[nodiscard]] inline Domain::Item *
walkContainerPath(Domain::Item *root,
                  const std::vector<uint32_t> &path) noexcept {
  Domain::Item *curr = root;
  for (const uint32_t idx : path) {
    if (curr == nullptr || !curr->isContainer()) {
      return nullptr;
    }
    const auto &children = curr->getContainerItems();
    if (idx >= children.size() || !children[idx]) {
      return nullptr;
    }
    curr = children[idx].get();
  }
  return curr;
}

[[nodiscard]] inline Domain::Item *
locateTargetItem(Domain::Tile &tile,
                 const Domain::Replace::PlannedItemTarget &loc) noexcept {
  const uint64_t wanted = loc.entity_instance_id;
  if (loc.kind == Domain::Replace::ItemLocationKind::Ground) {
    Domain::Item *g = tile.getGround();
    return (g != nullptr && (wanted == 0ULL || g->getInstanceId() == wanted))
               ? g
               : nullptr;
  }
  if (loc.kind == Domain::Replace::ItemLocationKind::Stack) {
    if (Domain::Item *direct = tile.getItem(loc.stack_index);
        direct != nullptr &&
        (wanted == 0ULL || direct->getInstanceId() == wanted)) {
      return direct;
    }
    if (wanted != 0ULL) {
      for (size_t i = 0; i < tile.getItemCount(); ++i) {
        if (Domain::Item *it = tile.getItem(i);
            it != nullptr && it->getInstanceId() == wanted) {
          return it;
        }
      }
    }
    return nullptr;
  }

  Domain::Item *root =
      (loc.stack_index == ReplacePlanService::kGroundContainerSentinel)
          ? tile.getGround()
          : tile.getItem(loc.stack_index);
  if (Domain::Item *direct = walkContainerPath(root, loc.container_path);
      direct != nullptr &&
      (wanted == 0ULL || direct->getInstanceId() == wanted)) {
    return direct;
  }
  if (wanted != 0ULL) {
    if (Domain::Item *g = tile.getGround()) {
      if (Domain::Item *found = findItemByInstanceRecursive(*g, wanted)) {
        return found;
      }
    }
    for (size_t i = 0; i < tile.getItemCount(); ++i) {
      if (Domain::Item *it = tile.getItem(i)) {
        if (Domain::Item *found = findItemByInstanceRecursive(*it, wanted)) {
          return found;
        }
      }
    }
  }
  return nullptr;
}

inline void stableResortTileItems(Domain::Tile &tile) {
  const size_t count = tile.getItemCount();
  if (count < 2u) {
    return;
  }
  std::vector<std::pair<std::unique_ptr<Domain::Item>, uint64_t>> extracted;
  extracted.reserve(count);
  for (size_t i = count; i > 0u; --i) {
    auto item = tile.removeItem(i - 1u);
    const uint64_t saved_id = item ? item->getInstanceId() : 0ULL;
    extracted.emplace_back(std::move(item), saved_id);
  }
  std::reverse(extracted.begin(), extracted.end());
  std::stable_sort(
      extracted.begin(), extracted.end(), [](const auto &a, const auto &b) {
        return itemStackTierRank(a.first ? a.first->getType() : nullptr) <
               itemStackTierRank(b.first ? b.first->getType() : nullptr);
      });
  for (auto &[item, saved_id] : extracted) {
    if (!item) {
      continue;
    }
    Domain::Item *raw = item.get();
    tile.addItemDirect(std::move(item));
    if (saved_id != 0ULL) {
      raw->setInstanceId(saved_id);
    }
  }
}

template <typename BeforeEraseFn>
size_t removeFromContainerTree(Domain::Item &root,
                               const std::unordered_set<uint64_t> &remove_ids,
                               std::vector<Domain::Item *> &dfs_stack,
                               BeforeEraseFn &&on_before_erase) {
  if (!root.isContainer() || remove_ids.empty()) {
    return 0u;
  }
  size_t removed = 0u;
  dfs_stack.clear();
  dfs_stack.push_back(&root);
  while (!dfs_stack.empty()) {
    Domain::Item *curr = dfs_stack.back();
    dfs_stack.pop_back();
    auto &children = curr->mutableContainerItems();
    for (size_t i = 0; i < children.size();) {
      Domain::Item *child = children[i].get();
      if (child != nullptr && child->getInstanceId() != 0ULL &&
          remove_ids.contains(child->getInstanceId())) {
        on_before_erase();
        children.erase(children.begin() + static_cast<ptrdiff_t>(i));
        ++removed;
      } else {
        if (child != nullptr && child->isContainer()) {
          dfs_stack.push_back(child);
        }
        ++i;
      }
    }
  }
  return removed;
}

template <typename Fn>
void forEachItemInSubtree(Domain::Item &root, Fn &&fn, uint16_t depth = 0u) {
  if (depth >= kMaxContainerTraversalDepth) {
    return;
  }
  fn(root);
  if (!root.isContainer()) {
    return;
  }
  for (auto &child : root.getContainerItems()) {
    if (child) {
      forEachItemInSubtree(*child, fn, static_cast<uint16_t>(depth + 1u));
    }
  }
}

template <typename Fn> void forEachTileItem(Domain::Tile &tile, Fn &&fn) {
  if (Domain::Item *ground = tile.getGround()) {
    forEachItemInSubtree(*ground, fn);
  }
  for (size_t i = 0; i < tile.getItemCount(); ++i) {
    if (Domain::Item *item = tile.getItem(i)) {
      forEachItemInSubtree(*item, fn);
    }
  }
}

/**
 * Assigns temporary disjoint entity IDs to zero-ID items targeted by planned
 * Replace/Remove ops before any Phase 1/2/3 mutations occur, then restores
 * those temporary IDs back to 0 on scope exit.
 */
class ScopedTempZeroIds {
public:
  ScopedTempZeroIds(Domain::Tile &tile,
                    const Domain::Replace::PlannedTileOps &entry)
      : tile_(tile) {
    const bool any_zero_id_op = std::any_of(
        entry.ops.begin(), entry.ops.end(),
        [](const Domain::Replace::PlannedItemOp &op) {
          return (op.kind == Domain::Replace::PlannedOpKind::Replace ||
                  op.kind == Domain::Replace::PlannedOpKind::Remove) &&
                 op.location.entity_instance_id == 0ULL;
        });
    if (!any_zero_id_op) {
      return;
    }

    std::unordered_set<uint64_t> used_ids;
    forEachTileItem(tile_, [&used_ids](const Domain::Item &item) {
      if (const uint64_t id = item.getInstanceId(); id != 0ULL) {
        used_ids.insert(id);
      }
    });
    for (const Domain::Replace::PlannedItemOp &op : entry.ops) {
      if (op.location.entity_instance_id != 0ULL) {
        used_ids.insert(op.location.entity_instance_id);
      }
    }

    // Disjoint upper-32-bit epoch avoids live ChunkedMap epochs and
    // ReplacePreviewTileMap's 0xFFFFFFFFu epoch, and prevents
    // Tile::stampItemTree from overwriting temporary IDs during migrations.
    constexpr uint64_t kTempEpochPrefix = 0xFFFFFFFEULL << 32u;
    uint64_t next_temp_id = kTempEpochPrefix | 1ULL;
    const auto allocateTempId = [&]() {
      while (next_temp_id == 0ULL || used_ids.contains(next_temp_id)) {
        ++next_temp_id;
      }
      used_ids.insert(next_temp_id);
      return next_temp_id++;
    };

    resolved_op_ids_.resize(entry.ops.size(), 0ULL);
    for (size_t i = 0; i < entry.ops.size(); ++i) {
      const Domain::Replace::PlannedItemOp &op = entry.ops[i];
      if (op.kind != Domain::Replace::PlannedOpKind::Replace &&
          op.kind != Domain::Replace::PlannedOpKind::Remove) {
        continue;
      }
      if (op.location.entity_instance_id != 0ULL) {
        resolved_op_ids_[i] = op.location.entity_instance_id;
        continue;
      }
      Domain::Item *item = locateTargetItem(tile_, op.location);
      if (item == nullptr) {
        continue;
      }
      uint64_t id = item->getInstanceId();
      if (id == 0ULL) {
        id = allocateTempId();
        item->setInstanceId(id);
        stamped_originals_.emplace_back(item, id);
        allocated_temp_ids_.insert(id);
      }
      resolved_op_ids_[i] = id;
    }
  }

  ~ScopedTempZeroIds() {
    if (allocated_temp_ids_.empty()) {
      return;
    }
    forEachTileItem(tile_, [this](Domain::Item &item) noexcept {
      if (allocated_temp_ids_.contains(item.getInstanceId())) {
        item.setInstanceId(0ULL);
      }
    });
  }

  ScopedTempZeroIds(const ScopedTempZeroIds &) = delete;
  ScopedTempZeroIds &operator=(const ScopedTempZeroIds &) = delete;

  // Must run ONLY before the first structural mutation on `tile_`.
  void suspendForHistorySnapshot() noexcept {
    for (const auto &[item, temp_id] : stamped_originals_) {
      (void)temp_id;
      item->setInstanceId(0ULL);
    }
  }

  void resumeAndDetachSnapshotRefs() noexcept {
    for (const auto &[item, temp_id] : stamped_originals_) {
      item->setInstanceId(temp_id);
    }
    stamped_originals_.clear();
  }

  [[nodiscard]] uint64_t
  effectiveId(size_t op_index,
              const Domain::Replace::PlannedItemOp &op) const noexcept {
    return resolved_op_ids_.empty() ? op.location.entity_instance_id
                                    : resolved_op_ids_[op_index];
  }

private:
  Domain::Tile &tile_;
  std::vector<uint64_t> resolved_op_ids_;
  std::vector<std::pair<Domain::Item *, uint64_t>> stamped_originals_;
  std::unordered_set<uint64_t> allocated_temp_ids_;
};

} // namespace MapEditor::Services::Replace::Detail
