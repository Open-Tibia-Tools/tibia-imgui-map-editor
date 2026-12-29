#include "HistoryManager.h"
#include <array>
#include <bit>
#include <cstring>
#include <spdlog/spdlog.h>

namespace MapEditor::Domain::History {

namespace {

constexpr size_t kMaxRetainedArenaBytes = 32u * 1024u * 1024u;
constexpr size_t kMaxRetainedLookupSlots = 16384u;

HouseSnapshot snapshotHouse(const House &house) {
  return HouseSnapshot{
      .id = house.id,
      .name = house.name,
      .entry_position = house.entry_position,
      .rent = house.rent,
      .town_id = house.town_id,
      .is_guildhall = house.is_guildhall,
      .client_id = house.client_id,
      .beds = house.beds,
  };
}

MapPropertiesSnapshot snapshotMapProperties(const ChunkedMap &map) {
  const auto &version = map.getVersion();
  return MapPropertiesSnapshot{
      .descriptions = map.getDescriptions(),
      .house_file = map.getHouseFile(),
      .spawn_file = map.getSpawnFile(),
      .monster_file = map.getMonsterFile(),
      .npc_file = map.getNpcFile(),
      .zone_file = map.getZoneFile(),
      .waypoint_file = map.getWaypointFile(),
      .format_profile = map.getFormatProfile(),
      .items_major_version = version.items_major_version,
      .items_minor_version = version.items_minor_version,
  };
}

} // namespace

HistoryManager::HistoryManager(const HistoryConfig &config) : buffer_(config) {}

void HistoryManager::beginOperation(
    const std::string &description, ActionType type,
    Selection::ISelectionSnapshotProvider *selection) {
  if (operation_active_) {
    spdlog::warn("[History] beginOperation called while operation already "
                 "active, canceling previous");
    cancelOperation();
  }

  operation_active_ = true;
  current_description_ = description;
  current_type_ = type;
  pending_recorded_mask_.clear();
  pending_visual_hash_pages_.clear();
  pending_visual_hash_chunks_.clear();
  pending_before_arena_.clear();
  pending_before_records_.clear();
  pending_before_lookup_.clear();
  pending_lookup_indexed_count_ = 0u;
  before_waypoints_.clear();
  before_towns_.clear();
  before_house_exits_.clear();
  before_houses_.clear();
  before_map_properties_.reset();
  recording_zone_store_ = nullptr;
  pending_zone_deltas_.clear();

  if (selection) {
    selection_before_ = selection->createSnapshot();
  } else {
    selection_before_.reset();
  }

  spdlog::debug("[History] Begin operation: {}", description);
}

void HistoryManager::reserveTiles(size_t count) {
  if (!operation_active_ || count == 0u) return;
  pending_before_records_.reserve(pending_before_records_.size() + count);
  pending_before_arena_.reserve(pending_before_arena_.size() + count * 128u);
}

void HistoryManager::storePendingVisualHash(const Position &pos,
                                            uint64_t hash) {
  const int32_t cx = floorDivChunk(pos.x);
  const int32_t cy = floorDivChunk(pos.y);
  const uint64_t ckey = packChunkKey(cx, cy, pos.z);
  uint32_t *pageIdx = pending_visual_hash_chunks_.find(ckey);
  uint32_t page = 0u;
  if (pageIdx) {
    page = *pageIdx;
  } else {
    page = static_cast<uint32_t>(pending_visual_hash_pages_.size());
    pending_visual_hash_pages_.emplace_back();
    pending_visual_hash_chunks_[ckey] = page;
  }
  const int lx = pos.x - cx * Chunk::SIZE;
  const int ly = pos.y - cy * Chunk::SIZE;
  pending_visual_hash_pages_[page]
      .hashes[static_cast<size_t>(ly * Chunk::SIZE + lx)] = hash;
}

std::optional<uint64_t> HistoryManager::findPendingBeforeVisualHash(
    const Position &pos) const noexcept {
  if (!operation_active_ || !pending_recorded_mask_.contains(pos)) {
    return std::nullopt;
  }
  const int32_t cx = floorDivChunk(pos.x);
  const int32_t cy = floorDivChunk(pos.y);
  const uint32_t *pageIdx =
      pending_visual_hash_chunks_.find(packChunkKey(cx, cy, pos.z));
  if (!pageIdx) return std::nullopt;
  const int lx = pos.x - cx * Chunk::SIZE;
  const int ly = pos.y - cy * Chunk::SIZE;
  return pending_visual_hash_pages_[*pageIdx]
      .hashes[static_cast<size_t>(ly * Chunk::SIZE + lx)];
}

void HistoryManager::recordTileBefore(const Position &pos, const Tile *tile) {
  if (!operation_active_) {
    spdlog::warn("[History] recordTileBefore called without active operation");
    return;
  }
  if (!pending_recorded_mask_.set(pos)) {
    return;
  }
  storePendingVisualHash(pos, TileSnapshot::computeVisualContentHash(tile));

  const uint32_t offset = static_cast<uint32_t>(pending_before_arena_.size());
  TileSnapshot::captureInto(tile, pos, pending_before_arena_);
  const uint32_t size =
      static_cast<uint32_t>(pending_before_arena_.size()) - offset;
  pending_before_records_.push_back(PendingBeforeRecord{pos, offset, size});
}

void HistoryManager::recordTilesBefore(const ChunkedMap &map,
                                       const ChunkTileMask &mask) {
  if (!operation_active_ || mask.empty()) return;
  mask.forEachChunk([&](const ChunkCoord &coord, const ChunkBitmask32 &bits) {
    if (bits.count == 0u) return;
    std::array<uint32_t, 32> already_rows{};
    if (const ChunkBitmask32 *already = pending_recorded_mask_.findChunk(coord)) {
      if (already->isFull()) return;
      already_rows = already->rows;
    }

    const Chunk *chunk = map.getChunk(coord.x, coord.y, coord.z);
    const int32_t base_x = coord.x * Chunk::SIZE;
    const int32_t base_y = coord.y * Chunk::SIZE;
    for (int ly = 0; ly < Chunk::SIZE; ++ly) {
      uint32_t fresh = bits.rows[static_cast<size_t>(ly)] &
                       ~already_rows[static_cast<size_t>(ly)];
      while (fresh != 0u) {
        const int lx = std::countr_zero(fresh);
        fresh &= (fresh - 1u);
        const Position pos{base_x + lx, base_y + ly, coord.z};
        const Tile *tile = chunk ? chunk->getTileUnsafe(lx, ly) : nullptr;
        recordTileBefore(pos, tile);
      }
    }
  });
}

void HistoryManager::recordTileAndNeighborsBefore(ChunkedMap *map,
                                                  const Position &pos) {
  if (!operation_active_ || !map) return;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      const Position neighborPos(pos.x + dx, pos.y + dy, pos.z);
      recordTileBefore(neighborPos, map->getTile(neighborPos));
    }
  }
}

