#pragma once

#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Properties {

/**
 * Index path inside a ContainerEditSession working tree.
 * - {} = working_root_
 * - {2} = working_root_->getContainerItems()[2]
 * - {2, 0} = child 0 of working_root_->getContainerItems()[2]
 */
using ContainerPath = std::vector<size_t>;

inline constexpr size_t kMaxAutoOpenContainers = 32u;
inline constexpr size_t kMaxAutoOpenDepth = 16u;

/**
 * FE-5: Tibia Backpack-Stack transaction model for modal container editing.
 *
 * Deep-clones the root container into `working_root_` while preserving every
 * node's `original_instance_id` across moves/reorders/edits. Maintains an
 * ordered stack of open containers (`open_containers_`, index 0 = root `{}`)
 * and `active_item_path_` for left-column property editing.
 *
 * Committing via PropertyApplier::applyContainerSessionCommit() applies the
 * entire diff in 1 atomic ActionType::Properties undo entry; discarding the
 * session on Cancel causes zero map mutation and zero undo entries.
 */
class ContainerEditSession {
public:
  ContainerEditSession() = default;

  [[nodiscard]] bool open(
      const Domain::ChunkedMap &map, const Domain::Position &pos,
      uint64_t root_instance_id,
      const Domain::ItemDefinitionStore *store = nullptr);
  [[nodiscard]] bool open(
      const Domain::ChunkedMap &map, const PropertyTarget &root_target,
      const Domain::ItemDefinitionStore *store = nullptr);
  void close() noexcept;

  [[nodiscard]] bool isOpen() const noexcept { return working_root_ != nullptr; }
  [[nodiscard]] const Domain::Position &getTilePosition() const noexcept {
    return tile_pos_;
  }
  [[nodiscard]] uint64_t getRootInstanceId() const noexcept {
    return root_instance_id_;
  }
  [[nodiscard]] const Domain::Item *getWorkingRoot() const noexcept {
    return working_root_.get();
  }
  [[nodiscard]] const std::vector<ContainerPath> &
  getOpenContainers() const noexcept {
    return open_containers_;
  }
  [[nodiscard]] const ContainerPath &getActiveItemPath() const noexcept {
    return active_item_path_;
  }

  // === Path Queries ===
  [[nodiscard]] const Domain::Item *
  getItemAt(const ContainerPath &path) const noexcept;
  [[nodiscard]] const Domain::Item *getActiveItem() const noexcept {
    return getItemAt(active_item_path_);
  }
  [[nodiscard]] uint64_t
  getOriginalInstanceId(const ContainerPath &path) const noexcept;
  // Returns all non-zero original instance IDs captured from the opened
  // container snapshot (including any original children later moved/removed).
  [[nodiscard]] std::span<const uint64_t>
  collectOriginalInstanceIds() const noexcept {
    return original_instance_ids_;
  }

  // === Tibia Backpack-Stack Navigation ===
  bool openNestedContainer(const ContainerPath &path,
                           const Domain::ItemDefinitionStore *store = nullptr);
  bool closeNestedContainer(const ContainerPath &path);
  bool selectActiveItem(const ContainerPath &path) noexcept;

  // === Working-Tree Mutations (never touch ChunkedMap) ===
  bool addItem(const ContainerPath &container_path, uint16_t server_id,
               const Domain::ItemDefinitionStore *store = nullptr,
               std::optional<size_t> insert_index = std::nullopt);
  bool removeItem(const ContainerPath &container_path, size_t child_index);

  /**
   * Intra-container reorder or cross-container transfer.
   * Rejects cyclic moves (container into itself or any descendant) and enforces
   * destination container volume, while remapping open_containers_ and
   * active_item_path_ safely.
   */
  bool moveItem(const ContainerPath &src_container, size_t src_idx,
                const ContainerPath &dst_container, size_t dst_idx,
                const Domain::ItemDefinitionStore *store = nullptr);

