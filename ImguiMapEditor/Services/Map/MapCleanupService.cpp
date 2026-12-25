#include "MapCleanupService.h"
#include "Core/BrushId.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <vector>

namespace MapEditor {
namespace Services {

CleanupResult MapCleanupService::cleanInvalidItems(
    Domain::ChunkedMap& map,
    const ClientDataService& client_data,
    ProgressCallback on_progress)
{
    CleanupResult result;
    result.total_tiles = map.getTileCount();
    
    if (result.total_tiles == 0) {
        return result;
    }
    
    // We need a mutable iteration since we're modifying tiles
    // ChunkedMap::forEachTile only provides const access to tiles
    // We'll iterate floor by floor using getVisibleChunks on full range
    
    for (int16_t z = Domain::ChunkedMap::FLOOR_MIN; z <= Domain::ChunkedMap::FLOOR_MAX; ++z) {
        map.forEachTileOnFloorMutable(z, [&](Domain::Tile* tile) {
            if (!tile) return;
            
            result.tiles_processed++;
            
            // Check ground item
            if (tile->hasGround()) {
                Domain::Item* ground = tile->getGround();
                if (ground && !client_data.getItemTypeByServerId(ground->getServerId())) {
                    tile->removeGround();
                    result.items_removed++;
                }
            }
            
            // Check stacked items - iterate backwards to safely remove
            const auto& items = tile->getItems();
            for (size_t i = items.size(); i > 0; --i) {
                size_t idx = i - 1;
                if (items[idx] && !client_data.getItemTypeByServerId(items[idx]->getServerId())) {
                    tile->removeItem(idx);
                    result.items_removed++;
                }
            }
            
            // Progress callback
            if (on_progress && result.tiles_processed % 10000 == 0) {
                float progress = static_cast<float>(result.tiles_processed) / 
                                 static_cast<float>(result.total_tiles);
                on_progress(progress);
            }
        });
    }
    
    if (on_progress) {
        on_progress(1.0f);
    }
    
    return result;
}

CleanupResult MapCleanupService::cleanHouseItems(
    Domain::ChunkedMap& map,
    const ClientDataService& client_data,
    ProgressCallback on_progress)
{
    CleanupResult result;
    result.total_tiles = map.getTileCount();
    
    if (result.total_tiles == 0) {
        return result;
    }
    
    for (int16_t z = Domain::ChunkedMap::FLOOR_MIN; z <= Domain::ChunkedMap::FLOOR_MAX; ++z) {
        map.forEachTileOnFloorMutable(z, [&](Domain::Tile* tile) {
            if (!tile) return;
            
            result.tiles_processed++;
            
            // Only process house tiles
            if (!tile->isHouseTile()) {
                return;
            }
            
            // Check stacked items - iterate backwards to safely remove
            const auto& items = tile->getItems();
            for (size_t i = items.size(); i > 0; --i) {
                size_t idx = i - 1;
                const Domain::Item* item = items[idx].get();
                if (!item) continue;
                
                // Get item type to check if moveable
                const Domain::ItemType* item_type = client_data.getItemTypeByServerId(item->getServerId());
                if (item_type && item_type->isMoveable()) {
                    tile->removeItem(idx);
                    result.items_removed++;
                }
            }
            
            // Progress callback
            if (on_progress && result.tiles_processed % 10000 == 0) {
                float progress = static_cast<float>(result.tiles_processed) / 
                                 static_cast<float>(result.total_tiles);
                on_progress(progress);
            }
        });
    }
    
    if (on_progress) {
        on_progress(1.0f);
    }
    
    return result;
}

CleanupResult MapCleanupService::removeItemsById(
    Domain::ChunkedMap& map,
    uint16_t item_id,
    ProgressCallback on_progress)
{
    CleanupResult result;
    result.total_tiles = map.getTileCount();
    
    if (result.total_tiles == 0) {
        return result;
    }
    
    for (int16_t z = Domain::ChunkedMap::FLOOR_MIN; z <= Domain::ChunkedMap::FLOOR_MAX; ++z) {
        map.forEachTileOnFloorMutable(z, [&](Domain::Tile* tile) {
            if (!tile) return;
            
            result.tiles_processed++;
            
            // Check ground item
            if (tile->hasGround()) {
                Domain::Item* ground = tile->getGround();
                if (ground && ground->getServerId() == item_id) {
                    tile->removeGround();
                    result.items_removed++;
                }
            }
            
            // Check stacked items - iterate backwards to safely remove
            const auto& items = tile->getItems();
            for (size_t i = items.size(); i > 0; --i) {
                size_t idx = i - 1;
                if (items[idx] && items[idx]->getServerId() == item_id) {
                    tile->removeItem(idx);
                    result.items_removed++;
                }
            }
            
            // Progress callback
            if (on_progress && result.tiles_processed % 10000 == 0) {
                float progress = static_cast<float>(result.tiles_processed) / 
                                 static_cast<float>(result.total_tiles);
                on_progress(progress);
            }
        });
    }
    
    if (on_progress) {
        on_progress(1.0f);
    }
    
    return result;
}

CleanupResult MapCleanupService::cleanInvalidZones(
    Domain::ChunkedMap& map,
    ProgressCallback on_progress)
{
    CleanupResult result;
    result.total_tiles = map.getTileCount();

    const Domain::TileFlag kSpecialMask =
        Domain::TileFlag::ProtectionZone | Domain::TileFlag::NoPvp |
        Domain::TileFlag::NoLogout | Domain::TileFlag::PvpZone;

    if (result.total_tiles > 0) {
        for (int16_t z = Domain::ChunkedMap::FLOOR_MIN; z <= Domain::ChunkedMap::FLOOR_MAX; ++z) {
            map.forEachTileOnFloorMutable(z, [&](Domain::Tile* tile) {
                if (!tile) return;
                result.tiles_processed++;
                bool tileChanged = false;
                if (tile->hasOpaqueData() && tile->getOpaqueData()->hasContent()) {
                    tile->setOpaqueData(nullptr);
                    result.items_removed++;
                    tileChanged = true;
                }
                if (!tile->hasGround() && (tile->getFlags() & kSpecialMask) != Domain::TileFlag::None) {
                    for (Domain::TileFlag flag : {Domain::TileFlag::ProtectionZone,
                                                  Domain::TileFlag::NoPvp,
                                                  Domain::TileFlag::NoLogout,
                                                  Domain::TileFlag::PvpZone}) {
                        if (tile->hasFlag(flag)) {
                            tile->removeFlag(flag);
                            tile->setZoneBrushId(flag, Core::InvalidBrushId);
                            result.items_removed++;
                            tileChanged = true;
                        }
                    }
                }
                if (tileChanged) {
                    map.markChanged();
                }
                if (on_progress && result.tiles_processed % 10000 == 0) {
                    on_progress(static_cast<float>(result.tiles_processed) /
                                static_cast<float>(result.total_tiles));
                }
            });
        }
    }

    if (auto* zs = map.getZoneStore()) {
        const size_t cleaned = zs->cleanInvalidEntries(map);
        if (cleaned > 0) {
            result.items_removed += cleaned;
            map.markChanged();
        }
    }

    if (on_progress) {
        on_progress(1.0f);
    }
    return result;
}

CleanupResult MapCleanupService::clearInvalidHouses(
    Domain::ChunkedMap& map,
    ProgressCallback on_progress)
{
    CleanupResult result;
    result.total_tiles = map.getTileCount();

    if (result.total_tiles > 0) {
        std::vector<uint32_t> staleExitIds;
        for (int16_t z = Domain::ChunkedMap::FLOOR_MIN; z <= Domain::ChunkedMap::FLOOR_MAX; ++z) {
            map.forEachTileOnFloorMutable(z, [&](Domain::Tile* tile) {
                if (!tile) return;
                result.tiles_processed++;
                bool tileChanged = false;

                const uint32_t tileHouseId = tile->getHouseId();
                if (tileHouseId != 0 && map.getHouse(tileHouseId) == nullptr) {
                    tile->setHouseId(0);
                    tile->setHouseBrushId(Core::InvalidBrushId);
                    tile->removeFlag(Domain::TileFlag::ProtectionZone);
                    result.items_removed++;
                    tileChanged = true;
                }

                if (tile->isHouseExit()) {
                    staleExitIds.clear();
                    const Domain::Position pos = tile->getPosition();
                    for (uint32_t exitHouseId : tile->getHouseExitIds()) {
                        const Domain::House* exitHouse = map.getHouse(exitHouseId);
                        const bool movedElsewhere =
                            exitHouse &&
                            exitHouse->entry_position.x > 0 &&
                            exitHouse->entry_position.y > 0 &&
                            exitHouse->entry_position != pos;
                        if (!exitHouse || movedElsewhere) {
                            staleExitIds.push_back(exitHouseId);
                        }
                    }
                    for (uint32_t staleId : staleExitIds) {
                        if (tile->removeHouseExitId(staleId)) {
                            result.items_removed++;
                            tileChanged = true;
                        }
                    }
                    if (!tile->isHouseExit() && !staleExitIds.empty()) {
                        tile->setHouseExitBrushId(Core::InvalidBrushId);
                    }
                }

                if (tileChanged) {
                    map.markChanged();
                }

                if (on_progress && result.tiles_processed % 10000 == 0) {
                    on_progress(static_cast<float>(result.tiles_processed) /
                                static_cast<float>(result.total_tiles));
                }
            });
        }
    }

    auto posLess = [](const Domain::Position& a, const Domain::Position& b) noexcept {
        if (a.z != b.z) return a.z < b.z;
        if (a.y != b.y) return a.y < b.y;
        return a.x < b.x;
    };

    // Preserve houses with town_id == 0; compact only stale/duplicate tile entries.
    std::vector<Domain::Position> validTiles;
    for (const auto& [houseId, housePtr] : map.getHouses()) {
        (void)housePtr;
        Domain::House* house = map.getHouse(houseId);
        if (!house || house->tiles.empty()) {
            continue;
        }
        const size_t originalCount = house->tiles.size();
        validTiles.clear();
        validTiles.reserve(originalCount);
        for (const Domain::Position& pos : house->tiles) {
            const Domain::Tile* tile = map.getTile(pos);
            if (tile && tile->getHouseId() == house->id) {
                validTiles.push_back(pos);
            }
        }
        std::sort(validTiles.begin(), validTiles.end(), posLess);
        validTiles.erase(std::unique(validTiles.begin(), validTiles.end()),
                         validTiles.end());
        if (validTiles.size() < originalCount) {
            result.items_removed += (originalCount - validTiles.size());
            house->tiles = validTiles;
            map.markChanged();
        }
    }

    if (on_progress) {
        on_progress(1.0f);
    }
    return result;
}

} // namespace Services
} // namespace MapEditor
