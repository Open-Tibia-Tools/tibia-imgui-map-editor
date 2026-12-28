#include "HistoryManager.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Domain::History {

HistoryManager::HistoryManager(const HistoryConfig& config)
    : buffer_(config) {
}

void HistoryManager::beginOperation(const std::string& description, ActionType type,
                                     Selection::ISelectionSnapshotProvider* selection) {
    if (operation_active_) {
        spdlog::warn("[History] beginOperation called while operation already active, canceling previous");
        cancelOperation();
    }
    
    operation_active_ = true;
    current_description_ = description;
    current_type_ = type;
    before_states_.clear();
    before_waypoints_.clear();
    before_towns_.clear();
    before_house_exits_.clear();
    before_houses_.clear();
    before_map_properties_.reset();
    recording_zone_store_ = nullptr;
    pending_zone_deltas_.clear();
    
    // Capture selection state before operation (if provided)
    if (selection) {
        selection_before_ = selection->createSnapshot();
    } else {
        selection_before_.reset();
    }
    
    spdlog::debug("[History] Begin operation: {}", description);
}

void HistoryManager::reserveTiles(size_t count) {
    if (!operation_active_ || count == 0) {
        return;
    }
    before_states_.reserve(before_states_.size() + count);
}

void HistoryManager::recordTileBefore(const Position& pos, const Tile* tile) {
    if (!operation_active_) {
        spdlog::warn("[History] recordTileBefore called without active operation");
        return;
    }
    
    // Only capture first time for this position (BEFORE state)
    if (before_states_.find(pos) != before_states_.end()) {
        return;  // Already captured
    }
    
    before_states_[pos] = TileSnapshot::capture(tile, pos);
}

void HistoryManager::recordTileAndNeighborsBefore(ChunkedMap* map, const Position& pos) {
    if (!operation_active_ || !map) {
        return;
    }
    
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            Position neighborPos(pos.x + dx, pos.y + dy, pos.z);
            recordTileBefore(neighborPos, map->getTile(neighborPos));
        }
    }
}