  size_t copyContents(const ContainerPath &container_path);
  size_t pasteContents(const ContainerPath &dst_container_path,
                       const Domain::ItemDefinitionStore *store = nullptr,
                       size_t *out_rejected_non_pickupable = nullptr);

  [[nodiscard]] bool hasClipboardContents() const noexcept {
    return !clipboard_.empty();
  }
  [[nodiscard]] size_t getClipboardSize() const noexcept {
    return clipboard_.size();
  }

  bool applyEditToItem(
      const ContainerPath &item_path, const ItemPropertyCapabilities &caps,
      const ItemPropertyEdit &edit, uint16_t map_width = 0,
      uint16_t map_height = 0,
      const Domain::ItemDefinitionStore *store = nullptr);

  // Narrowly updates ONLY teleport destination on the item at `item_path`
  // without touching any other fields (safe for FE-3 eyedropper picks).
  bool setItemTeleportDestination(
      const ContainerPath &item_path,
      const std::optional<Domain::Position> &dest);

  [[nodiscard]] bool hasChanges(const Domain::ChunkedMap &map) const;
  // True when the live root container subtree on `map` has diverged from the
  // snapshot captured when this session was opened.
  [[nodiscard]] bool
  hasExternalSubtreeDiverged(const Domain::ChunkedMap &map) const;
  // Records the current live root container subtree on `map` as the baseline
  // for further external-change detection ("Keep & Overwrite").
  void acknowledgeExternalState(const Domain::ChunkedMap &map);
  // True when the live root container subtree on `map` differs from the most
  // recently acknowledged external snapshot (if set), or from the opened
  // snapshot otherwise.
  [[nodiscard]] bool
  hasUnacknowledgedExternalDivergence(const Domain::ChunkedMap &map) const;
  // True when working_root_ differs from the snapshot captured on open().
  [[nodiscard]] bool hasWorkingTreeChanges() const;

  // Deep-clones working_root_ preserving original_instance_id on every node
  // (0 for newly added/pasted items) for PropertyApplier atomic commit.
  [[nodiscard]] std::unique_ptr<Domain::Item>
  cloneWorkingRootPreservingIds() const;

  // Shared helpers
  [[nodiscard]] static bool
  isAncestorOrEqual(const ContainerPath &prefix,
                    const ContainerPath &path) noexcept;
  [[nodiscard]] static uint16_t
  resolveContainerCapacity(const Domain::Item &container,
                           const Domain::ItemDefinitionStore *store) noexcept;
  [[nodiscard]] static bool
  isItemContainer(const Domain::Item &item,
                  const Domain::ItemDefinitionStore *store) noexcept;
  [[nodiscard]] static bool
  canPlaceInContainer(uint16_t server_id,
                      const Domain::ItemDefinitionStore *store) noexcept;
  [[nodiscard]] static bool
  canPlaceInContainer(const Domain::Item &item,
                      const Domain::ItemDefinitionStore *store) noexcept;
  [[nodiscard]] static std::unique_ptr<Domain::Item>
  cloneSubtreePreservingIds(const Domain::Item &source);

private:
  [[nodiscard]] Domain::Item *
  getMutableItemAt(const ContainerPath &path) noexcept;
  void autoExpandNestedContainers(const Domain::Item &node,
                                  const ContainerPath &node_path, size_t depth,
                                  const Domain::ItemDefinitionStore *store);
  void insertOpenContainerUnderParent(const ContainerPath &path);
  void rehomeMovedOpenSubtree(const ContainerPath &moved_new_path,
                              const ContainerPath &dst_container);

  Domain::Position tile_pos_{};
  uint64_t root_instance_id_ = 0;
  std::unique_ptr<Domain::Item> working_root_;
  std::unique_ptr<Domain::Item> opened_snapshot_;
  std::unique_ptr<Domain::Item> acknowledged_external_snapshot_;
  std::vector<uint64_t> original_instance_ids_;
  std::vector<ContainerPath> open_containers_;
  ContainerPath active_item_path_;
  std::vector<std::unique_ptr<Domain::Item>> clipboard_;
};

} // namespace MapEditor::Services::Properties