void HistoryManager::recordWaypointBefore(ChunkedMap *map,
                                          const std::string &name) {
  if (!operation_active_ || !map || name.empty()) return;
  if (before_waypoints_.contains(name)) return;
  const auto *wp = map->getWaypointByName(name);
  const bool exact_match = (wp != nullptr && wp->name == name);
  before_waypoints_.emplace(
      name, exact_match ? std::optional<Position>(wp->position) : std::nullopt);
}

void HistoryManager::recordTownBefore(ChunkedMap *map, uint32_t townId) {
  if (!operation_active_ || !map || townId == 0u) return;
  if (before_towns_.contains(townId)) return;
  const auto *town = map->getTown(townId);
  before_towns_.emplace(
      townId,
      town ? std::optional<TownState>(TownState{town->name, town->temple_position})
           : std::nullopt);
}

void HistoryManager::recordHouseExitBefore(ChunkedMap *map, uint32_t houseId) {
  if (!operation_active_ || !map || houseId == 0u) return;
  if (before_house_exits_.contains(houseId)) return;
  if (const auto *house = map->getHouse(houseId)) {
    before_house_exits_.emplace(houseId, house->entry_position);
  }
}

void HistoryManager::recordHouseBefore(ChunkedMap *map, uint32_t houseId) {
  if (!operation_active_ || !map || houseId == 0u) return;
  if (before_houses_.contains(houseId)) return;
  const auto *house = map->getHouse(houseId);
  before_houses_.emplace(
      houseId,
      house ? std::optional<HouseSnapshot>(snapshotHouse(*house)) : std::nullopt);
}

