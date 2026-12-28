#pragma once
#include "Domain/Selection/ISelectionSnapshotProvider.h"
#include "Domain/Selection/SelectionBucket.h"
#include "Domain/Selection/SelectionFilter.h"
#include "Domain/Selection/SelectionSnapshot.h"
#include "ISelectionObserver.h"
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

// Forward declarations
namespace MapEditor::Domain {
class Tile;
class ChunkedMap;
class Item;
struct Creature;
struct Spawn;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Services::Selection {

/**
 * Central service for all pointer-free selection operations.
 * Manages selection state, batch notifications, snapshots, and border-layer
 * grouping without rendering or input handling dependencies.
 *
 * Thread safety: NOT thread-safe. Caller must synchronize.
 */
class SelectionService : public Domain::Selection::ISelectionSnapshotProvider {
public:
  /**
   * RAII guard that batches multiple selection mutations into a single
   * observer notification when the outermost BatchScope exits.
   */
  class BatchScope {
  public:
    explicit BatchScope(SelectionService &service) : service_(&service) {
      service_->beginBatch();
    }
    ~BatchScope() {
      if (service_) {
        service_->endBatch();
      }
    }

    BatchScope(const BatchScope &) = delete;
    BatchScope &operator=(const BatchScope &) = delete;
    BatchScope(BatchScope &&other) noexcept : service_(other.service_) {
      other.service_ = nullptr;
    }
    BatchScope &operator=(BatchScope &&) = delete;

  private:
    SelectionService *service_ = nullptr;
  };

  SelectionService() = default;
  ~SelectionService() override;

  // Non-copyable and non-movable (observers hold non-owning references)
  SelectionService(const SelectionService &) = delete;
  SelectionService &operator=(const SelectionService &) = delete;
  SelectionService(SelectionService &&) = delete;
  SelectionService &operator=(SelectionService &&) = delete;

  // === Batching ===

  void beginBatch();
  void endBatch();

  // === Selection Operations ===

  void selectAt(Domain::ChunkedMap *map, const Domain::Position &pos,
                const Domain::Selection::SelectionFilter &filter,
                bool clear_first = false);

  void selectRegion(Domain::ChunkedMap *map, int32_t min_x, int32_t min_y,
                    int32_t max_x, int32_t max_y, int16_t z,
                    const Domain::Selection::SelectionFilter &filter);

  void selectTile(Domain::ChunkedMap *map, const Domain::Position &pos);

  void deselectAt(const Domain::Position &pos,
                  const Domain::Selection::SelectionFilter &filter);

  void toggleAt(Domain::ChunkedMap *map, const Domain::Position &pos,
                const Domain::Selection::SelectionFilter &filter);

  void clear();

  // === BORDER_IS_GROUND Helpers ===

  /**
   * Returns true if item belongs to the ground border layer
   * (isBorder() or isOnBottom() with alwaysOnTopOrder() == 1).
   */
  [[nodiscard]] static bool
  isBorderLayerItem(const Domain::Item *item,
                    const ClientDataService *client_data = nullptr) noexcept;

  /**
   * Select the ground item and all border-layer items on a tile.
   */
  void selectGroundAndBorders(Domain::ChunkedMap *map,
                              const Domain::Position &pos,
                              bool clear_first = false,
                              const ClientDataService *client_data = nullptr);

  /**
   * Deselect the ground item and all border-layer items on a tile.
   */
  void deselectGroundAndBorders(Domain::ChunkedMap *map,
                                const Domain::Position &pos,
                                const ClientDataService *client_data = nullptr);

  /**
   * Toggle selection of ground + all border-layer items on a tile.
   */
  void toggleGroundAndBorders(Domain::ChunkedMap *map,
                              const Domain::Position &pos,
                              const ClientDataService *client_data = nullptr);

  // === Typed Single-Entity Helpers ===

  void selectGround(Domain::ChunkedMap *map, const Domain::Position &pos);
  void selectItem(Domain::ChunkedMap *map, const Domain::Position &pos,
                  uint32_t stack_index);
  void selectCreature(Domain::ChunkedMap *map, const Domain::Position &pos);
  void selectSpawn(Domain::ChunkedMap *map, const Domain::Position &pos);

  // === Direct Entity Operations ===

