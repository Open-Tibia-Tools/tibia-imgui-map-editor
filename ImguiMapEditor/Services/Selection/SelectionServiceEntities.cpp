#include "SelectionService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include <algorithm>

namespace MapEditor::Services::Selection {

using namespace Domain::Selection;
void syncSelectionState(const SelectionEntry &entry, bool selected);

void SelectionService::addTileEntities(const Domain::Tile *tile,
                                       const SelectionFilter &filter) {
  if (!tile) {
    return;
  }

  const Domain::Position &pos = tile->getPosition();
  std::vector<SelectionEntry> added;

  // Handle specific entity filter
  if (filter.specific_entity.has_value()) {
    const EntityId &target = filter.specific_entity.value();

    // Ground
    if (target.type == EntityType::Ground) {
      if (const Domain::Item *ground = tile->getGround()) {
        SelectionEntry entry = createGroundEntry(pos, ground);
        if (entry.id == target && !bucket_.contains(entry.id)) {
          bucket_.add(entry);
          added.push_back(entry);
        }
      }
    }

    // Items
    if (target.type == EntityType::Item) {
      for (const auto &item : tile->getItems()) {
        SelectionEntry entry = createItemEntry(pos, item.get());
        if (entry.id == target && !bucket_.contains(entry.id)) {
          bucket_.add(entry);
          added.push_back(entry);
          break;
        }
      }
    }

    // Creature
    if (target.type == EntityType::Creature) {
      if (const Domain::Creature *creature = tile->getCreature()) {
        SelectionEntry entry = createCreatureEntry(pos, creature);
        if (entry.id == target && !bucket_.contains(entry.id)) {
          bucket_.add(entry);
          added.push_back(entry);
        }
      }
    }

    // Spawn
    if (target.type == EntityType::Spawn) {
      if (const Domain::Spawn *spawn = tile->getSpawn()) {
        SelectionEntry entry = createSpawnEntry(pos, spawn);
        if (entry.id == target && !bucket_.contains(entry.id)) {
          bucket_.add(entry);
          added.push_back(entry);
        }
      }
    }

    if (!added.empty()) {
      notifyChanged(added, {});
    }
    return;
  }

  // Non-specific filter: add based on type flags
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

  if (!added.empty()) {
    notifyChanged(added, {});
  }
}

void SelectionService::removeAllAt(const Domain::Position &pos) {
  auto entries = bucket_.getEntriesAt(pos);
  if (entries.empty()) {
    return;
  }

  bucket_.removeAllAt(pos);
  notifyChanged({}, entries);
}

// === Private Helpers ===

SelectionEntry SelectionService::createGroundEntry(const Domain::Position &pos,
                                                   const Domain::Item *ground) {
  EntityId id;
  id.position = pos;
  id.type = EntityType::Ground;
  id.local_id = 0; // Only one ground per tile

  SelectionEntry entry;
  entry.id = id;
  entry.entity_ptr = ground;
  entry.item_id = ground ? ground->getServerId() : 0;

  return entry;
}

SelectionEntry SelectionService::createItemEntry(const Domain::Position &pos,
                                                 const Domain::Item *item) {
  EntityId id;
  id.position = pos;
  id.type = EntityType::Item;
  id.local_id = reinterpret_cast<uint64_t>(item); // Use pointer as unique ID

  SelectionEntry entry;
  entry.id = id;
  entry.entity_ptr = item;
  entry.item_id = item ? item->getServerId() : 0;

  return entry;
}

SelectionEntry
SelectionService::createCreatureEntry(const Domain::Position &pos,
                                      const Domain::Creature *creature) {
  EntityId id;
  id.position = pos;
  id.type = EntityType::Creature;
  id.local_id = reinterpret_cast<uint64_t>(creature);

  SelectionEntry entry;
  entry.id = id;
  entry.entity_ptr = creature;
  entry.item_id = 0; // Creatures don't have item IDs

  return entry;
}

SelectionEntry SelectionService::createSpawnEntry(const Domain::Position &pos,
                                                  const Domain::Spawn *spawn) {
  EntityId id;
  id.position = pos;
  id.type = EntityType::Spawn;
  id.local_id = reinterpret_cast<uint64_t>(spawn);

  SelectionEntry entry;
  entry.id = id;
  entry.entity_ptr = spawn;
  entry.item_id = 0; // Spawns don't have item IDs

  return entry;
}

void SelectionService::notifyChanged(
    const std::vector<SelectionEntry> &added,
    const std::vector<SelectionEntry> &removed) {
  for (auto *observer : observers_) {
    if (observer) {
      observer->onSelectionChanged(added, removed);
    }
  }
}

void SelectionService::notifyCleared() {
  for (auto *observer : observers_) {
    if (observer) {
      observer->onSelectionCleared();
    }
  }
}

} // namespace MapEditor::Services::Selection