void HistoryManager::recordMapPropertiesBefore(const ChunkedMap *map) {
  if (!operation_active_ || !map || before_map_properties_.has_value()) return;
  before_map_properties_ = snapshotMapProperties(*map);
}

void HistoryManager::recordZonePositionBefore(ChunkedMap *map,
                                              const Position &pos) {
  recordZonePositionsBefore(map, std::span{&pos, 1});
}

void HistoryManager::recordZonePositionsBefore(
    ChunkedMap *map, std::span<const Position> positions) {
  if (!operation_active_ || !map || positions.empty()) return;
  auto *store = map->getZoneStore();
  if (!store) return;
  if (recording_zone_store_ != store) {
    if (recording_zone_store_) recording_zone_store_->cancelHistoryRecording();
    recording_zone_store_ = store;
    recording_zone_store_->beginHistoryRecording();
  }
  recording_zone_store_->recordPositionsBefore(positions);
}

void HistoryManager::recordZoneMetadataBefore(ChunkedMap *map) {
  if (!operation_active_ || !map) return;
  auto *store = map->getZoneStore();
  if (!store) return;
  if (recording_zone_store_ != store) {
    if (recording_zone_store_) recording_zone_store_->cancelHistoryRecording();
    recording_zone_store_ = store;
    recording_zone_store_->beginHistoryRecording();
  }
  recording_zone_store_->recordMetadataBefore();
}

void HistoryManager::addZoneDelta(std::unique_ptr<IZoneDelta> delta) {
  if (!operation_active_ || !delta || !delta->changed()) return;
  pending_zone_deltas_.push_back(std::move(delta));
}

void HistoryManager::appendPendingMetadataDeltas(
    HistoryEntry &entry, ChunkedMap *map,
    Selection::ISelectionSnapshotProvider *selection) {
  for (const auto &[name, beforePos] : before_waypoints_) {
    const auto *wp = map ? map->getWaypointByName(name) : nullptr;
    const bool exact_match = (wp != nullptr && wp->name == name);
    WaypointDelta delta{
        name, beforePos,
        exact_match ? std::optional<Position>(wp->position) : std::nullopt};
    if (delta.changed()) entry.addWaypointDelta(std::move(delta));
  }
  for (const auto &[townId, beforeTown] : before_towns_) {
    const auto *town = map ? map->getTown(townId) : nullptr;
    TownDelta delta{
        townId, beforeTown,
        town ? std::optional<TownState>(TownState{town->name, town->temple_position})
             : std::nullopt};
    if (delta.changed()) entry.addTownDelta(std::move(delta));
  }
  for (const auto &[houseId, beforeExit] : before_house_exits_) {
    if (const auto *house = map ? map->getHouse(houseId) : nullptr) {
      HouseExitDelta delta{houseId, beforeExit, house->entry_position};
      if (delta.changed()) entry.addHouseExitDelta(delta);
    }
  }
  for (const auto &[houseId, beforeHouse] : before_houses_) {
    const auto *house = map ? map->getHouse(houseId) : nullptr;
    HouseLifecycleDelta delta{
        houseId, beforeHouse,
        house ? std::optional<HouseSnapshot>(snapshotHouse(*house))
              : std::nullopt};
    if (delta.changed()) entry.addHouseLifecycleDelta(std::move(delta));
  }
  if (before_map_properties_.has_value() && map) {
    MapPropertiesDelta delta{*before_map_properties_, snapshotMapProperties(*map)};
    if (delta.changed()) entry.setMapPropertiesDelta(std::move(delta));
  }

  if (recording_zone_store_) {
    if (map && map->getZoneStore() == recording_zone_store_) {
      if (auto delta = recording_zone_store_->finishHistoryRecording()) {
        entry.addZoneDelta(std::move(delta));
      }
    } else {
      recording_zone_store_->cancelHistoryRecording();
    }
    recording_zone_store_ = nullptr;
  }
  for (auto &delta : pending_zone_deltas_) {
    entry.addZoneDelta(std::move(delta));
  }
  pending_zone_deltas_.clear();

  if (selection_before_.has_value()) {
    entry.setSelectionBefore(*selection_before_);
    if (selection) entry.setSelectionAfter(selection->createSnapshot());
  }
}