  void addEntity(const Domain::Selection::SelectionEntry &entry);
  void removeEntity(const Domain::Selection::EntityId &id);
  void toggleEntity(Domain::ChunkedMap *map,
                    const Domain::Selection::SelectionEntry &entry);

  // === Tile Item Stack Integrity (e.g. BrowseTileWindow edits) ===

  /**
   * Keep selected item stack indices consistent after a tile removes item at
   * removed_index: drops removed_index and decrements all indices > removed_index.
   */
  void onTileItemRemoved(const Domain::Position &pos, uint32_t removed_index);

  /**
   * Swap selection state for two stack indices after Tile::swapItems().
   */
  void onTileItemSwapped(const Domain::Position &pos, uint32_t index_a,
                         uint32_t index_b);

  /**
   * Keep selected item stack indices consistent after moving an item from
   * from_index to to_index (remove at from_index, insert at to_index).
   */
  void onTileItemMoved(const Domain::Position &pos, uint32_t from_index,
                       uint32_t to_index);

  /**
   * Drop all selected Item entries at pos after Tile::clearItems()
   * (preserves Ground/Creature/Spawn selection at pos).
   */
  void onTileItemsCleared(const Domain::Position &pos);

  // === O(1) Zero-Alloc Queries ===

  [[nodiscard]] bool isEmpty() const noexcept { return bucket_.empty(); }
  [[nodiscard]] bool hasSelection() const noexcept { return !bucket_.empty(); }
  [[nodiscard]] bool hasSelectedSpawns() const noexcept {
    return bucket_.hasSpawns();
  }
  [[nodiscard]] bool hasSelectedCreatures() const noexcept {
    return bucket_.hasCreatures();
  }
  [[nodiscard]] size_t size() const noexcept { return bucket_.size(); }
  [[nodiscard]] uint64_t getRevision() const noexcept { return revision_; }
  [[nodiscard]] size_t getUniqueTileCount() const noexcept {
    return bucket_.uniqueTileCount();
  }

  [[nodiscard]] bool
  isSelected(const Domain::Selection::EntityId &id) const noexcept;
  [[nodiscard]] bool
  hasSelectionAt(const Domain::Position &pos) const noexcept;
  [[nodiscard]] bool
  isGroundSelected(const Domain::Position &pos) const noexcept {
    return bucket_.isGroundSelected(pos);
  }
  [[nodiscard]] bool isItemSelected(const Domain::Position &pos,
                                    uint32_t stack_index) const noexcept {
    return bucket_.isItemSelected(pos, stack_index);
  }
  [[nodiscard]] bool
  isCreatureSelected(const Domain::Position &pos) const noexcept {
    return bucket_.isCreatureSelected(pos);
  }
  [[nodiscard]] bool
  isSpawnSelected(const Domain::Position &pos) const noexcept {
    return bucket_.isSpawnSelected(pos);
  }
  [[nodiscard]] bool
  isWholeTileSelected(const Domain::Position &pos) const noexcept {
    return bucket_.isWholeTileSelected(pos);
  }
  [[nodiscard]] bool
  isAreaTileSelected(const Domain::Position &pos) const noexcept {
    return bucket_.isAreaTileSelected(pos);
  }
  void markWholeTile(const Domain::Position &pos);
  [[nodiscard]] bool hasSelectionInChunk(int32_t cx, int32_t cy,
                                         int32_t z) const noexcept {
    return bucket_.hasSelectionInChunk(cx, cy, z);
  }

  [[nodiscard]] Domain::Position getMinBound() const noexcept {
    return bucket_.getMinBound();
  }
  [[nodiscard]] Domain::Position getMaxBound() const noexcept {
    return bucket_.getMaxBound();
  }
  [[nodiscard]] std::optional<Domain::Position>
  getFirstPosition() const noexcept {
    return bucket_.firstPosition();
  }

  template <typename Func>
  void forEachEntryOnFloor(int16_t floor, Func &&fn) const {
    bucket_.forEachEntryOnFloor(floor, std::forward<Func>(fn));
  }

  template <typename Func>
  void forEachPositionOnFloor(int16_t floor, Func &&fn) const {
    bucket_.forEachPositionOnFloor(floor, std::forward<Func>(fn));
  }

