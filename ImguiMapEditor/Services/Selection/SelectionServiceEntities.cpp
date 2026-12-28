#include "SelectionService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include <optional>

namespace MapEditor::Services::Selection {

using namespace Domain::Selection;

// === BORDER_IS_GROUND ===

bool SelectionService::isBorderLayerItem(
    const Domain::Item *item, const ClientDataService *client_data) noexcept {
  if (!item) {
    return false;
  }
  const Domain::ItemType *type = item->getType();
  if (!type && client_data) {
    type = client_data->getItemTypeByServerId(item->getServerId());
  }
  return type && (type->isBorder() ||
                  (type->isOnBottom() && type->alwaysOnTopOrder() == 1));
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

  if (const Domain::Item *ground = tile->getGround()) {
    addEntity(createGroundEntry(pos, ground));
  }

  const auto &items = tile->getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    if (isBorderLayerItem(items[i].get(), client_data)) {
      addEntity(createItemEntry(pos, i, items[i].get()));
    }
  }
}

void SelectionService::deselectGroundAndBorders(
    Domain::ChunkedMap *map, const Domain::Position &pos,
    const ClientDataService *client_data) {
  BatchScope batch(*this);
  removeEntity(EntityId{pos, EntityType::Ground, 0});

  if (!map) {
    return;
  }
  const Domain::Tile *tile = map->getTile(pos);
  if (!tile) {
    return;
  }

  const auto &items = tile->getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    if (isBorderLayerItem(items[i].get(), client_data)) {
      removeEntity(EntityId{pos, EntityType::Item, i});
    }
  }
}

void SelectionService::toggleGroundAndBorders(
    Domain::ChunkedMap *map, const Domain::Position &pos,
    const ClientDataService *client_data) {
  bool any_selected = isGroundSelected(pos);

  if (!any_selected && map) {
    if (const Domain::Tile *tile = map->getTile(pos)) {
      const auto &items = tile->getItems();
      for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
        if (isBorderLayerItem(items[i].get(), client_data) &&
            isItemSelected(pos, i)) {
          any_selected = true;
          break;
        }
      }
    }
  }

  if (any_selected) {
    deselectGroundAndBorders(map, pos, client_data);
  } else {
    selectGroundAndBorders(map, pos, false, client_data);
  }
}

// === Tile Item Stack Integrity ===

void SelectionService::onTileItemRemoved(const Domain::Position &pos,
                                         uint32_t removed_index) {
  if (!bucket_.hasSelectionAt(pos)) {
    return;
  }

  const auto entries = bucket_.getEntriesAt(pos);
  std::vector<SelectionEntry> affected;
  for (const auto &entry : entries) {
    if (entry.getType() == EntityType::Item &&
        entry.getStackIndex() >= removed_index) {
      affected.push_back(entry);
    }
  }

  if (affected.empty()) {
    return;
  }

  const bool was_whole_tile = bucket_.isWholeTileSelected(pos);

  std::vector<SelectionEntry> removed;
  std::vector<SelectionEntry> added;
  removed.reserve(affected.size());

  for (const auto &entry : affected) {
    bucket_.remove(entry.id);
    removed.push_back(entry);
  }

  for (const auto &entry : affected) {
    if (entry.getStackIndex() > removed_index) {
      SelectionEntry shifted = entry;
      --shifted.id.stack_index;
      bucket_.add(shifted);
      added.push_back(shifted);
    }
  }

  if (was_whole_tile && bucket_.hasSelectionAt(pos)) {
    bucket_.setWholeTile(pos, true);
  }

  notifyChanged(added, removed);
}

void SelectionService::onTileItemSwapped(const Domain::Position &pos,
                                         uint32_t index_a, uint32_t index_b) {
  if (index_a == index_b || !bucket_.hasSelectionAt(pos)) {
    return;
  }

  const EntityId id_a{pos, EntityType::Item, index_a};
  const EntityId id_b{pos, EntityType::Item, index_b};
  const SelectionEntry *ptr_a = bucket_.find(id_a);
  const SelectionEntry *ptr_b = bucket_.find(id_b);

  if (!ptr_a && !ptr_b) {
    return;
  }

  std::optional<SelectionEntry> entry_a =
      ptr_a ? std::optional<SelectionEntry>(*ptr_a) : std::nullopt;
  std::optional<SelectionEntry> entry_b =
      ptr_b ? std::optional<SelectionEntry>(*ptr_b) : std::nullopt;
  const bool was_whole_tile = bucket_.isWholeTileSelected(pos);

  std::vector<SelectionEntry> removed;
  std::vector<SelectionEntry> added;

  if (entry_a) {
    bucket_.remove(id_a);
    removed.push_back(*entry_a);
  }
  if (entry_b) {
    bucket_.remove(id_b);
    removed.push_back(*entry_b);
  }

  if (entry_a) {
    SelectionEntry moved = SelectionEntry::forItem(pos, index_b, entry_a->item_id);
    bucket_.add(moved);
    added.push_back(moved);
  }
  if (entry_b) {
    SelectionEntry moved = SelectionEntry::forItem(pos, index_a, entry_b->item_id);
    bucket_.add(moved);
    added.push_back(moved);
  }

  if (was_whole_tile && bucket_.hasSelectionAt(pos)) {
    bucket_.setWholeTile(pos, true);
  }

  notifyChanged(added, removed);
}