std::unique_ptr<HistoryEntry> HistoryManager::buildPendingEntry(
    ChunkedMap *map, Selection::ISelectionSnapshotProvider *selection) {
  auto entry =
      std::make_unique<HistoryEntry>(current_description_, current_type_);
  entry->reserveTiles(pending_before_records_.size());

  if (map && !pending_before_records_.empty()) {
    std::vector<uint8_t> after_scratch;
    after_scratch.reserve(256u);
    for (const auto &rec : pending_before_records_) {
      const Tile *current_tile = map->getTile(rec.pos);
      TileSnapshot::captureRaw(current_tile, rec.pos, after_scratch);
      const std::span<const uint8_t> before_span =
          (rec.size > 0u)
              ? std::span<const uint8_t>(
                    pending_before_arena_.data() + rec.offset, rec.size)
              : std::span<const uint8_t>{};
      const bool identical =
          before_span.size() == after_scratch.size() &&
          (before_span.empty() ||
           std::memcmp(before_span.data(), after_scratch.data(),
                       before_span.size()) == 0);
      if (!identical) {
        entry->addTileDelta(rec.pos, before_span, after_scratch);
      }
    }
  }

  appendPendingMetadataDeltas(*entry, map, selection);
  return entry;
}

void HistoryManager::clearPendingOperationState() {
  if (recording_zone_store_) {
    recording_zone_store_->cancelHistoryRecording();
    recording_zone_store_ = nullptr;
  }
  operation_active_ = false;
  pending_recorded_mask_.clear();
  pending_visual_hash_pages_.clear();
  pending_visual_hash_chunks_.clear();
  pending_before_records_.clear();
  pending_before_arena_.clear();
  if (pending_before_arena_.capacity() > kMaxRetainedArenaBytes) {
    pending_before_arena_.shrink_to_fit();
  }
  if (pending_before_lookup_.capacity() > kMaxRetainedLookupSlots) {
    pending_before_lookup_.resetAndRelease();
  } else {
    pending_before_lookup_.clear();
  }
  pending_lookup_indexed_count_ = 0u;
  before_waypoints_.clear();
  before_towns_.clear();
  before_house_exits_.clear();
  before_houses_.clear();
  before_map_properties_.reset();
  pending_zone_deltas_.clear();
  selection_before_.reset();
}

void HistoryManager::ensurePendingLookupIndexed() const noexcept {
  const size_t total = pending_before_records_.size();
  if (pending_lookup_indexed_count_ >= total) return;
  pending_before_lookup_.reserve(total);
  for (size_t i = pending_lookup_indexed_count_; i < total; ++i) {
    pending_before_lookup_[pending_before_records_[i].pos.pack()] =
        static_cast<uint32_t>(i);
  }
  pending_lookup_indexed_count_ = total;
}

