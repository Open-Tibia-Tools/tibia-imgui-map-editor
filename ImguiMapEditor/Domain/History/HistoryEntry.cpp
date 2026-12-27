#include "HistoryEntry.h"
#include "../Item.h"
#include "../ItemDefinitionStore.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Domain::History {

HistoryEntry::HistoryEntry(const std::string& description, ActionType type)
    : description_(description)
    , type_(type) {
}

void HistoryEntry::reserveTiles(size_t count) {
    beforeSnapshots_.reserve(beforeSnapshots_.size() + count);
    afterSnapshots_.reserve(afterSnapshots_.size() + count);
}

void HistoryEntry::addBeforeSnapshot(TileSnapshot snapshot) {
    beforeSnapshots_.push_back(std::move(snapshot));
}

void HistoryEntry::addAfterSnapshot(TileSnapshot snapshot) {
    afterSnapshots_.push_back(std::move(snapshot));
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
    if (delta && delta->changed()) {
        zone_deltas_.push_back(std::move(delta));
    }
}

void HistoryEntry::setMapPropertiesDelta(MapPropertiesDelta delta) {
    if (delta.changed()) {
        map_properties_delta_ = std::move(delta);
    }
}

void HistoryEntry::compress(bool enable) {
    if (!enable || compressed_) return;
    
    std::vector<uint8_t> lz4Scratch;

    // Compress BEFORE snapshots
    beforeOriginalSizes_.reserve(beforeSnapshots_.size());
    for (auto& snapshot : beforeSnapshots_) {
        size_t original_size = snapshot.data().size();
        beforeOriginalSizes_.push_back(original_size);
        
        if (original_size > 64) {  // Only compress if worth it
            auto compressed =
                TileSnapshotCodec::compressWithScratch(snapshot.data(), lz4Scratch);
            snapshot.setData(std::move(compressed));
        }
    }
    
    // Compress AFTER snapshots
    afterOriginalSizes_.reserve(afterSnapshots_.size());
    for (auto& snapshot : afterSnapshots_) {
        size_t original_size = snapshot.data().size();
        afterOriginalSizes_.push_back(original_size);
        
        if (original_size > 64) {
            auto compressed =
                TileSnapshotCodec::compressWithScratch(snapshot.data(), lz4Scratch);
            snapshot.setData(std::move(compressed));
        }
    }
    
    compressed_ = true;
}

