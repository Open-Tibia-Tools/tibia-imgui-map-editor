#include "SelectionService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include <algorithm>

namespace MapEditor::Services::Selection {

using namespace Domain::Selection;

// === Helper: Sync domain object selection state ===

void syncSelectionState(const SelectionEntry &entry, bool selected) {
  if (entry.getType() == EntityType::Creature) {
    const Domain::Creature *creature =
        static_cast<const Domain::Creature *>(entry.entity_ptr);
    if (creature) {
      if (selected) {
        creature->select();
      } else {
        creature->deselect();
      }
    }
  } else if (entry.getType() == EntityType::Spawn) {
    const Domain::Spawn *spawn =
        static_cast<const Domain::Spawn *>(entry.entity_ptr);
    if (spawn) {
      if (selected) {
        spawn->select();
      } else {
        spawn->deselect();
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
    return;
  }

  if (clear_first) {
    clear();
  }

  Domain::Tile *tile = map->getTile(pos);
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

  std::vector<SelectionEntry> added;

  for (int32_t y = min_y; y <= max_y; ++y) {
    for (int32_t x = min_x; x <= max_x; ++x) {
      Domain::Position pos{x, y, z};
      Domain::Tile *tile = map->getTile(pos);
      if (!tile) {
        continue;
      }

      // Collect entries to add
      if (filter.include_ground) {
        if (const Domain::Item *ground = tile->getGround()) {
          SelectionEntry entry = createGroundEntry(pos, ground);
          if (!bucket_.contains(entry.id)) {
            bucket_.add(entry);
            added.push_back(entry);
          }
        }
      }

      if (filter.include_items) {
        for (const auto &item : tile->getItems()) {
          SelectionEntry entry = createItemEntry(pos, item.get());
          if (!bucket_.contains(entry.id)) {
            bucket_.add(entry);
            added.push_back(entry);
          }
        }
      }

      if (filter.include_creatures) {
        if (const Domain::Creature *creature = tile->getCreature()) {
          SelectionEntry entry = createCreatureEntry(pos, creature);
          if (!bucket_.contains(entry.id)) {
            bucket_.add(entry);
            added.push_back(entry);
          }
        }
      }

      if (filter.include_spawns) {
        if (const Domain::Spawn *spawn = tile->getSpawn()) {
          SelectionEntry entry = createSpawnEntry(pos, spawn);
          if (!bucket_.contains(entry.id)) {
            bucket_.add(entry);
            added.push_back(entry);
          }
        }
      }
    }
  }

  if (!added.empty()) {
    notifyChanged(added, {});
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

  // If filter specifies a single entity, toggle just that entity
  if (filter.specific_entity.has_value()) {
    const EntityId &id = filter.specific_entity.value();
    if (bucket_.contains(id)) {
      // Entity is selected - remove it
      auto entries = bucket_.getEntriesAt(pos);
      for (const auto &e : entries) {
        if (e.id == id) {
          bucket_.remove(id);
          notifyChanged({}, {e});
          return;
        }
      }
    } else {
      // Entity is not selected - need to add it
      // We need to find the entity on the tile
      Domain::Tile *tile = map->getTile(pos);
      if (!tile) {
        return;
      }

      SelectionEntry entry;
      bool found = false;

      switch (id.type) {
      case EntityType::Ground:
        if (const Domain::Item *ground = tile->getGround()) {
          entry = createGroundEntry(pos, ground);
          if (entry.id == id) {
            found = true;
          }
        }
        break;

      case EntityType::Item:
        for (const auto &item : tile->getItems()) {
          entry = createItemEntry(pos, item.get());
          if (entry.id == id) {
            found = true;
            break;
          }
        }
        break;

      case EntityType::Creature:
        if (const Domain::Creature *creature = tile->getCreature()) {
          entry = createCreatureEntry(pos, creature);
          if (entry.id == id) {
            found = true;
          }
        }
        break;

      case EntityType::Spawn:
        if (const Domain::Spawn *spawn = tile->getSpawn()) {
          entry = createSpawnEntry(pos, spawn);
          if (entry.id == id) {
            found = true;
          }
        }
        break;
      }

      if (found) {
        bucket_.add(entry);
        notifyChanged({entry}, {});
      }
    }
    return;
  }

  // Non-specific filter: toggle based on position presence
  if (bucket_.hasEntriesAt(pos)) {
    // Has selection at position - remove matching entries
    deselectAt(pos, filter);
  } else {
    // No selection at position - add matching entries
    selectAt(map, pos, filter, false);
  }
}

void SelectionService::clear() {
  if (bucket_.empty()) {
    return;
  }

  // Deselect all entities before clearing
  for (const auto &entry : bucket_.getAllEntries()) {
    syncSelectionState(entry, false);
  }

  bucket_.clear();
  notifyCleared();
}

// === Direct Entity Operations ===

void SelectionService::addEntity(const SelectionEntry &entry) {
  if (bucket_.contains(entry.id)) {
    return; // Already selected
  }

  bucket_.add(entry);
  syncSelectionState(entry, true); // Sync domain object state
  notifyChanged({entry}, {});
}

void SelectionService::removeEntity(const EntityId &id) {
  if (!bucket_.contains(id)) {
    return; // Not selected
  }

  // Find the entry before removing (for notification)
  auto entries = bucket_.getEntriesAt(id.position);
  SelectionEntry removed_entry;
  for (const auto &e : entries) {
    if (e.id == id) {
      removed_entry = e;
      break;
    }
  }

  bucket_.remove(id);
  syncSelectionState(removed_entry, false); // Sync domain object state
  notifyChanged({}, {removed_entry});
}

void SelectionService::toggleEntity(Domain::ChunkedMap *map,
                                    const SelectionEntry &entry) {
  if (bucket_.contains(entry.id)) {
    removeEntity(entry.id);
  } else {
    addEntity(entry);
  }
}

// === Query ===

bool SelectionService::isSelected(const EntityId &id) const {
  return bucket_.contains(id);
}

bool SelectionService::hasSelectionAt(const Domain::Position &pos) const {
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

// === Snapshot ===

SelectionSnapshot SelectionService::createSnapshot() const {
  return SelectionSnapshot::capture(bucket_);
}

void SelectionService::restoreSnapshot(const SelectionSnapshot &snapshot) {
  bucket_ = snapshot.restore();
  notifyCleared(); // Full refresh - simpler than computing delta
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

} // namespace MapEditor::Services::Selection
