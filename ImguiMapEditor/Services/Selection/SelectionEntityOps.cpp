#include "SelectionEntityOps.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionBucket.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <utility>

namespace MapEditor::Services::Selection {

using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Domain::Selection::SelectionBucket;
using Domain::Selection::SelectionEntry;
using Domain::Selection::SelectionFilter;

namespace {

void addIfAbsent(SelectionBucket &bucket, const SelectionEntry &entry,
                 bool collect_events,
                 SelectionEntityOps::MutationResult &result) {
  if (bucket.add(entry)) {
    result.state_changed = true;
    if (collect_events) {
      result.added.push_back(entry);
    }
  }
}

void removeIfPresent(SelectionBucket &bucket, const EntityId &id,
                     bool collect_events,
                     SelectionEntityOps::MutationResult &result) {
  const SelectionEntry *existing = bucket.find(id);
  if (!existing) {
    return;
  }
  if (collect_events) {
    result.removed.push_back(*existing);
  }
  bucket.remove(id);
  result.state_changed = true;
}

void appendFilteredTileEntities(SelectionBucket &bucket,
                                const Domain::Position &pos,
                                const Domain::Tile &tile,
                                const SelectionFilter &filter,
                                bool collect_events,
                                SelectionEntityOps::MutationResult &result) {
  if (filter.include_ground) {
    if (const Domain::Item *ground = tile.getGround()) {
      addIfAbsent(bucket, SelectionEntityOps::makeGroundEntry(pos, ground),
                  collect_events, result);
    }
  }

  if (filter.include_items) {
    const auto &items = tile.getItems();
    for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
      if (!items[i]) {
        continue;
      }
      addIfAbsent(bucket, SelectionEntityOps::makeItemEntry(pos, i, items[i].get()),
                  collect_events, result);
    }
  }

  if (filter.include_creatures && tile.hasCreature()) {
    addIfAbsent(bucket, SelectionEntityOps::makeCreatureEntry(pos),
                collect_events, result);
  }

  if (filter.include_spawns && tile.hasSpawn()) {
    addIfAbsent(bucket, SelectionEntityOps::makeSpawnEntry(pos), collect_events,
                result);
  }

  if (!filter.specific_entity.has_value() && filter.include_ground &&
      bucket.hasEntriesAt(pos) && bucket.setWholeTile(pos, true)) {
    result.state_changed = true;
  }
}

} // namespace

// === Entry Construction ===

SelectionEntry SelectionEntityOps::makeGroundEntry(const Domain::Position &pos,
                                                   const Domain::Item *ground) {
  return SelectionEntry::forGround(pos, ground ? ground->getServerId() : 0u);
}

SelectionEntry SelectionEntityOps::makeItemEntry(const Domain::Position &pos,
                                                 uint32_t stack_index,
                                                 const Domain::Item *item) {
  return SelectionEntry::forItem(pos, stack_index,
                                 item ? item->getServerId() : 0u);
}

SelectionEntry
SelectionEntityOps::makeCreatureEntry(const Domain::Position &pos) {
  return SelectionEntry::forCreature(pos);
}

SelectionEntry SelectionEntityOps::makeSpawnEntry(const Domain::Position &pos) {
  return SelectionEntry::forSpawn(pos);
}

// === BORDER_IS_GROUND ===

bool SelectionEntityOps::isBorderLayerItem(
    const Domain::Item *item, const ClientDataService *client_data) noexcept {
  return isBorderLayerItem(
      item, static_cast<const Domain::IClientDataProvider *>(client_data));
}

bool SelectionEntityOps::isBorderLayerItem(
    const Domain::Item *item,
    const Domain::IClientDataProvider *client_data) noexcept {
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

SelectionEntityOps::MutationResult SelectionEntityOps::addGroundAndBorders(
    const Domain::Tile &tile, const ClientDataService *client_data,
    bool collect_events) {
  MutationResult result;
  const Domain::Position &pos = tile.getPosition();

  if (const Domain::Item *ground = tile.getGround()) {
    addIfAbsent(bucket_, makeGroundEntry(pos, ground), collect_events, result);
  }

  const auto &items = tile.getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    if (isBorderLayerItem(items[i].get(), client_data)) {
      addIfAbsent(bucket_, makeItemEntry(pos, i, items[i].get()),
                  collect_events, result);
    }
  }
  return result;
}

SelectionEntityOps::MutationResult SelectionEntityOps::removeGroundAndBorders(
    const Domain::ChunkedMap *map, const Domain::Position &pos,
    const ClientDataService *client_data, bool collect_events) {
  MutationResult result;
  removeIfPresent(bucket_, EntityId{pos, EntityType::Ground, 0}, collect_events,
                  result);

  if (!map) {
    return result;
  }
  const Domain::Tile *tile = map->getTile(pos);
  if (!tile) {
    return result;
  }

  const auto &items = tile->getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    if (isBorderLayerItem(items[i].get(), client_data)) {
      removeIfPresent(bucket_, EntityId{pos, EntityType::Item, i},
                      collect_events, result);
    }
  }
  return result;
}

