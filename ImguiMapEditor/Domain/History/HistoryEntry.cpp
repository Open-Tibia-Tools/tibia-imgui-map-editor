#include "HistoryEntry.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include <algorithm>
#include <spdlog/spdlog.h>

namespace MapEditor::Domain::History {

namespace {

void resolveItemTypesRecursive(Item *item,
                               const ItemDefinitionStore *itemStore) {
  if (!item || !itemStore) return;
  if (!item->getType()) {
    item->setType(itemStore->getItemTypeByServerId(item->getServerId()));
  }
  if (item->isContainer()) {
    for (const auto &child : item->getContainerItems()) {
      resolveItemTypesRecursive(child.get(), itemStore);
    }
  }
}

void applyHouseSnapshot(ChunkedMap *map, const HouseSnapshot &snap) {
  if (!map) return;
  House *house = map->getMutableHouse(snap.id);
  if (!house) {
    auto created = std::make_unique<House>(snap.id);
    house = created.get();
    map->addHouse(std::move(created));
  }
  house->name = snap.name;
  house->entry_position = snap.entry_position;
  house->rent = snap.rent;
  house->town_id = snap.town_id;
  house->is_guildhall = snap.is_guildhall;
  house->client_id = snap.client_id;
  house->beds = snap.beds.value_or(-1);
  map->markChanged();
}

void applyMapPropertiesSnapshot(ChunkedMap *map,
                                const MapPropertiesSnapshot &snap) {
  if (!map) return;
  map->setDescriptions(snap.descriptions);
  map->setHouseFile(snap.house_file);
  map->setSpawnFile(snap.spawn_file);
  map->setMonsterFile(snap.monster_file);
  map->setNpcFile(snap.npc_file);
  map->setZoneFile(snap.zone_file);
  map->setWaypointFile(snap.waypoint_file);
  map->setFormatProfile(snap.format_profile);
  map->ensureZoneStoreForProfile();
  auto version = map->getVersion();
  version.otbm_version = toRawOtbmVersion(snap.format_profile.otbm_version);
  version.items_major_version = snap.items_major_version;
  version.items_minor_version = snap.items_minor_version;
  map->setVersion(version);
}

void applyMetadataBeforeTiles(ChunkedMap *map,
                              const std::vector<HouseLifecycleDelta> &houses,
                              bool isUndo) {
  if (!map) return;
  for (const auto &delta : houses) {
    const auto &target = isUndo ? delta.before : delta.after;
    if (target.has_value()) applyHouseSnapshot(map, *target);
  }
}

void applyMetadataAfterTiles(
    ChunkedMap *map, const std::vector<HouseExitDelta> &houseExits,
    const std::vector<TownDelta> &towns,
    const std::vector<WaypointDelta> &waypoints,
    const std::vector<HouseLifecycleDelta> &houses, bool isUndo) {
  if (!map) return;
  for (const auto &delta : houseExits) {
    if (House *house = map->getMutableHouse(delta.house_id)) {
      house->entry_position = isUndo ? delta.before : delta.after;
      map->markChanged();
    }
  }
  for (const auto &delta : towns) {
    const auto &target = isUndo ? delta.before : delta.after;
    if (target.has_value()) {
      if (map->getTown(delta.id)) {
        map->updateTown(delta.id, target->name, target->temple_position);
      } else {
        map->addTown(delta.id, target->name, target->temple_position);
      }
    } else {
      map->removeTown(delta.id);
    }
  }
  for (const auto &delta : waypoints) {
    const auto &target = isUndo ? delta.before : delta.after;
    if (!target.has_value()) {
      const auto *existing = map->getWaypointByName(delta.name);
      if (existing && existing->name == delta.name) {
        map->removeWaypointByName(delta.name);
      }
    }
  }
  for (const auto &delta : waypoints) {
    const auto &target = isUndo ? delta.before : delta.after;
    if (target.has_value()) map->upsertWaypoint(delta.name, *target);
  }
  for (const auto &delta : houses) {
    const auto &target = isUndo ? delta.before : delta.after;
    if (!target.has_value()) map->removeHouse(delta.house_id);
  }
}

} // namespace

HistoryEntry::HistoryEntry(const std::string &description, ActionType type)
    : description_(description), type_(type) {}

void HistoryEntry::reserveTiles(size_t count) {
  records_.reserve(records_.size() + count);
  before_arena_.raw.reserve(before_arena_.raw.size() + count * 96u);
  after_arena_.raw.reserve(after_arena_.raw.size() + count * 96u);
}

void HistoryEntry::addTileDelta(const Position &pos,
                                std::span<const uint8_t> beforeBytes,
                                std::span<const uint8_t> afterBytes) {
  const uint32_t b_off = static_cast<uint32_t>(before_arena_.raw.size());
  const uint32_t b_sz = static_cast<uint32_t>(beforeBytes.size());
  if (b_sz > 0u) {
    before_arena_.raw.insert(before_arena_.raw.end(), beforeBytes.begin(),
                             beforeBytes.end());
  }
  const uint32_t a_off = static_cast<uint32_t>(after_arena_.raw.size());
  const uint32_t a_sz = static_cast<uint32_t>(afterBytes.size());
  if (a_sz > 0u) {
    after_arena_.raw.insert(after_arena_.raw.end(), afterBytes.begin(),
                            afterBytes.end());
  }
  records_.push_back(TileDeltaRecord{pos, b_off, b_sz, a_off, a_sz});
}

void HistoryEntry::addWaypointDelta(WaypointDelta delta) {
  waypoint_deltas_.push_back(std::move(delta));
}
void HistoryEntry::addTownDelta(TownDelta delta) {
  town_deltas_.push_back(std::move(delta));
}
void HistoryEntry::addHouseExitDelta(HouseExitDelta delta) {
  house_exit_deltas_.push_back(std::move(delta));
}
void HistoryEntry::addHouseLifecycleDelta(HouseLifecycleDelta delta) {
  house_lifecycle_deltas_.push_back(std::move(delta));
}
void HistoryEntry::addZoneDelta(std::unique_ptr<IZoneDelta> delta) {
  if (delta && delta->changed()) zone_deltas_.push_back(std::move(delta));
}
void HistoryEntry::setMapPropertiesDelta(MapPropertiesDelta delta) {
  if (delta.changed()) map_properties_delta_ = std::move(delta);
}
void HistoryEntry::setMapSizeDelta(MapSizeDelta delta) {
  if (delta.changed()) map_size_delta_ = delta;
}

void HistoryEntry::compressArena(BlockArena &arena, bool isBefore,
                                 std::vector<uint8_t> &lz4Scratch) {
  arena.blocks.clear();
  if (records_.empty()) {
    arena.raw.clear();
    arena.raw.shrink_to_fit();
    return;
  }

  std::vector<uint8_t> blockRaw;
  blockRaw.reserve(std::min(arena.raw.size(), kBlockTargetBytes));
  size_t idx = 0u;
  while (idx < records_.size()) {
    const uint32_t first = static_cast<uint32_t>(idx);
    uint32_t count = 0u;
    blockRaw.clear();
    while (idx < records_.size()) {
      const auto &rec = records_[idx];
      const uint32_t off = isBefore ? rec.before_offset : rec.after_offset;
      const uint32_t sz = isBefore ? rec.before_size : rec.after_size;
      if (count > 0u && blockRaw.size() + sz > kBlockTargetBytes) {
        break;
      }
      if (sz > 0u) {
        blockRaw.insert(blockRaw.end(), arena.raw.begin() + off,
                        arena.raw.begin() + off + sz);
      }
      ++count;
      ++idx;
    }

    CompressedBlock blk{};
    blk.first_record = first;
    blk.record_count = count;
    blk.uncompressed_size = static_cast<uint32_t>(blockRaw.size());
    if (blockRaw.size() > 64u) {
      auto compressed =
          TileSnapshotCodec::compressWithScratch(blockRaw, lz4Scratch);
      if (!compressed.empty() && compressed.size() < blockRaw.size()) {
        blk.data = std::move(compressed);
        blk.compressed = true;
      } else {
        blk.data = blockRaw;
        blk.compressed = false;
      }
    } else if (!blockRaw.empty()) {
      blk.data = blockRaw;
      blk.compressed = false;
    }
    arena.blocks.push_back(std::move(blk));
  }

  arena.raw.clear();
  arena.raw.shrink_to_fit();
}

void HistoryEntry::compress() {
  if (compressed_) return;
  std::vector<uint8_t> lz4Scratch;
  compressArena(before_arena_, true, lz4Scratch);
  compressArena(after_arena_, false, lz4Scratch);
  compressed_ = true;
}

void HistoryEntry::restoreSerializedTile(ChunkedMap *map, const Position &pos,
                                         std::span<const uint8_t> bytes,
                                         const ItemDefinitionStore *itemStore) {
  if (!map) return;
  auto tile = TileSnapshot::restoreFromBytes(bytes);
  const Tile *existing = map->getTile(pos);
  const uint32_t oldHouseId = existing ? existing->getHouseId() : 0u;
  const uint32_t newHouseId = tile ? tile->getHouseId() : 0u;

  if (tile) {
    if (itemStore) {
      if (tile->hasGround()) {
        resolveItemTypesRecursive(tile->getGround(), itemStore);
      }
      for (size_t j = 0; j < tile->getItemCount(); ++j) {
        resolveItemTypesRecursive(tile->getItem(j), itemStore);
      }
    }
    map->setTile(pos, std::move(tile));
  } else {
    map->removeTile(pos);
  }

  if (oldHouseId != newHouseId) {
    if (oldHouseId != 0u) map->removeHouseTile(oldHouseId, pos);
    if (newHouseId != 0u) map->addHouseTile(newHouseId, pos);
  }
}

void HistoryEntry::applyArena(ChunkedMap *map, const BlockArena &arena,
                              bool isBefore,
                              const ItemDefinitionStore *itemStore) const {
  if (!map || records_.empty()) return;

  for (const auto &blk : arena.blocks) {
    std::vector<uint8_t> decompressed;
    const uint8_t *base = nullptr;
    if (blk.uncompressed_size > 0u) {
      if (blk.compressed) {
        decompressed =
            TileSnapshotCodec::decompress(blk.data, blk.uncompressed_size);
        base = decompressed.data();
      } else {
        base = blk.data.data();
      }
    }

    size_t cursor = 0u;
    for (uint32_t i = 0u; i < blk.record_count; ++i) {
      const auto &rec = records_[blk.first_record + i];
      const uint32_t sz = isBefore ? rec.before_size : rec.after_size;
      const std::span<const uint8_t> bytes =
          (sz > 0u && base != nullptr)
              ? std::span<const uint8_t>(base + cursor, sz)
              : std::span<const uint8_t>{};
      cursor += sz;
      restoreSerializedTile(map, rec.position, bytes, itemStore);
    }
  }

  map->markChanged();
}

void HistoryEntry::applyMetadataUndoBeforeTiles(ChunkedMap *map) const {
  applyMetadataBeforeTiles(map, house_lifecycle_deltas_, true);
}

void HistoryEntry::applyMetadataUndoAfterTiles(ChunkedMap *map) const {
  applyMetadataAfterTiles(map, house_exit_deltas_, town_deltas_,
                          waypoint_deltas_, house_lifecycle_deltas_, true);
  IZoneStore *store_before = map ? map->getZoneStore() : nullptr;
  if (map && store_before) {
    for (const auto &delta : zone_deltas_) {
      if (delta && delta->systemId() == store_before->systemId()) {
        delta->applyUndo(*store_before);
        map->markChanged();
      }
    }
  }
  if (map && map_properties_delta_.has_value()) {
    applyMapPropertiesSnapshot(map, map_properties_delta_->before);
  }
  if (map && map_size_delta_.has_value()) {
    map->setSize(map_size_delta_->before_width, map_size_delta_->before_height);
  }
  IZoneStore *store_after = map ? map->getZoneStore() : nullptr;
  if (map && store_after && store_after != store_before) {
    for (const auto &delta : zone_deltas_) {
      if (delta && delta->systemId() == store_after->systemId()) {
        delta->applyUndo(*store_after);
        map->markChanged();
      }
    }
  }
}

void HistoryEntry::undo(ChunkedMap *map, const ItemDefinitionStore *itemStore,
                        Selection::ISelectionSnapshotProvider *selection) {
  applyMetadataUndoBeforeTiles(map);
  applyArena(map, before_arena_, true, itemStore);
  applyMetadataUndoAfterTiles(map);
  if (selection && selection_before_.has_value()) {
    selection->restoreSnapshot(*selection_before_);
  }
}

void HistoryEntry::redo(ChunkedMap *map, const ItemDefinitionStore *itemStore,
                        Selection::ISelectionSnapshotProvider *selection) {
  applyMetadataBeforeTiles(map, house_lifecycle_deltas_, false);
  applyArena(map, after_arena_, false, itemStore);
  applyMetadataAfterTiles(map, house_exit_deltas_, town_deltas_,
                          waypoint_deltas_, house_lifecycle_deltas_, false);
  if (map && map_properties_delta_.has_value()) {
    applyMapPropertiesSnapshot(map, map_properties_delta_->after);
  }
  if (map && map_size_delta_.has_value()) {
    map->setSize(map_size_delta_->after_width, map_size_delta_->after_height);
  }
  if (map && map->getZoneStore()) {
    auto *store = map->getZoneStore();
    for (const auto &delta : zone_deltas_) {
      if (delta && delta->systemId() == store->systemId()) {
        delta->applyRedo(*store);
        map->markChanged();
      }
    }
  }
  if (selection && selection_after_.has_value()) {
    selection->restoreSnapshot(*selection_after_);
  }
}

std::vector<Position> HistoryEntry::getAffectedPositions() const {
  std::vector<Position> positions;
  positions.reserve(records_.size() + house_exit_deltas_.size() * 2u);
  for (const auto &rec : records_) positions.push_back(rec.position);
  for (const auto &d : house_exit_deltas_) {
    if (d.before.x > 0 && d.before.y > 0) positions.push_back(d.before);
    if (d.after.x > 0 && d.after.y > 0 && d.after != d.before) {
      positions.push_back(d.after);
    }
  }
  for (const auto &d : zone_deltas_) {
    if (d) d->appendAffectedPositions(positions);
  }
  return positions;
}

size_t HistoryEntry::memsize() const {
  size_t size = sizeof(*this) + description_.capacity();
  size += records_.capacity() * sizeof(TileDeltaRecord);
  auto addArenaMem = [&size](const BlockArena &a) {
    size += a.raw.capacity();
    size += a.blocks.capacity() * sizeof(CompressedBlock);
    for (const auto &b : a.blocks) size += b.data.capacity();
  };
  addArenaMem(before_arena_);
  addArenaMem(after_arena_);
  for (const auto &d : waypoint_deltas_) size += d.memsize();
  for (const auto &d : town_deltas_) size += d.memsize();
  for (const auto &d : house_exit_deltas_) size += d.memsize();
  for (const auto &d : house_lifecycle_deltas_) size += d.memsize();
  for (const auto &d : zone_deltas_) {
    if (d) size += d->memsize();
  }
  if (map_properties_delta_.has_value()) {
    size += map_properties_delta_->memsize();
  }
  if (map_size_delta_.has_value()) {
    size += map_size_delta_->memsize();
  }
  return size;
}

} // namespace MapEditor::Domain::History
