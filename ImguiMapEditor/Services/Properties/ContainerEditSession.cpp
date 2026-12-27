#include "Services/Properties/ContainerEditSession.h"

#include "Domain/ChunkedMap.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/ItemFactory.h"
#include "Services/Properties/PropertyPlanner.h"
#include <algorithm>
#include <cstddef>
#include <utility>

namespace MapEditor::Services::Properties {

namespace {

[[nodiscard]] bool isStrictAncestor(const ContainerPath &prefix,
                                    const ContainerPath &path) noexcept {
  return prefix.size() < path.size() &&
         std::equal(prefix.begin(), prefix.end(), path.begin());
}

[[nodiscard]] bool
hasSameSubtreeStateAndIds(const Domain::Item *a,
                          const Domain::Item *b) noexcept {
  if (a == b) return true;
  if (!a || !b) return false;
  if (a->getInstanceId() != b->getInstanceId() || !a->hasSameState(b)) {
    return false;
  }
  const auto &ca = a->getContainerItems();
  const auto &cb = b->getContainerItems();
  if (ca.size() != cb.size()) return false;
  for (size_t i = 0u; i < ca.size(); ++i) {
    if (!hasSameSubtreeStateAndIds(ca[i].get(), cb[i].get())) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] ContainerPath makeChildPath(const ContainerPath &parent,
                                          size_t index) {
  ContainerPath out = parent;
  out.push_back(index);
  return out;
}

void adjustPathForInsert(ContainerPath &path,
                         const ContainerPath &container_path,
                         size_t insert_idx) noexcept {
  if (isStrictAncestor(container_path, path) &&
      path[container_path.size()] >= insert_idx) {
    ++path[container_path.size()];
  }
}

void adjustPathForIntraMove(ContainerPath &path,
                            const ContainerPath &container_path, size_t src_idx,
                            size_t dst_idx) noexcept {
  if (!isStrictAncestor(container_path, path)) return;
  size_t &k = path[container_path.size()];
  if (k == src_idx) {
    k = dst_idx;
  } else if (src_idx < dst_idx && k > src_idx && k <= dst_idx) {
    --k;
  } else if (dst_idx < src_idx && k >= dst_idx && k < src_idx) {
    ++k;
  }
}

void adjustPathForCrossMove(ContainerPath &path,
                            const ContainerPath &src_container, size_t src_idx,
                            const ContainerPath &old_moved_path,
                            const ContainerPath &adjusted_dst_container,
                            size_t final_dst_idx,
                            const ContainerPath &new_moved_path) {
  if (ContainerEditSession::isAncestorOrEqual(old_moved_path, path)) {
    ContainerPath remapped = new_moved_path;
    remapped.insert(remapped.end(),
                    path.begin() + static_cast<std::ptrdiff_t>(old_moved_path.size()),
                    path.end());
    path = std::move(remapped);
    return;
  }
  if (isStrictAncestor(src_container, path) && path[src_container.size()] > src_idx) {
    --path[src_container.size()];
  }
  if (isStrictAncestor(adjusted_dst_container, path) &&
      path[adjusted_dst_container.size()] >= final_dst_idx) {
    ++path[adjusted_dst_container.size()];
  }
}

void copyPreservedInstanceIdsRecursive(const Domain::Item &src,
                                       Domain::Item &dst) noexcept {
  dst.setInstanceId(src.getInstanceId());
  if (!src.isContainer()) return;
  const auto &src_children = src.getContainerItems();
  const auto &dst_children = dst.getContainerItems();
  const size_t count = std::min(src_children.size(), dst_children.size());
  for (size_t i = 0; i < count; ++i) {
    if (src_children[i] && dst_children[i]) {
      copyPreservedInstanceIdsRecursive(*src_children[i], *dst_children[i]);
    }
  }
}

void collectOriginalInstanceIdsRecursive(const Domain::Item &item,
                                         std::vector<uint64_t> &out) {
  if (const uint64_t id = item.getInstanceId(); id != 0u) {
    out.push_back(id);
  }
  if (!item.isContainer()) return;
  for (const auto &child : item.getContainerItems()) {
    if (child) {
      collectOriginalInstanceIdsRecursive(*child, out);
    }
  }
}

} // namespace

bool ContainerEditSession::isAncestorOrEqual(
    const ContainerPath &prefix, const ContainerPath &path) noexcept {
  return prefix.size() <= path.size() &&
         std::equal(prefix.begin(), prefix.end(), path.begin());
}

std::unique_ptr<Domain::Item>
ContainerEditSession::cloneSubtreePreservingIds(const Domain::Item &source) {
  auto cloned = source.clone();
  copyPreservedInstanceIdsRecursive(source, *cloned);
  return cloned;
}

bool ContainerEditSession::isItemContainer(
    const Domain::Item &item, const Domain::ItemDefinitionStore *store) noexcept {
  const Domain::ItemType *type =
      item.getType() ? item.getType()
                     : (store ? store->getItemTypeByServerId(item.getServerId()) : nullptr);
  if (type && (type->isContainer() || (type->isDepot() && type->containerSize() > 0u))) {
    return true;
  }
  return !item.getContainerItems().empty();
}

bool ContainerEditSession::canPlaceInContainer(
    uint16_t server_id, const Domain::ItemDefinitionStore *store) noexcept {
  if (server_id == 0u) return false;
  const Domain::ItemType *type =
      store ? store->getItemTypeByServerId(server_id) : nullptr;
  return type == nullptr || type->isPickupable();
}

bool ContainerEditSession::canPlaceInContainer(
    const Domain::Item &item, const Domain::ItemDefinitionStore *store) noexcept {
  const Domain::ItemType *type =
      item.getType()
          ? item.getType()
          : (store ? store->getItemTypeByServerId(item.getServerId()) : nullptr);
  return type == nullptr || type->isPickupable();
}

uint16_t ContainerEditSession::resolveContainerCapacity(
    const Domain::Item &container, const Domain::ItemDefinitionStore *store) noexcept {
  const Domain::ItemType *type =
      container.getType()
          ? container.getType()
          : (store ? store->getItemTypeByServerId(container.getServerId()) : nullptr);
  if (type && type->containerSize() > 0u) return type->containerSize();
  return type ? uint16_t{0u} : kDefaultUnknownContainerVolume;
}

bool ContainerEditSession::open(const Domain::ChunkedMap &map,
                                const Domain::Position &pos,
                                uint64_t root_instance_id,
                                const Domain::ItemDefinitionStore *store) {
  close();
  if (root_instance_id == 0u) return false;
  const Domain::Item *live_root =
      PropertyPlanner::findItemByInstanceId(map, pos, root_instance_id);
  if (!live_root) return false;

  tile_pos_ = pos;
  root_instance_id_ = root_instance_id;
  working_root_ = cloneSubtreePreservingIds(*live_root);
  opened_snapshot_ = cloneSubtreePreservingIds(*live_root);
  collectOriginalInstanceIdsRecursive(*live_root, original_instance_ids_);
  std::ranges::sort(original_instance_ids_);
  original_instance_ids_.erase(
      std::unique(original_instance_ids_.begin(), original_instance_ids_.end()),
      original_instance_ids_.end());
  open_containers_.push_back(ContainerPath{});
  autoExpandNestedContainers(*working_root_, ContainerPath{}, 0u, store);
  active_item_path_.clear();
  return true;
}

bool ContainerEditSession::open(const Domain::ChunkedMap &map,
                                const PropertyTarget &root_target,
                                const Domain::ItemDefinitionStore *store) {
  if (root_target.kind != PropertyTargetKind::Item || !root_target.isValid()) {
    close();
    return false;
  }
  return open(map, root_target.pos, root_target.instance_id, store);
}

void ContainerEditSession::autoExpandNestedContainers(
    const Domain::Item &node, const ContainerPath &node_path, size_t depth,
    const Domain::ItemDefinitionStore *store) {
  if (depth >= kMaxAutoOpenDepth ||
      open_containers_.size() >= kMaxAutoOpenContainers) {
    return;
  }
  const auto &children = node.getContainerItems();
  for (size_t i = 0u; i < children.size(); ++i) {
    if (open_containers_.size() >= kMaxAutoOpenContainers) {
      return;
    }
    const Domain::Item *child = children[i].get();
    if (!child || !isItemContainer(*child, store)) {
      continue;
    }
    ContainerPath child_path = makeChildPath(node_path, i);
    open_containers_.push_back(child_path);
    autoExpandNestedContainers(*child, child_path, depth + 1u, store);
  }
}

void ContainerEditSession::close() noexcept {
  tile_pos_ = {};
  root_instance_id_ = 0u;
  working_root_.reset();
  opened_snapshot_.reset();
  acknowledged_external_snapshot_.reset();
  original_instance_ids_.clear();
  open_containers_.clear();
  active_item_path_.clear();
  clipboard_.clear();
}

const Domain::Item *
ContainerEditSession::getItemAt(const ContainerPath &path) const noexcept {
  if (!working_root_) return nullptr;
  const Domain::Item *current = working_root_.get();
  for (const size_t idx : path) {
    const auto &children = current->getContainerItems();
    if (idx >= children.size() || !children[idx]) return nullptr;
    current = children[idx].get();
  }
  return current;
}

Domain::Item *
ContainerEditSession::getMutableItemAt(const ContainerPath &path) noexcept {
  if (!working_root_) return nullptr;
  Domain::Item *current = working_root_.get();
  for (const size_t idx : path) {
    const auto &children = current->getContainerItems();
    if (idx >= children.size() || !children[idx]) return nullptr;
    current = children[idx].get();
  }
  return current;
}

uint64_t ContainerEditSession::getOriginalInstanceId(
    const ContainerPath &path) const noexcept {
  const Domain::Item *item = getItemAt(path);
  return item ? item->getInstanceId() : 0u;
}

void ContainerEditSession::insertOpenContainerUnderParent(
    const ContainerPath &path) {
  if (std::find(open_containers_.begin(), open_containers_.end(), path) !=
      open_containers_.end()) {
    return;
  }
  if (path.empty()) {
    open_containers_.insert(open_containers_.begin(), path);
    return;
  }

  const ContainerPath parent(path.begin(), path.end() - 1);
  auto parent_it = std::find(open_containers_.begin(), open_containers_.end(), parent);
  if (parent_it == open_containers_.end()) {
    insertOpenContainerUnderParent(parent);
    parent_it = std::find(open_containers_.begin(), open_containers_.end(), parent);
  }
  auto insert_it = std::next(parent_it);
  while (insert_it != open_containers_.end() && isStrictAncestor(parent, *insert_it)) {
    ++insert_it;
  }
  open_containers_.insert(insert_it, path);
}

bool ContainerEditSession::openNestedContainer(
    const ContainerPath &path, const Domain::ItemDefinitionStore *store) {
  const Domain::Item *item = getItemAt(path);
  if (!item || !isItemContainer(*item, store)) return false;
  insertOpenContainerUnderParent(path);
  return true;
}

bool ContainerEditSession::closeNestedContainer(const ContainerPath &path) {
  if (path.empty() || !working_root_) return false;
  const size_t erased = std::erase_if(
      open_containers_, [&path](const ContainerPath &open_path) noexcept {
        return isAncestorOrEqual(path, open_path);
      });
  if (erased == 0u) return false;
  if (isStrictAncestor(path, active_item_path_)) {
    active_item_path_ = getItemAt(path) ? path : ContainerPath{};
  }
  return true;
}

bool ContainerEditSession::selectActiveItem(
    const ContainerPath &path) noexcept {
  if (!getItemAt(path)) return false;
  active_item_path_ = path;
  return true;
}

bool ContainerEditSession::addItem(const ContainerPath &container_path,
                                   uint16_t server_id,
                                   const Domain::ItemDefinitionStore *store,
                                   std::optional<size_t> insert_index) {
  Domain::Item *container = getMutableItemAt(container_path);
  if (!container || !canPlaceInContainer(server_id, store)) return false;

  const uint16_t capacity = resolveContainerCapacity(*container, store);
  if (container->getContainerItems().size() >= capacity) {
    return false;
  }

  const Domain::ItemType *child_type =
      store ? store->getItemTypeByServerId(server_id) : nullptr;
  auto child = ItemFactory::create(server_id, child_type);
  if (!child) return false;
  child->setInstanceId(0u);

  auto &children = container->mutableContainerItems();
  const size_t actual_idx =
      insert_index.has_value() ? std::min(*insert_index, children.size()) : children.size();
  children.insert(children.begin() + static_cast<std::ptrdiff_t>(actual_idx), std::move(child));
  for (ContainerPath &open_path : open_containers_) {
    adjustPathForInsert(open_path, container_path, actual_idx);
  }
  adjustPathForInsert(active_item_path_, container_path, actual_idx);
  return true;
}

bool ContainerEditSession::removeItem(const ContainerPath &container_path,
                                      size_t child_index) {
  Domain::Item *container = getMutableItemAt(container_path);
  if (!container || child_index >= container->getContainerItems().size()) {
    return false;
  }

  const ContainerPath removed_path = makeChildPath(container_path, child_index);
  auto &children = container->mutableContainerItems();
  children.erase(children.begin() + static_cast<std::ptrdiff_t>(child_index));

  std::erase_if(open_containers_, [&removed_path](const ContainerPath &p) noexcept {
    return isAncestorOrEqual(removed_path, p);
  });
  for (ContainerPath &p : open_containers_) {
    if (isStrictAncestor(container_path, p) && p[container_path.size()] > child_index) {
      --p[container_path.size()];
    }
  }
  if (isAncestorOrEqual(removed_path, active_item_path_)) {
    active_item_path_ = container_path;
  } else if (isStrictAncestor(container_path, active_item_path_) &&
             active_item_path_[container_path.size()] > child_index) {
    --active_item_path_[container_path.size()];
  }
  return true;
}

void ContainerEditSession::rehomeMovedOpenSubtree(
    const ContainerPath &moved_new_path, const ContainerPath &dst_container) {
  std::vector<ContainerPath> moved_entries;
  std::vector<ContainerPath> remaining;
  remaining.reserve(open_containers_.size());
  for (auto &open_path : open_containers_) {
    if (isAncestorOrEqual(moved_new_path, open_path)) {
      moved_entries.push_back(std::move(open_path));
    } else {
      remaining.push_back(std::move(open_path));
    }
  }
  if (moved_entries.empty()) {
    open_containers_ = std::move(remaining);
    return;
  }

  auto dst_it = std::find(remaining.begin(), remaining.end(), dst_container);
  auto insert_it = remaining.end();
  if (dst_it != remaining.end()) {
    insert_it = std::next(dst_it);
    while (insert_it != remaining.end() &&
           isStrictAncestor(dst_container, *insert_it)) {
      ++insert_it;
    }
  }
  remaining.insert(insert_it, std::make_move_iterator(moved_entries.begin()),
                   std::make_move_iterator(moved_entries.end()));
  open_containers_ = std::move(remaining);
}

bool ContainerEditSession::moveItem(const ContainerPath &src_container,
                                    size_t src_idx,
                                    const ContainerPath &dst_container,
                                    size_t dst_idx,
                                    const Domain::ItemDefinitionStore *store) {
  Domain::Item *src = getMutableItemAt(src_container);
  Domain::Item *dst = getMutableItemAt(dst_container);
  if (!src || !dst) return false;
  const size_t src_count = src->getContainerItems().size();
  if (src_idx >= src_count) return false;

  const ContainerPath old_moved_path = makeChildPath(src_container, src_idx);
  if (isAncestorOrEqual(old_moved_path, dst_container)) return false;

  if (src_container == dst_container) {
    const size_t final_dst = std::min(dst_idx, src_count - 1u);
    if (final_dst == src_idx) return false;
    auto &children = src->mutableContainerItems();
    auto moved = std::move(children[src_idx]);
    children.erase(children.begin() + static_cast<std::ptrdiff_t>(src_idx));
    children.insert(children.begin() + static_cast<std::ptrdiff_t>(final_dst),
                    std::move(moved));

    for (ContainerPath &open_path : open_containers_) {
      adjustPathForIntraMove(open_path, src_container, src_idx, final_dst);
    }
    adjustPathForIntraMove(active_item_path_, src_container, src_idx,
                           final_dst);
    return true;
  }

  const uint16_t dst_cap = resolveContainerCapacity(*dst, store);
  const size_t dst_count = dst->getContainerItems().size();
  if (dst_count >= dst_cap) return false;

  const size_t final_dst_idx = std::min(dst_idx, dst_count);
  ContainerPath adjusted_dst = dst_container;
  if (isStrictAncestor(src_container, adjusted_dst) &&
      adjusted_dst[src_container.size()] > src_idx) {
    --adjusted_dst[src_container.size()];
  }
  const ContainerPath new_moved_path = makeChildPath(adjusted_dst, final_dst_idx);

  auto &src_children = src->mutableContainerItems();
  auto moved = std::move(src_children[src_idx]);
  src_children.erase(src_children.begin() + static_cast<std::ptrdiff_t>(src_idx));

  auto &dst_children = getMutableItemAt(adjusted_dst)->mutableContainerItems();
  dst_children.insert(dst_children.begin() + static_cast<std::ptrdiff_t>(final_dst_idx),
                      std::move(moved));

  for (ContainerPath &open_path : open_containers_) {
    adjustPathForCrossMove(open_path, src_container, src_idx, old_moved_path, adjusted_dst,
                           final_dst_idx, new_moved_path);
  }
  adjustPathForCrossMove(active_item_path_, src_container, src_idx, old_moved_path, adjusted_dst,
                         final_dst_idx, new_moved_path);
  rehomeMovedOpenSubtree(new_moved_path, adjusted_dst);
  return true;
}

size_t ContainerEditSession::copyContents(const ContainerPath &container_path) {
  clipboard_.clear();
  const Domain::Item *container = getItemAt(container_path);
  if (!container) return 0u;
  const auto &children = container->getContainerItems();
  clipboard_.reserve(children.size());
  for (const auto &child : children) {
    if (child) clipboard_.push_back(child->clone());
  }
  return clipboard_.size();
}

size_t
ContainerEditSession::pasteContents(const ContainerPath &dst_container_path,
                                    const Domain::ItemDefinitionStore *store,
                                    size_t *out_rejected_non_pickupable) {
  if (out_rejected_non_pickupable) *out_rejected_non_pickupable = 0u;
  if (clipboard_.empty()) return 0u;
  Domain::Item *dst = getMutableItemAt(dst_container_path);
  if (!dst) return 0u;

  const uint16_t capacity = resolveContainerCapacity(*dst, store);
  const size_t current_size = dst->getContainerItems().size();
  size_t remaining = (current_size < capacity)
                         ? (static_cast<size_t>(capacity) - current_size)
                         : 0u;

  size_t pasted = 0u;
  size_t rejected = 0u;
  for (const auto &clip_item : clipboard_) {
    if (!clip_item) continue;
    if (!canPlaceInContainer(*clip_item, store)) {
      ++rejected;
      continue;
    }
    if (remaining == 0u) continue;
    dst->addContainerItem(clip_item->clone());
    ++pasted;
    --remaining;
  }
  if (out_rejected_non_pickupable) *out_rejected_non_pickupable = rejected;
  return pasted;
}

bool ContainerEditSession::applyEditToItem(
    const ContainerPath &item_path, const ItemPropertyCapabilities &caps,
    const ItemPropertyEdit &edit, uint16_t map_width, uint16_t map_height,
    const Domain::ItemDefinitionStore *store) {
  Domain::Item *item = getMutableItemAt(item_path);
  if (!item) return false;
  const ItemPropertyPlan plan = PropertyPlanner::planItemEditForItem(
      *item, caps, edit, map_width, map_height, store);
  return PropertyPlanner::applyItemPlanToItem(*item, plan, store);
}

bool ContainerEditSession::setItemTeleportDestination(
    const ContainerPath &item_path,
    const std::optional<Domain::Position> &dest) {
  Domain::Item *item = getMutableItemAt(item_path);
  if (!item) return false;
  if (dest.has_value()) {
    item->setTeleportDestination(*dest);
  } else {
    item->clearTeleportDestination();
  }
  return true;
}

bool ContainerEditSession::hasChanges(const Domain::ChunkedMap &map) const {
  if (!working_root_ || root_instance_id_ == 0u) return false;
  const Domain::Item *live_root =
      PropertyPlanner::findItemByInstanceId(map, tile_pos_, root_instance_id_);
  return live_root != nullptr && !working_root_->hasSameState(live_root);
}

bool ContainerEditSession::hasExternalSubtreeDiverged(
    const Domain::ChunkedMap &map) const {
  if (!working_root_ || !opened_snapshot_ || root_instance_id_ == 0u) {
    return false;
  }
  const Domain::Item *live_root =
      PropertyPlanner::findItemByInstanceId(map, tile_pos_, root_instance_id_);
  if (!live_root) return true;
  return !hasSameSubtreeStateAndIds(live_root, opened_snapshot_.get());
}

void ContainerEditSession::acknowledgeExternalState(
    const Domain::ChunkedMap &map) {
  if (!working_root_ || root_instance_id_ == 0u) {
    acknowledged_external_snapshot_.reset();
    return;
  }
  const Domain::Item *live_root =
      PropertyPlanner::findItemByInstanceId(map, tile_pos_, root_instance_id_);
  acknowledged_external_snapshot_ =
      live_root ? cloneSubtreePreservingIds(*live_root) : nullptr;
}

bool ContainerEditSession::hasUnacknowledgedExternalDivergence(
    const Domain::ChunkedMap &map) const {
  if (!working_root_ || !opened_snapshot_ || root_instance_id_ == 0u) {
    return false;
  }
  const Domain::Item *live_root =
      PropertyPlanner::findItemByInstanceId(map, tile_pos_, root_instance_id_);
  if (!live_root) return true;
  const Domain::Item *baseline = acknowledged_external_snapshot_
                                     ? acknowledged_external_snapshot_.get()
                                     : opened_snapshot_.get();
  return !hasSameSubtreeStateAndIds(live_root, baseline);
}

bool ContainerEditSession::hasWorkingTreeChanges() const {
  if (!working_root_ || !opened_snapshot_) return false;
  return !hasSameSubtreeStateAndIds(working_root_.get(), opened_snapshot_.get());
}

std::unique_ptr<Domain::Item>
ContainerEditSession::cloneWorkingRootPreservingIds() const {
  return working_root_ ? cloneSubtreePreservingIds(*working_root_) : nullptr;
}

} // namespace MapEditor::Services::Properties