bool SelectionEntityOps::hasAnyGroundOrBorderSelected(
    const Domain::ChunkedMap *map, const Domain::Position &pos,
    const ClientDataService *client_data) const noexcept {
  if (bucket_.isGroundSelected(pos)) {
    return true;
  }
  if (!map) {
    return false;
  }
  if (const Domain::Tile *tile = map->getTile(pos)) {
    const auto &items = tile->getItems();
    for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
      if (isBorderLayerItem(items[i].get(), client_data) &&
          bucket_.isItemSelected(pos, i)) {
        return true;
      }
    }
  }
  return false;
}

// === Tile & Region Entity Extraction ===

SelectionEntityOps::MutationResult SelectionEntityOps::addTileEntities(
    const Domain::Tile &tile, const SelectionFilter &filter,
    bool collect_events) {
  MutationResult result;
  const Domain::Position &pos = tile.getPosition();

  if (filter.specific_entity.has_value()) {
    const EntityId &target = filter.specific_entity.value();
    SelectionEntry entry;
    switch (target.type) {
    case EntityType::Ground:
      if (const Domain::Item *ground = tile.getGround()) {
        entry = makeGroundEntry(pos, ground);
      }
      break;
    case EntityType::Item:
      if (const Domain::Item *item = tile.getItem(target.stack_index)) {
        entry = makeItemEntry(pos, target.stack_index, item);
      }
      break;
    case EntityType::Creature:
      if (tile.hasCreature()) {
        entry = makeCreatureEntry(pos);
      }
      break;
    case EntityType::Spawn:
      if (tile.hasSpawn()) {
        entry = makeSpawnEntry(pos);
      }
      break;
    }

    if (entry.isValid() && entry.id == target) {
      addIfAbsent(bucket_, entry, collect_events, result);
    }
    return result;
  }

  appendFilteredTileEntities(bucket_, pos, tile, filter, collect_events,
                             result);
  return result;
}

SelectionEntityOps::MutationResult SelectionEntityOps::selectRegion(
    Domain::ChunkedMap &map, int32_t min_x, int32_t min_y, int32_t max_x,
    int32_t max_y, int16_t z, const SelectionFilter &filter,
    bool collect_events) {
  MutationResult result;

  if (min_x > max_x) {
    std::swap(min_x, max_x);
  }
  if (min_y > max_y) {
    std::swap(min_y, max_y);
  }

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
                    bucket_.uniqueTileCount() +
                        static_cast<size_t>(approx_tiles));
    if (collect_events) {
      result.added.reserve(static_cast<size_t>(approx_tiles));
    }
  }

  std::vector<Domain::Chunk *> chunks;
  map.getVisibleChunks(min_x, min_y, max_x, max_y, z, chunks);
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
        appendFilteredTileEntities(bucket_, pos, *tile, filter, collect_events,
                                   result);
      }
    }
  }

  return result;
}

// === Tile Item Stack Integrity ===

SelectionEntityOps::MutationResult
SelectionEntityOps::onTileItemRemoved(const Domain::Position &pos,
                                      uint32_t removed_index) {
  MutationResult result;
  if (!bucket_.hasSelectionAt(pos)) {
    return result;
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
    return result;
  }

  const bool was_whole_tile = bucket_.isWholeTileSelected(pos);
  result.removed.reserve(affected.size());

  for (const auto &entry : affected) {
    bucket_.remove(entry.id);
    result.removed.push_back(entry);
  }

  for (const auto &entry : affected) {
    if (entry.getStackIndex() > removed_index) {
      SelectionEntry shifted = entry;
      --shifted.id.stack_index;
      bucket_.add(shifted);
      result.added.push_back(shifted);
    }
  }

  if (was_whole_tile && bucket_.hasSelectionAt(pos)) {
    bucket_.setWholeTile(pos, true);
  }
  result.state_changed = true;
  return result;
}

SelectionEntityOps::MutationResult
SelectionEntityOps::onTileItemMoved(const Domain::Position &pos,
                                    uint32_t from_index, uint32_t to_index) {
  MutationResult result;
  if (from_index == to_index || !bucket_.hasSelectionAt(pos)) {
    return result;
  }

  const uint32_t lo = std::min(from_index, to_index);
  const uint32_t hi = std::max(from_index, to_index);
  const auto entries = bucket_.getEntriesAt(pos);
  std::vector<SelectionEntry> affected;
  for (const auto &entry : entries) {
    if (entry.getType() == EntityType::Item && entry.getStackIndex() >= lo &&
        entry.getStackIndex() <= hi) {
      affected.push_back(entry);
    }
  }
  if (affected.empty()) {
    return result;
  }

  const bool was_whole_tile = bucket_.isWholeTileSelected(pos);
  result.removed.reserve(affected.size());
  result.added.reserve(affected.size());

  for (const auto &entry : affected) {
    bucket_.remove(entry.id);
    result.removed.push_back(entry);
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
    const SelectionEntry shifted =
        SelectionEntry::forItem(pos, next_idx, entry.item_id);
    bucket_.add(shifted);
    result.added.push_back(shifted);
  }

  if (was_whole_tile && bucket_.hasSelectionAt(pos)) {
    bucket_.setWholeTile(pos, true);
  }
  result.state_changed = true;
  return result;
}

} // namespace MapEditor::Services::Selection