  template <typename Func>
  void forEachSelectedTileState(Func &&fn) const {
    bucket_.forEachPositionState(std::forward<Func>(fn));
  }

  // === Vector Queries ===

  std::vector<Domain::Selection::SelectionEntry>
  getEntriesAt(const Domain::Position &pos) const;
  std::vector<Domain::Selection::SelectionEntry> getAllEntries() const;
  std::vector<Domain::Position> getPositions() const;
  std::vector<Domain::Position> getSelectedTiles() const {
    return bucket_.getPositions();
  }
  std::vector<Domain::Selection::SelectionEntry>
  getEntriesOnFloor(int16_t floor) const;
  std::vector<Domain::Position> getPositionsOnFloor(int16_t floor) const;

  // === Snapshot (for Undo/Redo) ===

  Domain::Selection::SelectionSnapshot createSnapshot() const override;
  void restoreSnapshot(
      const Domain::Selection::SelectionSnapshot &snapshot) override;

  // === Observer Pattern ===

  void addObserver(ISelectionObserver *observer);
  void removeObserver(ISelectionObserver *observer);

  // === Bulk Operations ===

  void addTileEntities(const Domain::Tile *tile,
                       const Domain::Selection::SelectionFilter &filter);
  void removeAllAt(const Domain::Position &pos);

private:
  Domain::Selection::SelectionBucket bucket_;
  std::vector<ISelectionObserver *> observers_;
  uint64_t revision_ = 0;

  // Batch notification state
  int batch_depth_ = 0;
  bool batch_cleared_ = false;
  std::vector<Domain::Selection::SelectionEntry> batch_added_;
  std::vector<Domain::Selection::SelectionEntry> batch_removed_;

  static Domain::Selection::SelectionEntry
  createGroundEntry(const Domain::Position &pos, const Domain::Item *ground);
  static Domain::Selection::SelectionEntry
  createItemEntry(const Domain::Position &pos, uint32_t stack_index,
                  const Domain::Item *item);
  static Domain::Selection::SelectionEntry
  createCreatureEntry(const Domain::Position &pos);
  static Domain::Selection::SelectionEntry
  createSpawnEntry(const Domain::Position &pos);

  void
  notifyChanged(const std::vector<Domain::Selection::SelectionEntry> &added,
                const std::vector<Domain::Selection::SelectionEntry> &removed);
  void notifyCleared();
};

/**
 * RAII observer subscription that automatically detaches from a
 * SelectionService on destruction, rebinding, or when the observed
 * SelectionService is destroyed first.
 */
class ScopedSelectionObserver final : public ISelectionObserver {
public:
  explicit ScopedSelectionObserver(ISelectionObserver *target = nullptr) noexcept
      : target_(target) {}
  ~ScopedSelectionObserver() override { reset(); }

  ScopedSelectionObserver(const ScopedSelectionObserver &) = delete;
  ScopedSelectionObserver &operator=(const ScopedSelectionObserver &) = delete;
  ScopedSelectionObserver(ScopedSelectionObserver &&) = delete;
  ScopedSelectionObserver &operator=(ScopedSelectionObserver &&) = delete;

  void setTarget(ISelectionObserver *target) noexcept { target_ = target; }

  void reset(SelectionService *service = nullptr) {
    if (service_ == service) {
      return;
    }
    if (service_) {
      service_->removeObserver(this);
    }
    service_ = service;
    if (service_) {
      service_->addObserver(this);
    }
  }

  [[nodiscard]] SelectionService *getService() const noexcept {
    return service_;
  }
  [[nodiscard]] bool isBound() const noexcept { return service_ != nullptr; }

  void onSelectionChanged(
      const std::vector<Domain::Selection::SelectionEntry> &added,
      const std::vector<Domain::Selection::SelectionEntry> &removed) override {
    if (target_) {
      target_->onSelectionChanged(added, removed);
    }
  }

  void onSelectionCleared() override {
    if (target_) {
      target_->onSelectionCleared();
    }
  }

  void onSelectionServiceDestroyed(const SelectionService *service) override {
    if (service_ == service) {
      service_ = nullptr;
    }
    if (target_) {
      target_->onSelectionServiceDestroyed(service);
    }
  }

private:
  ISelectionObserver *target_ = nullptr;
  SelectionService *service_ = nullptr;
};

} // namespace MapEditor::Services::Selection