namespace {
void resolveItemTypesRecursive(Item* item, const ItemDefinitionStore* itemStore) {
    if (!item || !itemStore) {
        return;
    }
    if (!item->getType()) {
        const ItemType* type = itemStore->getItemTypeByServerId(item->getServerId());
        item->setType(type);
    }
    if (item->isContainer()) {
        for (const auto& child : item->getContainerItems()) {
            resolveItemTypesRecursive(child.get(), itemStore);
        }
    }
}

void applyHouseSnapshot(ChunkedMap* map, const HouseSnapshot& snap) {
    if (!map) return;
    House* house = map->getHouse(snap.id);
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
    house->beds = snap.beds;
    map->markChanged();
}

void applyMapPropertiesSnapshot(ChunkedMap* map,
                                const MapPropertiesSnapshot& snap) {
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

void applyMetadataBeforeTiles(ChunkedMap* map,
                              const std::vector<HouseLifecycleDelta>& houses,
                              bool isUndo) {
    if (!map) return;
    for (const auto& delta : houses) {
        const auto& target = isUndo ? delta.before : delta.after;
        if (target.has_value()) {
            applyHouseSnapshot(map, *target);
        }
    }
}

void applyMetadataAfterTiles(ChunkedMap* map,
                             const std::vector<HouseExitDelta>& houseExits,
                             const std::vector<TownDelta>& towns,
                             const std::vector<WaypointDelta>& waypoints,
                             const std::vector<HouseLifecycleDelta>& houses,
                             bool isUndo) {
    if (!map) return;
    for (const auto& delta : houseExits) {
        if (House* house = map->getHouse(delta.house_id)) {
            house->entry_position = isUndo ? delta.before : delta.after;
            map->markChanged();
        }
    }
    for (const auto& delta : towns) {
        const auto& target = isUndo ? delta.before : delta.after;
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
    // Pass 1: removals first so case-only renames never delete the target name.
    for (const auto& delta : waypoints) {
        const auto& target = isUndo ? delta.before : delta.after;
        if (!target.has_value()) {
            const auto* existing = map->getWaypointByName(delta.name);
            if (existing && existing->name == delta.name) {
                map->removeWaypointByName(delta.name);
            }
        }
    }
    // Pass 2: upserts.
    for (const auto& delta : waypoints) {
        const auto& target = isUndo ? delta.before : delta.after;
        if (target.has_value()) {
            map->upsertWaypoint(delta.name, *target);
        }
    }
    for (const auto& delta : houses) {
        const auto& target = isUndo ? delta.before : delta.after;
        if (!target.has_value()) {
            map->removeHouse(delta.house_id);
        }
    }
}
} // namespace

void HistoryEntry::applySnapshots(ChunkedMap* map, 
                                   const std::vector<TileSnapshot>& snapshots,
                                   const std::vector<size_t>& originalSizes,
                                   const ItemDefinitionStore* itemStore) {
    for (size_t i = 0; i < snapshots.size(); ++i) {
        TileSnapshot snapshot = snapshots[i];  // Copy for decompression
        
        // Decompress if needed
        if (compressed_ && i < originalSizes.size() && originalSizes[i] > 64) {
            auto decompressed = TileSnapshotCodec::decompress(
                snapshot.data(), originalSizes[i]);
            snapshot.setData(std::move(decompressed));
        }
        
        // Restore tile
        auto tile = snapshot.restore();
        const Position& pos = snapshot.getPosition();
        const Tile* existing = map->getTile(pos);
        const uint32_t oldHouseId = existing ? existing->getHouseId() : 0u;
        const uint32_t newHouseId = tile ? tile->getHouseId() : 0u;
        
        if (tile) {
            // CRITICAL: Resolve ItemTypes for all items in this tile
            // Without this, items won't render and ground detection fails
            if (itemStore) {
                // Resolve ground item type
                if (tile->hasGround()) {
                    resolveItemTypesRecursive(tile->getGround(), itemStore);
                }
                
                // Resolve stacked items types using getItem(index) for non-const access
                for (size_t j = 0; j < tile->getItemCount(); ++j) {
                    resolveItemTypesRecursive(tile->getItem(j), itemStore);
                }
            }
            
            // Replace tile in map
            map->setTile(pos, std::move(tile));
        } else {
            // Remove tile (snapshot was empty)
            map->removeTile(pos);
        }

        if (oldHouseId != newHouseId) {
            if (oldHouseId != 0) {
                map->removeHouseTile(oldHouseId, pos);
            }
            if (newHouseId != 0) {
                map->addHouseTile(newHouseId, pos);
            }
        }
    }
    if (!snapshots.empty() && map) {
        map->markChanged();
    }
}

void HistoryEntry::undo(ChunkedMap* map, const ItemDefinitionStore* itemStore,
                        Selection::ISelectionSnapshotProvider* selection) {
    applyMetadataBeforeTiles(map, house_lifecycle_deltas_, true);
    applySnapshots(map, beforeSnapshots_, beforeOriginalSizes_, itemStore);
    applyMetadataAfterTiles(map, house_exit_deltas_, town_deltas_,
                            waypoint_deltas_, house_lifecycle_deltas_, true);
    if (map && map_properties_delta_.has_value()) {
        applyMapPropertiesSnapshot(map, map_properties_delta_->before);
    }
    if (map && map->getZoneStore()) {
        auto* store = map->getZoneStore();
        for (const auto& delta : zone_deltas_) {
            if (delta && delta->systemId() == store->systemId()) {
                delta->applyUndo(*store);
                map->markChanged();
            }
        }
    }
    
    // Restore selection state if captured
    if (selection && selection_before_.has_value()) {
        selection->restoreSnapshot(*selection_before_);
    }
}

void HistoryEntry::redo(ChunkedMap* map, const ItemDefinitionStore* itemStore,
                        Selection::ISelectionSnapshotProvider* selection) {
    applyMetadataBeforeTiles(map, house_lifecycle_deltas_, false);
    applySnapshots(map, afterSnapshots_, afterOriginalSizes_, itemStore);
    applyMetadataAfterTiles(map, house_exit_deltas_, town_deltas_,
                            waypoint_deltas_, house_lifecycle_deltas_, false);
    if (map && map_properties_delta_.has_value()) {
        applyMapPropertiesSnapshot(map, map_properties_delta_->after);
    }
    if (map && map->getZoneStore()) {
        auto* store = map->getZoneStore();
        for (const auto& delta : zone_deltas_) {
            if (delta && delta->systemId() == store->systemId()) {
                delta->applyRedo(*store);
                map->markChanged();
            }
        }
    }
    
    // Restore selection state if captured
    if (selection && selection_after_.has_value()) {
        selection->restoreSnapshot(*selection_after_);
    }
}

std::vector<Position> HistoryEntry::getAffectedPositions() const {
    std::vector<Position> positions;
    positions.reserve(beforeSnapshots_.size() + house_exit_deltas_.size() * 2);
    for (const auto& s : beforeSnapshots_) {
        positions.push_back(s.getPosition());
    }
    for (const auto& d : house_exit_deltas_) {
        if (d.before.x > 0 && d.before.y > 0) {
            positions.push_back(d.before);
        }
        if (d.after.x > 0 && d.after.y > 0 && d.after != d.before) {
            positions.push_back(d.after);
        }
    }
    for (const auto& d : zone_deltas_) {
        if (d) {
            d->appendAffectedPositions(positions);
        }
    }
    return positions;
}

size_t HistoryEntry::memsize() const {
    size_t size = sizeof(*this);
    size += description_.capacity();
    
    for (const auto& s : beforeSnapshots_) {
        size += s.memsize();
    }
    for (const auto& s : afterSnapshots_) {
        size += s.memsize();
    }
    
    size += beforeOriginalSizes_.capacity() * sizeof(size_t);
    size += afterOriginalSizes_.capacity() * sizeof(size_t);
    for (const auto& d : waypoint_deltas_) size += d.memsize();
    for (const auto& d : town_deltas_) size += d.memsize();
    for (const auto& d : house_exit_deltas_) size += d.memsize();
    for (const auto& d : house_lifecycle_deltas_) size += d.memsize();
    for (const auto& d : zone_deltas_) {
        if (d) size += d->memsize();
    }
    if (map_properties_delta_.has_value()) {
        size += map_properties_delta_->memsize();
    }
    
    return size;
}

} // namespace MapEditor::Domain::History