std::optional<std::span<const uint8_t>>
HistoryManager::findPendingBeforeBytes(const Position &pos) const noexcept {
  if (!operation_active_ || !pending_recorded_mask_.contains(pos)) {
    return std::nullopt;
  }
  ensurePendingLookupIndexed();
  const uint32_t *idx = pending_before_lookup_.find(pos.pack());
  if (!idx || *idx >= pending_before_records_.size()) {
    return std::nullopt;
  }
  const auto &rec = pending_before_records_[*idx];
  if (rec.size == 0u) {
    return std::span<const uint8_t>{};
  }
  return std::span<const uint8_t>(pending_before_arena_.data() + rec.offset,
                                  rec.size);
}

void HistoryManager::endOperation(
    ChunkedMap *map, Selection::ISelectionSnapshotProvider *selection) {
  if (!operation_active_) {
    spdlog::warn("[History] endOperation called without active operation");
    return;
  }
  auto entry = buildPendingEntry(map, selection);
  clearPendingOperationState();
  if (!entry->hasChanges() && !entry->hasSelectionChange()) return;
  buffer_.push(std::move(entry));
  spdlog::debug("[History] End operation: {}", current_description_);
}

void HistoryManager::cancelOperation() {
  clearPendingOperationState();
  spdlog::debug("[History] Operation canceled");
}

void HistoryManager::rollbackOperation(ChunkedMap *map,
                                       const ItemDefinitionStore *itemStore,
                                       std::vector<Position> *restoredPositions) {
  if (!operation_active_) return;

  HistoryEntry metadataEntry(current_description_, current_type_);
  appendPendingMetadataDeltas(metadataEntry, map, nullptr);

  if (map) {
    metadataEntry.applyMetadataUndoBeforeTiles(map);

    if (restoredPositions) {
      restoredPositions->clear();
      restoredPositions->reserve(pending_before_records_.size());
    }
    for (const auto &rec : pending_before_records_) {
      const std::span<const uint8_t> bytes =
          (rec.size > 0u)
              ? std::span<const uint8_t>(
                    pending_before_arena_.data() + rec.offset, rec.size)
              : std::span<const uint8_t>{};
      HistoryEntry::restoreSerializedTile(map, rec.pos, bytes, itemStore);
      if (restoredPositions) restoredPositions->push_back(rec.pos);
    }
    if (!pending_before_records_.empty()) map->markChanged();

    metadataEntry.applyMetadataUndoAfterTiles(map);
    if (restoredPositions) {
      for (const Position &p : metadataEntry.getAffectedPositions()) {
        restoredPositions->push_back(p);
      }
    }
  }

  clearPendingOperationState();
  spdlog::debug("[History] Operation rolled back");
}

std::string HistoryManager::undo(
    ChunkedMap *map, const ItemDefinitionStore *itemStore,
    Selection::ISelectionSnapshotProvider *selection,
    std::vector<Position> *affectedPositions) {
  HistoryEntry *entry = buffer_.moveBack();
  if (!entry) return "";
  std::string desc = entry->getDescription();
  if (affectedPositions) *affectedPositions = entry->getAffectedPositions();
  entry->undo(map, itemStore, selection);
  spdlog::debug("[History] Undo: {}", desc);
  return desc;
}

std::string HistoryManager::redo(
    ChunkedMap *map, const ItemDefinitionStore *itemStore,
    Selection::ISelectionSnapshotProvider *selection,
    std::vector<Position> *affectedPositions) {
  HistoryEntry *entry = buffer_.moveForward();
  if (!entry) return "";
  std::string desc = entry->getDescription();
  if (affectedPositions) *affectedPositions = entry->getAffectedPositions();
  entry->redo(map, itemStore, selection);
  spdlog::debug("[History] Redo: {}", desc);
  return desc;
}

} // namespace MapEditor::Domain::History
