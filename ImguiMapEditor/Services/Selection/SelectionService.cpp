#include "SelectionService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "SelectionEntityOps.h"
#include <algorithm>
#include <unordered_set>
#include <utility>

namespace MapEditor::Services::Selection {

using Domain::Selection::EntityId;
using Domain::Selection::EntityIdHash;
using Domain::Selection::SelectionEntry;
using Domain::Selection::SelectionFilter;
using Domain::Selection::SelectionSnapshot;

namespace {

void appendRemovedExcludingBatchAdds(
    std::vector<SelectionEntry> &batch_removed,
    const std::vector<SelectionEntry> &batch_added,
    const std::vector<SelectionEntry> &entries) {
  if (batch_added.empty()) {
    batch_removed.insert(batch_removed.end(), entries.begin(), entries.end());
    return;
  }
  std::unordered_set<EntityId, EntityIdHash> added_ids;
  added_ids.reserve(batch_added.size());
  for (const auto &added : batch_added) {
    added_ids.insert(added.id);
  }
  for (const auto &entry : entries) {
    if (!added_ids.contains(entry.id)) {
      batch_removed.push_back(entry);
    }
  }
}

} // namespace

SelectionService::~SelectionService() {
  // Move observer list to a local snapshot so callbacks cannot invalidate
  // iteration even if an observer defensively calls removeObserver().
  auto observers = std::move(observers_);
  observers_.clear();
  for (ISelectionObserver *observer : observers) {
    if (observer) {
      observer->onSelectionServiceDestroyed(this);
    }
  }
}

// === Batching ===

void SelectionService::beginBatch() { ++batch_depth_; }

void SelectionService::endBatch() {
  if (batch_depth_ <= 0) {
    return;
  }
  --batch_depth_;
  if (batch_depth_ > 0) {
    return;
  }

  std::vector<SelectionEntry> added;
  std::vector<SelectionEntry> removed;
  added.swap(batch_added_);
  removed.swap(batch_removed_);
  const bool was_cleared = batch_cleared_;
  batch_cleared_ = false;

  if (was_cleared && bucket_.empty()) {
    for (auto *observer : observers_) {
      if (observer) {
        observer->onSelectionCleared();
      }
    }
  } else if (!added.empty() || !removed.empty() || was_cleared) {
    for (auto *observer : observers_) {
      if (observer) {
        observer->onSelectionChanged(added, removed);
      }
    }
  }
}

// === Selection Operations ===

void SelectionService::selectAt(Domain::ChunkedMap *map,
                                const Domain::Position &pos,
                                const SelectionFilter &filter,
                                bool clear_first) {
  if (!map) {
    if (clear_first) {
      clear();
    }
    return;
  }

  BatchScope batch(*this);
  if (clear_first) {
    clear();
  }

  const Domain::Tile *tile = map->getTile(pos);
  if (!tile) {
    return;
  }

  addTileEntities(tile, filter);
}

void SelectionService::selectRegion(Domain::ChunkedMap *map, int32_t min_x,
                                    int32_t min_y, int32_t max_x, int32_t max_y,
                                    int16_t z, const SelectionFilter &filter) {
  if (!map) {
    return;
  }
  SelectionEntityOps ops(bucket_);
  const auto result = ops.selectRegion(*map, min_x, min_y, max_x, max_y, z,
                                       filter, !observers_.empty());
  applyEntityMutation(result.added, result.removed, result.state_changed);
}

void SelectionService::selectTile(Domain::ChunkedMap *map,
                                  const Domain::Position &pos) {
  selectAt(map, pos, SelectionFilter::all(), false);
}

void SelectionService::deselectAt(const Domain::Position &pos,
                                  const SelectionFilter &filter) {
  auto entries = bucket_.getEntriesAt(pos);
  std::vector<SelectionEntry> removed;

  for (const auto &entry : entries) {
    if (filter.matches(entry.id)) {
      bucket_.remove(entry.id);
      removed.push_back(entry);
    }
  }

  if (!removed.empty()) {
    notifyChanged({}, removed);
  }
}

void SelectionService::clear() {
  if (bucket_.empty()) {
    return;
  }

  if (batch_depth_ > 0 && !observers_.empty()) {
    appendRemovedExcludingBatchAdds(batch_removed_, batch_added_,
                                    bucket_.getAllEntries());
  }

  bucket_.clear();
  notifyCleared();
}

// === BORDER_IS_GROUND ===

bool SelectionService::isBorderLayerItem(
    const Domain::Item *item, const ClientDataService *client_data) noexcept {
  return SelectionEntityOps::isBorderLayerItem(item, client_data);
}

void SelectionService::selectGroundAndBorders(
    Domain::ChunkedMap *map, const Domain::Position &pos, bool clear_first,
    const ClientDataService *client_data) {
  if (!map) {
    if (clear_first) {
      clear();
    }
    return;
  }

  BatchScope batch(*this);
  if (clear_first) {
    clear();
  }

  const Domain::Tile *tile = map->getTile(pos);
  if (!tile) {
    return;
  }

  SelectionEntityOps ops(bucket_);
  const auto result =
      ops.addGroundAndBorders(*tile, client_data, !observers_.empty());
  applyEntityMutation(result.added, result.removed, result.state_changed);
}

void SelectionService::deselectGroundAndBorders(
    Domain::ChunkedMap *map, const Domain::Position &pos,
    const ClientDataService *client_data) {
  SelectionEntityOps ops(bucket_);
  const auto result =
      ops.removeGroundAndBorders(map, pos, client_data, !observers_.empty());
  applyEntityMutation(result.added, result.removed, result.state_changed);
}

void SelectionService::toggleGroundAndBorders(
    Domain::ChunkedMap *map, const Domain::Position &pos,
    const ClientDataService *client_data) {
  SelectionEntityOps ops(bucket_);
  if (ops.hasAnyGroundOrBorderSelected(map, pos, client_data)) {
    deselectGroundAndBorders(map, pos, client_data);
  } else {
    selectGroundAndBorders(map, pos, false, client_data);
  }
}

// === Typed Single-Entity Helpers ===

void SelectionService::selectGround(Domain::ChunkedMap *map,
                                    const Domain::Position &pos) {
  if (!map) {
    return;
  }
  const Domain::Tile *tile = map->getTile(pos);
  if (tile && tile->hasGround()) {
    addEntity(SelectionEntityOps::makeGroundEntry(pos, tile->getGround()));
  }
}

void SelectionService::selectItem(Domain::ChunkedMap *map,
                                  const Domain::Position &pos,
                                  uint32_t stack_index) {
  if (!map) {
    return;
  }
  const Domain::Tile *tile = map->getTile(pos);
  if (!tile) {
    return;
  }
  if (const Domain::Item *item = tile->getItem(stack_index)) {
    addEntity(SelectionEntityOps::makeItemEntry(pos, stack_index, item));
  }
}

void SelectionService::selectCreature(Domain::ChunkedMap *map,
                                      const Domain::Position &pos) {
  if (!map) {
    return;
  }
  const Domain::Tile *tile = map->getTile(pos);
  if (tile && tile->hasCreature()) {
    addEntity(SelectionEntityOps::makeCreatureEntry(pos));
  }
}

void SelectionService::selectSpawn(Domain::ChunkedMap *map,
                                   const Domain::Position &pos) {
  if (!map) {
    return;
  }
  const Domain::Tile *tile = map->getTile(pos);
  if (tile && tile->hasSpawn()) {
    addEntity(SelectionEntityOps::makeSpawnEntry(pos));
  }
}

// === Direct Entity Operations ===

void SelectionService::addEntity(const SelectionEntry &entry) {
  if (!entry.isValid() || !bucket_.add(entry)) {
    return;
  }
  notifyChanged({entry}, {});
}

void SelectionService::removeEntity(const EntityId &id) {
  const SelectionEntry *existing = bucket_.find(id);
  if (!existing) {
    return;
  }
  const SelectionEntry removed = *existing;
  bucket_.remove(id);
  notifyChanged({}, {removed});
}

void SelectionService::markWholeTile(const Domain::Position &pos) {
  if (bucket_.setWholeTile(pos, true)) {
    ++revision_;
  }
}

void SelectionService::toggleEntity(Domain::ChunkedMap * /*map*/,
                                    const SelectionEntry &entry) {
  if (!entry.isValid()) {
    return;
  }
  if (bucket_.contains(entry.id)) {
    removeEntity(entry.id);
  } else {
    addEntity(entry);
  }
}

// === Tile Item Stack Integrity ===

void SelectionService::onTileItemRemoved(const Domain::Position &pos,
                                         uint32_t removed_index) {
  SelectionEntityOps ops(bucket_);
  const auto result = ops.onTileItemRemoved(pos, removed_index);
  applyEntityMutation(result.added, result.removed, result.state_changed);
}

void SelectionService::onTileItemMoved(const Domain::Position &pos,
                                       uint32_t from_index, uint32_t to_index) {
  SelectionEntityOps ops(bucket_);
  const auto result = ops.onTileItemMoved(pos, from_index, to_index);
  applyEntityMutation(result.added, result.removed, result.state_changed);
}

void SelectionService::onTileItemsCleared(const Domain::Position &pos) {
  deselectAt(pos, SelectionFilter::itemsOnly());
}

// === Query ===

bool SelectionService::isSelected(const EntityId &id) const noexcept {
  return bucket_.contains(id);
}

bool SelectionService::hasSelectionAt(
    const Domain::Position &pos) const noexcept {
  return bucket_.hasEntriesAt(pos);
}

std::vector<SelectionEntry>
SelectionService::getEntriesAt(const Domain::Position &pos) const {
  return bucket_.getEntriesAt(pos);
}

std::vector<SelectionEntry> SelectionService::getAllEntries() const {
  return bucket_.getAllEntries();
}

std::vector<Domain::Position> SelectionService::getPositions() const {
  return bucket_.getPositions();
}

std::vector<SelectionEntry>
SelectionService::getEntriesOnFloor(int16_t floor) const {
  return bucket_.getEntriesOnFloor(floor);
}

std::vector<Domain::Position>
SelectionService::getPositionsOnFloor(int16_t floor) const {
  return bucket_.getPositionsOnFloor(floor);
}

// === Snapshot ===

SelectionSnapshot SelectionService::createSnapshot() const {
  return SelectionSnapshot::capture(bucket_);
}

void SelectionService::restoreSnapshot(const SelectionSnapshot &snapshot) {
  auto restored = snapshot.restore();
  if (restored.size() == bucket_.size()) {
    bool identical = true;
    const auto restored_entries = restored.getAllEntries();
    for (const auto &entry : restored_entries) {
      const SelectionEntry *cur = bucket_.find(entry.id);
      if (!cur || cur->item_id != entry.item_id ||
          restored.isWholeTileSelected(entry.id.position) !=
              bucket_.isWholeTileSelected(entry.id.position)) {
        identical = false;
        break;
      }
    }
    if (identical) {
      return;
    }
  }

  const bool was_non_empty = !bucket_.empty();
  std::vector<SelectionEntry> prev_entries;
  if (!observers_.empty() && was_non_empty) {
    prev_entries = bucket_.getAllEntries();
  }

  bucket_ = std::move(restored);

  if (bucket_.empty()) {
    if (was_non_empty) {
      if (batch_depth_ > 0 && !observers_.empty()) {
        appendRemovedExcludingBatchAdds(batch_removed_, batch_added_,
                                        prev_entries);
      }
      notifyCleared();
    }
    return;
  }

  if (!observers_.empty()) {
    const auto next_entries = bucket_.getAllEntries();
    notifyChanged(next_entries, prev_entries);
  } else {
    ++revision_;
  }
}

// === Observer Pattern ===

void SelectionService::addObserver(ISelectionObserver *observer) {
  if (observer == nullptr) {
    return;
  }

  auto it = std::find(observers_.begin(), observers_.end(), observer);
  if (it == observers_.end()) {
    observers_.push_back(observer);
  }
}

void SelectionService::removeObserver(ISelectionObserver *observer) {
  auto it = std::find(observers_.begin(), observers_.end(), observer);
  if (it != observers_.end()) {
    observers_.erase(it);
  }
}

// === Bulk Operations ===

void SelectionService::addTileEntities(const Domain::Tile *tile,
                                       const SelectionFilter &filter) {
  if (!tile) {
    return;
  }
  SelectionEntityOps ops(bucket_);
  const auto result = ops.addTileEntities(*tile, filter, !observers_.empty());
  applyEntityMutation(result.added, result.removed, result.state_changed);
}

void SelectionService::removeAllAt(const Domain::Position &pos) {
  auto entries = bucket_.getEntriesAt(pos);
  if (entries.empty()) {
    return;
  }

  bucket_.removeAllAt(pos);
  notifyChanged({}, entries);
}

// === Private Notification Helpers ===

void SelectionService::applyEntityMutation(
    const std::vector<SelectionEntry> &added,
    const std::vector<SelectionEntry> &removed, bool state_changed) {
  if (!added.empty() || !removed.empty()) {
    notifyChanged(added, removed);
  } else if (state_changed) {
    ++revision_;
  }
}

void SelectionService::notifyChanged(
    const std::vector<SelectionEntry> &added,
    const std::vector<SelectionEntry> &removed) {
  if (added.empty() && removed.empty()) {
    return;
  }
  ++revision_;

  if (batch_depth_ > 0) {
    if (!observers_.empty()) {
      batch_added_.insert(batch_added_.end(), added.begin(), added.end());
      batch_removed_.insert(batch_removed_.end(), removed.begin(),
                            removed.end());
    }
    return;
  }

  for (auto *observer : observers_) {
    if (observer) {
      observer->onSelectionChanged(added, removed);
    }
  }
}

void SelectionService::notifyCleared() {
  ++revision_;
  if (batch_depth_ > 0) {
    batch_cleared_ = true;
    batch_added_.clear();
    return;
  }

  for (auto *observer : observers_) {
    if (observer) {
      observer->onSelectionCleared();
    }
  }
}

} // namespace MapEditor::Services::Selection