namespace {
HouseSnapshot snapshotHouse(const House& house) {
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

MapPropertiesSnapshot snapshotMapProperties(const ChunkedMap& map) {
    const auto& version = map.getVersion();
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

void HistoryManager::recordWaypointBefore(ChunkedMap* map, const std::string& name) {
    if (!operation_active_ || !map || name.empty()) return;
    if (before_waypoints_.contains(name)) return;
    const auto* wp = map->getWaypointByName(name);
    const bool exact_match = (wp != nullptr && wp->name == name);
    before_waypoints_.emplace(name, exact_match ? std::optional<Position>(wp->position) : std::nullopt);
}

void HistoryManager::recordTownBefore(ChunkedMap* map, uint32_t townId) {
    if (!operation_active_ || !map || townId == 0) return;
    if (before_towns_.contains(townId)) return;
    const auto* town = map->getTown(townId);
    before_towns_.emplace(
        townId,
        town ? std::optional<TownState>(TownState{town->name, town->temple_position})
             : std::nullopt);
}

void HistoryManager::recordHouseExitBefore(ChunkedMap* map, uint32_t houseId) {
    if (!operation_active_ || !map || houseId == 0) return;
    if (before_house_exits_.contains(houseId)) return;
    if (const auto* house = map->getHouse(houseId)) {
        before_house_exits_.emplace(houseId, house->entry_position);
    }
}

void HistoryManager::recordHouseBefore(ChunkedMap* map, uint32_t houseId) {
    if (!operation_active_ || !map || houseId == 0) return;
    if (before_houses_.contains(houseId)) return;
    const auto* house = map->getHouse(houseId);
    before_houses_.emplace(
        houseId,
        house ? std::optional<HouseSnapshot>(snapshotHouse(*house)) : std::nullopt);
}

void HistoryManager::recordMapPropertiesBefore(const ChunkedMap* map) {
    if (!operation_active_ || !map || before_map_properties_.has_value()) return;
    before_map_properties_ = snapshotMapProperties(*map);
}

void HistoryManager::recordZonePositionBefore(ChunkedMap* map, const Position& pos) {
    recordZonePositionsBefore(map, std::span{&pos, 1});
}

void HistoryManager::recordZonePositionsBefore(ChunkedMap* map, std::span<const Position> positions) {
    if (!operation_active_ || !map || positions.empty()) return;
    auto* store = map->getZoneStore();
    if (!store) return;
    if (recording_zone_store_ != store) {
        if (recording_zone_store_) {
            recording_zone_store_->cancelHistoryRecording();
        }
        recording_zone_store_ = store;
        recording_zone_store_->beginHistoryRecording();
    }
    recording_zone_store_->recordPositionsBefore(positions);
}

void HistoryManager::recordZoneMetadataBefore(ChunkedMap* map) {
    if (!operation_active_ || !map) return;
    auto* store = map->getZoneStore();
    if (!store) return;
    if (recording_zone_store_ != store) {
        if (recording_zone_store_) {
            recording_zone_store_->cancelHistoryRecording();
        }
        recording_zone_store_ = store;
        recording_zone_store_->beginHistoryRecording();
    }
    recording_zone_store_->recordMetadataBefore();
}

void HistoryManager::addZoneDelta(std::unique_ptr<IZoneDelta> delta) {
    if (!operation_active_ || !delta || !delta->changed()) return;
    pending_zone_deltas_.push_back(std::move(delta));
}

std::unique_ptr<HistoryEntry> HistoryManager::buildPendingEntry(
    ChunkedMap* map, Selection::ISelectionSnapshotProvider* selection) {
    auto entry = std::make_unique<HistoryEntry>(current_description_, current_type_);
    entry->reserveTiles(before_states_.size());

    if (map) {
        for (auto& [pos, before_snapshot] : before_states_) {
            const Tile* current_tile = map->getTile(pos);
            TileSnapshot after_snapshot = TileSnapshot::capture(current_tile, pos);

            if (before_snapshot.data() != after_snapshot.data()) {
                entry->addBeforeSnapshot(std::move(before_snapshot));
                entry->addAfterSnapshot(std::move(after_snapshot));
            }
        }
    }

    for (const auto& [name, beforePos] : before_waypoints_) {
        const auto* wp = map ? map->getWaypointByName(name) : nullptr;
        const bool exact_match = (wp != nullptr && wp->name == name);
        WaypointDelta delta{name, beforePos,
                            exact_match ? std::optional<Position>(wp->position) : std::nullopt};
        if (delta.changed()) {
            entry->addWaypointDelta(std::move(delta));
        }
    }
    for (const auto& [townId, beforeTown] : before_towns_) {
        const auto* town = map ? map->getTown(townId) : nullptr;
        TownDelta delta{
            townId, beforeTown,
            town ? std::optional<TownState>(TownState{town->name, town->temple_position})
                 : std::nullopt};
        if (delta.changed()) {
            entry->addTownDelta(std::move(delta));
        }
    }
    for (const auto& [houseId, beforeExit] : before_house_exits_) {
        if (const auto* house = map ? map->getHouse(houseId) : nullptr) {
            HouseExitDelta delta{houseId, beforeExit, house->entry_position};
            if (delta.changed()) {
                entry->addHouseExitDelta(delta);
            }
        }
    }
    for (const auto& [houseId, beforeHouse] : before_houses_) {
        const auto* house = map ? map->getHouse(houseId) : nullptr;
        HouseLifecycleDelta delta{
            houseId, beforeHouse,
            house ? std::optional<HouseSnapshot>(snapshotHouse(*house)) : std::nullopt};
        if (delta.changed()) {
            entry->addHouseLifecycleDelta(std::move(delta));
        }
    }
    if (before_map_properties_.has_value() && map) {
        MapPropertiesDelta delta{*before_map_properties_, snapshotMapProperties(*map)};
        if (delta.changed()) {
            entry->setMapPropertiesDelta(std::move(delta));
        }
    }

    if (recording_zone_store_) {
        if (map && map->getZoneStore() == recording_zone_store_) {
            if (auto delta = recording_zone_store_->finishHistoryRecording()) {
                entry->addZoneDelta(std::move(delta));
            }
        } else {
            recording_zone_store_->cancelHistoryRecording();
        }
        recording_zone_store_ = nullptr;
    }
    for (auto& delta : pending_zone_deltas_) {
        entry->addZoneDelta(std::move(delta));
    }
    pending_zone_deltas_.clear();

    if (selection_before_.has_value()) {
        entry->setSelectionBefore(*selection_before_);
        if (selection) {
            entry->setSelectionAfter(selection->createSnapshot());
        }
    }

    return entry;
}

void HistoryManager::clearPendingOperationState() {
    if (recording_zone_store_) {
        recording_zone_store_->cancelHistoryRecording();
        recording_zone_store_ = nullptr;
    }
    operation_active_ = false;
    before_states_.clear();
    before_waypoints_.clear();
    before_towns_.clear();
    before_house_exits_.clear();
    before_houses_.clear();
    before_map_properties_.reset();
    pending_zone_deltas_.clear();
    selection_before_.reset();
}

void HistoryManager::endOperation(ChunkedMap* map, Selection::ISelectionSnapshotProvider* selection) {
    if (!operation_active_) {
        spdlog::warn("[History] endOperation called without active operation");
        return;
    }

    auto entry = buildPendingEntry(map, selection);
    clearPendingOperationState();

    if (!entry->hasChanges() && !entry->hasSelectionChange()) {
        return;
    }

    buffer_.push(std::move(entry));
    spdlog::debug("[History] End operation: {}", current_description_);
}

void HistoryManager::cancelOperation() {
    clearPendingOperationState();
    spdlog::debug("[History] Operation canceled");
}

const TileSnapshot*
HistoryManager::findPendingBeforeSnapshot(const Position& pos) const noexcept {
    if (!operation_active_) {
        return nullptr;
    }
    const auto it = before_states_.find(pos);
    return (it != before_states_.end()) ? &it->second : nullptr;
}

void HistoryManager::rollbackOperation(ChunkedMap* map,
                                       const ItemDefinitionStore* itemStore,
                                       std::vector<Position>* restoredPositions) {
    if (!operation_active_) {
        return;
    }
    auto entry = buildPendingEntry(map, nullptr);
    clearPendingOperationState();
    if (map && entry && entry->hasChanges()) {
        if (restoredPositions) {
            *restoredPositions = entry->getAffectedPositions();
        }
        entry->undo(map, itemStore, nullptr);
    }
    spdlog::debug("[History] Operation rolled back");
}

std::string HistoryManager::undo(ChunkedMap* map, const ItemDefinitionStore* itemStore,
                                  Selection::ISelectionSnapshotProvider* selection,
                                  std::vector<Position>* affectedPositions) {
    HistoryEntry* entry = buffer_.moveBack();
    if (!entry) {
        return "";
    }
    
    std::string desc = entry->getDescription();
    if (affectedPositions) {
        *affectedPositions = entry->getAffectedPositions();
    }
    entry->undo(map, itemStore, selection);
    
    spdlog::debug("[History] Undo: {}", desc);
    return desc;
}

std::string HistoryManager::redo(ChunkedMap* map, const ItemDefinitionStore* itemStore,
                                  Selection::ISelectionSnapshotProvider* selection,
                                  std::vector<Position>* affectedPositions) {
    HistoryEntry* entry = buffer_.moveForward();
    if (!entry) {
        return "";
    }
    
    std::string desc = entry->getDescription();
    if (affectedPositions) {
        *affectedPositions = entry->getAffectedPositions();
    }
    entry->redo(map, itemStore, selection);
    
    spdlog::debug("[History] Redo: {}", desc);
    return desc;
}

} // namespace MapEditor::Domain::History