void SelectionService::onTileItemMoved(const Domain::Position &pos,
                                       uint32_t from_index, uint32_t to_index) {
  if (from_index == to_index || !bucket_.hasSelectionAt(pos)) {
    return;
  }

  const uint32_t lo = std::min(from_index, to_index);
  const uint32_t hi = std::max(from_index, to_index);
  const auto entries = bucket_.getEntriesAt(pos);
  std::vector<SelectionEntry> affected;
  for (const auto &entry : entries) {
    if (entry.getType() == EntityType::Item &&
        entry.getStackIndex() >= lo && entry.getStackIndex() <= hi) {
      affected.push_back(entry);
    }
  }
  if (affected.empty()) {
    return;
  }

  const bool was_whole_tile = bucket_.isWholeTileSelected(pos);

  std::vector<SelectionEntry> removed;
  std::vector<SelectionEntry> added;
  removed.reserve(affected.size());
  added.reserve(affected.size());

  for (const auto &entry : affected) {
    bucket_.remove(entry.id);
    removed.push_back(entry);
  }

  for (const auto &entry : affected) {
    const uint32_t idx = entry.getStackIndex();
    uint32_t next_idx = idx;
    if (idx == from_index) {
      next_idx = to_index;
    } else if (from_index < to_index && idx > from_index && idx <= to_index) {
      next_idx = idx - 1u;
    } else if (from_index > to_index && idx >= to_index && idx < from_index) {
      next_idx = idx + 1u;
    }
    SelectionEntry shifted = SelectionEntry::forItem(pos, next_idx, entry.item_id);
    bucket_.add(shifted);
    added.push_back(shifted);
  }

  if (was_whole_tile && bucket_.hasSelectionAt(pos)) {
    bucket_.setWholeTile(pos, true);
  }

  notifyChanged(added, removed);
}

void SelectionService::onTileItemsCleared(const Domain::Position &pos) {
  deselectAt(pos, SelectionFilter::itemsOnly());
}

// === Bulk Operations ===

void SelectionService::addTileEntities(const Domain::Tile *tile,
                                       const SelectionFilter &filter) {
  if (!tile) {
    return;
  }

  const Domain::Position &pos = tile->getPosition();
  std::vector<SelectionEntry> added;

  if (filter.specific_entity.has_value()) {
    const EntityId &target = filter.specific_entity.value();
    SelectionEntry entry;

    switch (target.type) {
    case EntityType::Ground:
      if (const Domain::Item *ground = tile->getGround()) {
        entry = createGroundEntry(pos, ground);
      }
      break;
    case EntityType::Item:
      if (const Domain::Item *item = tile->getItem(target.stack_index)) {
        entry = createItemEntry(pos, target.stack_index, item);
      }
      break;
    case EntityType::Creature:
      if (tile->hasCreature()) {
        entry = createCreatureEntry(pos);
      }
      break;
    case EntityType::Spawn:
      if (tile->hasSpawn()) {
        entry = createSpawnEntry(pos);
      }
      break;
    }

    if (entry.isValid() && entry.id == target && !bucket_.contains(entry.id)) {
      bucket_.add(entry);
      added.push_back(entry);
    }

    if (!added.empty()) {
      notifyChanged(added, {});
    }
    return;
  }

  if (filter.include_ground) {
    if (const Domain::Item *ground = tile->getGround()) {
      const SelectionEntry entry = createGroundEntry(pos, ground);
      if (!bucket_.contains(entry.id)) {
        bucket_.add(entry);
        added.push_back(entry);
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
      if (!bucket_.contains(entry.id)) {
        bucket_.add(entry);
        added.push_back(entry);
      }
    }
  }

  if (filter.include_creatures && tile->hasCreature()) {
    const SelectionEntry entry = createCreatureEntry(pos);
    if (!bucket_.contains(entry.id)) {
      bucket_.add(entry);
      added.push_back(entry);
    }
  }

  if (filter.include_spawns && tile->hasSpawn()) {
    const SelectionEntry entry = createSpawnEntry(pos);
    if (!bucket_.contains(entry.id)) {
      bucket_.add(entry);
      added.push_back(entry);
    }
  }

  const bool whole_changed = filter.include_ground &&
                             bucket_.hasEntriesAt(pos) &&
                             bucket_.setWholeTile(pos, true);

  if (!added.empty()) {
    notifyChanged(added, {});
  } else if (whole_changed) {
    ++revision_;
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
  return SelectionEntry::forGround(pos, ground ? ground->getServerId() : 0u);
}

SelectionEntry SelectionService::createItemEntry(const Domain::Position &pos,
                                                 uint32_t stack_index,
                                                 const Domain::Item *item) {
  return SelectionEntry::forItem(pos, stack_index,
                                 item ? item->getServerId() : 0u);
}

SelectionEntry
SelectionService::createCreatureEntry(const Domain::Position &pos) {
  return SelectionEntry::forCreature(pos);
}

SelectionEntry SelectionService::createSpawnEntry(const Domain::Position &pos) {
  return SelectionEntry::forSpawn(pos);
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
