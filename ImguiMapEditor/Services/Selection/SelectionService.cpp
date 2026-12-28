#include "SelectionService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <unordered_set>
#include <utility>

namespace MapEditor::Services::Selection {

using namespace Domain::Selection;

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

  if (min_x > max_x) {
    std::swap(min_x, max_x);
  }
  if (min_y > max_y) {
    std::swap(min_y, max_y);
  }

  const bool collect_added = !observers_.empty();
  bool any_added = false;
  std::vector<SelectionEntry> added;
  constexpr uint64_t kMaxReserveTiles = 65536u;
  const uint64_t span_w =
      static_cast<uint64_t>(static_cast<int64_t>(max_x) - min_x) + 1u;
  const uint64_t span_h =
      static_cast<uint64_t>(static_cast<int64_t>(max_y) - min_y) + 1u;
  const uint64_t approx_tiles =
      (span_h != 0u && span_w > kMaxReserveTiles / span_h) ? kMaxReserveTiles
                                                           : (span_w * span_h);
  if (approx_tiles > 0u) {
    bucket_.reserve(bucket_.size() + static_cast<size_t>(approx_tiles),
                    bucket_.uniqueTileCount() + static_cast<size_t>(approx_tiles));
    if (collect_added) {
      added.reserve(static_cast<size_t>(approx_tiles));
    }
  }

  std::vector<Domain::Chunk *> chunks;
  map->getVisibleChunks(min_x, min_y, max_x, max_y, z, chunks);
  for (const Domain::Chunk *chunk : chunks) {
    if (!chunk || chunk->isEmpty()) {
      continue;
    }
    const int32_t lx0 = std::max<int32_t>(0, min_x - chunk->world_x);
    const int32_t ly0 = std::max<int32_t>(0, min_y - chunk->world_y);
    const int32_t lx1 =
        std::min<int32_t>(Domain::Chunk::SIZE, max_x - chunk->world_x + 1);
    const int32_t ly1 =
        std::min<int32_t>(Domain::Chunk::SIZE, max_y - chunk->world_y + 1);
    for (int32_t ly = ly0; ly < ly1; ++ly) {
      for (int32_t lx = lx0; lx < lx1; ++lx) {
        const Domain::Tile *tile = chunk->getTileUnsafe(lx, ly);
        if (!tile) {
          continue;
        }
        const Domain::Position pos{chunk->world_x + lx, chunk->world_y + ly, z};
        if (filter.include_ground) {
          if (const Domain::Item *ground = tile->getGround()) {
            const SelectionEntry entry = createGroundEntry(pos, ground);
            if (bucket_.add(entry)) {
              any_added = true;
              if (collect_added) {
                added.push_back(entry);
              }
            }
          }
        }
        if (filter.include_items) {
          const auto &items = tile->getItems();
          for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
            if (!items[i]) {
              continue;
            }
            const SelectionEntry entry = createItemEntry(pos, i, items[i].get());
            if (bucket_.add(entry)) {
              any_added = true;
              if (collect_added) {
                added.push_back(entry);
              }
            }
          }
        }
        if (filter.include_creatures && tile->hasCreature()) {
          const SelectionEntry entry = createCreatureEntry(pos);
          if (bucket_.add(entry)) {
            any_added = true;
            if (collect_added) {
              added.push_back(entry);
            }
          }
        }
        if (filter.include_spawns && tile->hasSpawn()) {
          const SelectionEntry entry = createSpawnEntry(pos);
          if (bucket_.add(entry)) {
            any_added = true;
            if (collect_added) {
              added.push_back(entry);
            }
          }
        }
        if (!filter.specific_entity.has_value() && filter.include_ground &&
            bucket_.hasEntriesAt(pos)) {
          if (bucket_.setWholeTile(pos, true)) {
            any_added = true;
          }
        }
      }
    }
  }

  if (collect_added && !added.empty()) {
    notifyChanged(added, {});
  } else if (any_added) {
    ++revision_;
  }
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

void SelectionService::toggleAt(Domain::ChunkedMap *map,
                                const Domain::Position &pos,
                                const SelectionFilter &filter) {
  if (!map) {
    return;
  }

  if (filter.specific_entity.has_value()) {
    const EntityId &id = filter.specific_entity.value();
    if (const SelectionEntry *existing = bucket_.find(id)) {
      const SelectionEntry removed = *existing;
      bucket_.remove(id);
      notifyChanged({}, {removed});
      return;
    }

    const Domain::Position target_pos = id.position.isValid() ? id.position : pos;
    const Domain::Tile *tile = map->getTile(target_pos);
    if (!tile) {
      return;
    }

    SelectionEntry entry;
    switch (id.type) {
    case EntityType::Ground:
      if (const Domain::Item *ground = tile->getGround()) {
        entry = createGroundEntry(target_pos, ground);
      }
      break;
    case EntityType::Item:
      if (const Domain::Item *item = tile->getItem(id.stack_index)) {
        entry = createItemEntry(target_pos, id.stack_index, item);
      }
      break;
    case EntityType::Creature:
      if (tile->hasCreature()) {
        entry = createCreatureEntry(target_pos);
      }
      break;
    case EntityType::Spawn:
      if (tile->hasSpawn()) {
        entry = createSpawnEntry(target_pos);
      }
      break;
    }

    if (entry.isValid() && entry.id == id) {
      bucket_.add(entry);
      notifyChanged({entry}, {});
    }
    return;
  }

  if (bucket_.hasEntriesAt(pos)) {
    deselectAt(pos, filter);
  } else {
    selectAt(map, pos, filter, false);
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

// === Typed Single-Entity Helpers ===

void SelectionService::selectGround(Domain::ChunkedMap *map,
                                    const Domain::Position &pos) {
  if (!map) {
    return;
  }
  const Domain::Tile *tile = map->getTile(pos);
  if (tile && tile->hasGround()) {
    addEntity(createGroundEntry(pos, tile->getGround()));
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
    addEntity(createItemEntry(pos, stack_index, item));
  }
}

void SelectionService::selectCreature(Domain::ChunkedMap *map,
                                      const Domain::Position &pos) {
  if (!map) {
    return;
  }
  const Domain::Tile *tile = map->getTile(pos);
  if (tile && tile->hasCreature()) {
    addEntity(createCreatureEntry(pos));
  }
}

void SelectionService::selectSpawn(Domain::ChunkedMap *map,
                                   const Domain::Position &pos) {
  if (!map) {
    return;
  }
  const Domain::Tile *tile = map->getTile(pos);
  if (tile && tile->hasSpawn()) {
    addEntity(createSpawnEntry(pos));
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

  std::vector<SelectionEntry> next_entries;
  if (!observers_.empty()) {
    next_entries = bucket_.getAllEntries();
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

} // namespace MapEditor::Services::Selection
