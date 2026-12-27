#include "MapCleanupService.h"
#include "Core/BrushId.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor {
namespace Services {

namespace {

template <typename Predicate>
size_t removeMatchingContainerChildren(Domain::Item& container,
                                       const Predicate& should_remove,
                                       uint16_t depth = 0u) {
    constexpr uint16_t kMaxDepth = 128u;
    if (depth >= kMaxDepth || !container.isContainer()) {
        return 0u;
    }
    size_t removed = 0u;
    auto& children = container.mutableContainerItems();
    for (size_t i = children.size(); i > 0u; --i) {
        const size_t idx = i - 1u;
        Domain::Item* child = children[idx].get();
        if (!child) {
            children.erase(children.begin() + static_cast<ptrdiff_t>(idx));
            ++removed;
            continue;
        }
        if (should_remove(*child)) {
            children.erase(children.begin() + static_cast<ptrdiff_t>(idx));
            ++removed;
        } else if (child->isContainer()) {
            removed += removeMatchingContainerChildren(
                *child, should_remove, static_cast<uint16_t>(depth + 1u));
        }
    }
    return removed;
}

template <typename Predicate>
CleanupResult removeMatchingItemsAcrossMap(Domain::ChunkedMap& map,
                                           const Predicate& should_remove,
                                           ProgressCallback on_progress) {
    CleanupResult result;
    result.total_tiles = map.getTileCount();
    if (result.total_tiles == 0) {
        return result;
    }

    for (int16_t z = Domain::ChunkedMap::FLOOR_MIN;
         z <= Domain::ChunkedMap::FLOOR_MAX; ++z) {
        map.forEachTileOnFloorMutable(z, [&](Domain::Tile* tile) {
            if (!tile) return;
            result.tiles_processed++;
            size_t tile_removed = 0u;

            if (tile->hasGround()) {
                Domain::Item* ground = tile->getGround();
                if (ground && should_remove(*ground)) {
                    tile->removeGround();
                    ++tile_removed;
                } else if (ground && ground->isContainer()) {
                    const size_t nested =
                        removeMatchingContainerChildren(*ground, should_remove);
                    if (nested > 0u) {
                        tile->markDirty();
                        tile_removed += nested;
                    }
                }
            }

            const auto& items = tile->getItems();
            for (size_t i = items.size(); i > 0u; --i) {
                const size_t idx = i - 1u;
                Domain::Item* item = tile->getItem(idx);
                if (!item) continue;
                if (should_remove(*item)) {
                    tile->removeItem(idx);
                    ++tile_removed;
                } else if (item->isContainer()) {
                    const size_t nested =
                        removeMatchingContainerChildren(*item, should_remove);
                    if (nested > 0u) {
                        tile->markDirty();
                        tile_removed += nested;
                    }
                }
            }

            if (tile_removed > 0u) {
                result.items_removed += tile_removed;
                map.markChanged();
            }

            if (on_progress && result.tiles_processed % 10000 == 0) {
                on_progress(static_cast<float>(result.tiles_processed) /
                            static_cast<float>(result.total_tiles));
            }
        });
    }

    if (on_progress) {
        on_progress(1.0f);
    }
    return result;
}

} // namespace

bool MapCleanupService::isItemDeprecated(const Domain::ItemType* type) noexcept {
    return type != nullptr && type->isDeprecated();
}

bool MapCleanupService::isInvalidOrDeprecatedItem(
    const Domain::ItemType* type,
    bool disallow_deprecated) noexcept {
    return type == nullptr || (disallow_deprecated && type->isDeprecated());
}

bool MapCleanupService::isItemDroppedOnHouseTile(
    const Domain::ItemType* type,
    Domain::HouseTilePolicy house_policy) noexcept {
    if (!type) {
        return false;
    }
    if (Domain::hasFlag(house_policy, Domain::HouseTilePolicy::DropMovables) &&
        type->isMoveable()) {
        return true;
    }
    if (Domain::hasFlag(house_policy,
                        Domain::HouseTilePolicy::DropBedsAndTrashHolders) &&
        (type->isBed() || type->isTrashHolder())) {
        return true;
    }
    return false;
}

bool MapCleanupService::isFlagOnlyTile(const Domain::Tile& tile) noexcept {
    return !tile.hasGround() && tile.getItemCount() == 0u &&
           (tile.getFlags() != Domain::TileFlag::None || tile.isHouseTile());
}

CleanupResult MapCleanupService::cleanInvalidItems(
    Domain::ChunkedMap& map,
    const ClientDataService& client_data,
    ProgressCallback on_progress,
    bool remove_deprecated)
{
    return removeMatchingItemsAcrossMap(
        map,
        [&client_data, remove_deprecated](const Domain::Item& item) noexcept {
            const Domain::ItemType* type =
                client_data.getItemTypeByServerId(item.getServerId());
            return isInvalidOrDeprecatedItem(type, remove_deprecated);
        },
        std::move(on_progress));
}

CleanupResult MapCleanupService::clearDeprecatedItems(
    Domain::ChunkedMap& map,
    const ClientDataService& client_data,
    ProgressCallback on_progress)
{
    return removeMatchingItemsAcrossMap(
        map,
        [&client_data](const Domain::Item& item) noexcept {
            const Domain::ItemType* type =
                client_data.getItemTypeByServerId(item.getServerId());
            if (!type) {
                type = item.getType();
            }
            return isItemDeprecated(type);
        },
        std::move(on_progress));
}

CleanupResult MapCleanupService::cleanHouseItems(
    Domain::ChunkedMap& map,
    const ClientDataService& client_data,
    ProgressCallback on_progress,
    std::optional<Domain::HouseTilePolicy> house_policy_override)
{
    CleanupResult result;
    result.total_tiles = map.getTileCount();
    
    if (result.total_tiles == 0) {
        return result;
    }

    const Domain::HouseTilePolicy policy =
        house_policy_override.value_or(
            Domain::resolveFormatRules(map.getFormatProfile()).house_policy);
    
    for (int16_t z = Domain::ChunkedMap::FLOOR_MIN; z <= Domain::ChunkedMap::FLOOR_MAX; ++z) {
        map.forEachTileOnFloorMutable(z, [&](Domain::Tile* tile) {
            if (!tile) return;
            
            result.tiles_processed++;
            
            // Only process house tiles
            if (!tile->isHouseTile()) {
                return;
            }
            
            bool tile_changed = false;
            // Check stacked items - iterate backwards to safely remove
            const auto& items = tile->getItems();
            for (size_t i = items.size(); i > 0; --i) {
                size_t idx = i - 1;
                const Domain::Item* item = items[idx].get();
                if (!item) continue;
                
                const Domain::ItemType* item_type =
                    client_data.getItemTypeByServerId(item->getServerId());
                if (!item_type) {
                    item_type = item->getType();
                }
                if (isItemDroppedOnHouseTile(item_type, policy)) {
                    tile->removeItem(idx);
                    result.items_removed++;
                    tile_changed = true;
                }
            }
            if (tile_changed) {
                map.markChanged();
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
            bool tile_changed = false;
            
            // Check ground item
            if (tile->hasGround()) {
                Domain::Item* ground = tile->getGround();
                if (ground && ground->getServerId() == item_id) {
                    tile->removeGround();
                    result.items_removed++;
                    tile_changed = true;
                }
            }
            
            // Check stacked items - iterate backwards to safely remove
            const auto& items = tile->getItems();
            for (size_t i = items.size(); i > 0; --i) {
                size_t idx = i - 1;
                if (items[idx] && items[idx]->getServerId() == item_id) {
                    tile->removeItem(idx);
                    result.items_removed++;
                    tile_changed = true;
                }
            }
            if (tile_changed) {
                map.markChanged();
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
        Domain::TileFlag::NoLogout | Domain::TileFlag::PvpZone |
        Domain::TileFlag::Refresh;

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
                                                  Domain::TileFlag::PvpZone,
                                                  Domain::TileFlag::Refresh}) {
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

    std::unordered_set<uint32_t> housesWithLiveTiles;
    std::unordered_map<uint32_t, std::vector<Domain::Position>> exitTilesByHouse;

    if (result.total_tiles > 0) {
        std::vector<uint32_t> staleExitIds;
        for (int16_t z = Domain::ChunkedMap::FLOOR_MIN; z <= Domain::ChunkedMap::FLOOR_MAX; ++z) {
            map.forEachTileOnFloorMutable(z, [&](Domain::Tile* tile) {
                if (!tile) return;
                result.tiles_processed++;
                bool tileChanged = false;

                const uint32_t tileHouseId = tile->getHouseId();
                if (tileHouseId != 0) {
                    if (map.getHouse(tileHouseId) == nullptr) {
                        tile->setHouseId(0);
                        tile->setHouseBrushId(Core::InvalidBrushId);
                        tile->removeFlag(Domain::TileFlag::ProtectionZone);
                        tile->setZoneBrushId(Domain::TileFlag::ProtectionZone,
                                             Core::InvalidBrushId);
                        result.items_removed++;
                        tileChanged = true;
                    } else {
                        housesWithLiveTiles.insert(tileHouseId);
                    }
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
                        } else {
                            exitTilesByHouse[exitHouseId].push_back(pos);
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

    // Preserve non-empty houses (even with town_id == 0); compact stale/duplicate
    // tile entries and collect 0-tile houses for removal (P0-09).
    std::vector<Domain::Position> validTiles;
    std::vector<uint32_t> zeroTileHouseIds;
    for (const auto& [houseId, housePtr] : map.getHouses()) {
        (void)housePtr;
        Domain::House* house = map.getHouse(houseId);
        if (!house) {
            continue;
        }
        if (!housesWithLiveTiles.contains(houseId)) {
            zeroTileHouseIds.push_back(houseId);
            continue;
        }
        if (house->tiles.empty()) {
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

    for (uint32_t houseId : zeroTileHouseIds) {
        if (auto it = exitTilesByHouse.find(houseId); it != exitTilesByHouse.end()) {
            for (const Domain::Position& pos : it->second) {
                if (Domain::Tile* tile = map.getTile(pos)) {
                    if (tile->removeHouseExitId(houseId) && !tile->isHouseExit()) {
                        tile->setHouseExitBrushId(Core::InvalidBrushId);
                    }
                }
            }
        }
        if (map.removeHouse(houseId)) {
            result.items_removed++;
        }
    }

    if (on_progress) {
        on_progress(1.0f);
    }
    return result;
}

} // namespace Services
} // namespace MapEditor
