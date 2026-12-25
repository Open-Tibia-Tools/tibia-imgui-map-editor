#include "MapMergeService.h"
#include "Core/BrushId.h"
#include "Core/IMapDocumentView.h"
#include "Domain/House.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"
#include <spdlog/spdlog.h>
#include <string_view>
#include <vector>

namespace MapEditor::Services {
namespace {

void stripOrphanHouseMetadata(Domain::Tile &tile) {
    if (tile.isHouseTile()) {
        tile.setHouseId(0);
        tile.setHouseBrushId(Core::InvalidBrushId);
    }
    if (tile.isHouseExit()) {
        tile.clearHouseExitIds();
    }
}

void detachOverwrittenTargetHouse(Domain::ChunkedMap &target_map,
                                  const Domain::Tile *existing_tile,
                                  const Domain::Position &target_pos) {
    if (!existing_tile) {
        return;
    }
    if (existing_tile->getHouseId() != 0) {
        target_map.removeHouseTile(existing_tile->getHouseId(), target_pos);
    }
    if (existing_tile->isHouseExit()) {
        for (uint32_t exit_house_id : existing_tile->getHouseExitIds()) {
            if (auto *house = target_map.getHouse(exit_house_id);
                house && house->entry_position == target_pos) {
                house->entry_position = {};
                target_map.markChanged();
            }
        }
    }
}

} // namespace

MapMergeService::MergeResult MapMergeService::merge(
    Core::IMapDocumentView& target,
    const Domain::ChunkedMap& source,
    const MergeOptions& options
) {
    MergeResult result;

    auto* target_map = target.getMap();
    if (!target_map) {
        result.error = "Target map is null";
        return result;
    }

    spdlog::info("Starting map merge with offset ({}, {}, {}), overwrite={}",
                 options.offset.x, options.offset.y, options.offset.z,
                 options.overwrite_existing);

    const int32_t max_x = target_map->getWidth() > 0
                              ? static_cast<int32_t>(target_map->getWidth()) - 1
                              : 65535;
    const int32_t max_y = target_map->getHeight() > 0
                              ? static_cast<int32_t>(target_map->getHeight()) - 1
                              : 65535;

    const std::string_view src_zone_sys = source.getFormatProfile().zone_system_id;
    const std::string_view dst_zone_sys = target_map->getFormatProfile().zone_system_id;
    const Domain::IZoneStore* src_zone_store = source.getZoneStore();
    Domain::IZoneStore* dst_zone_store = target_map->getZoneStore();
    const bool merge_zones =
        src_zone_store && dst_zone_store &&
        !src_zone_sys.empty() && src_zone_sys == dst_zone_sys &&
        src_zone_store->systemId() == dst_zone_store->systemId();

    std::vector<Domain::Position> zone_source_positions;
    std::vector<Domain::Position> zone_clear_targets;

    // Iterate source map tiles (forEachTile is const, callback receives const Tile*)
    source.forEachTile([&](const Domain::Tile* source_tile) {
        if (!source_tile) return;

        const auto& source_pos = source_tile->getPosition();

        // Calculate target position with offset and validate map bounds
        const int64_t tx = static_cast<int64_t>(source_pos.x) + options.offset.x;
        const int64_t ty = static_cast<int64_t>(source_pos.y) + options.offset.y;
        const int64_t tz = static_cast<int64_t>(source_pos.z) + options.offset.z;
        if (tx < 0 || ty < 0 || tx > max_x || ty > max_y ||
            tz < Domain::ChunkedMap::FLOOR_MIN || tz > Domain::ChunkedMap::FLOOR_MAX) {
            result.tiles_skipped++;
            return;
        }

        const Domain::Position target_pos{
            static_cast<int32_t>(tx),
            static_cast<int32_t>(ty),
            static_cast<int16_t>(tz)
        };

        Domain::Tile* existing_tile = target_map->getTile(target_pos);

        if (options.overwrite_existing) {
            detachOverwrittenTargetHouse(*target_map, existing_tile, target_pos);
            auto new_tile = source_tile->clone();
            new_tile->setPosition(target_pos);
            stripOrphanHouseMetadata(*new_tile);
            target_map->setTile(target_pos, std::move(new_tile));
            if (merge_zones) {
                zone_clear_targets.push_back(target_pos);
                if (src_zone_store->hasDataAt(source_pos)) {
                    zone_source_positions.push_back(source_pos);
                }
            }
            result.tiles_merged++;
        } else {
            // Merge: add items from source to existing tile
            if (!existing_tile) {
                auto new_tile = source_tile->clone();
                new_tile->setPosition(target_pos);
                stripOrphanHouseMetadata(*new_tile);
                target_map->setTile(target_pos, std::move(new_tile));
                if (merge_zones && src_zone_store->hasDataAt(source_pos)) {
                    zone_source_positions.push_back(source_pos);
                }
                result.tiles_merged++;
            } else {
                // Copy ground if target has none
                if (!existing_tile->getGround() && source_tile->getGround()) {
                    existing_tile->setGround(
                        std::make_unique<Domain::Item>(*source_tile->getGround()));
                }

                // Add all non-ground items from source
                for (const auto& item : source_tile->getItems()) {
                    existing_tile->addItem(std::make_unique<Domain::Item>(*item));
                }
                if (merge_zones && src_zone_store->hasDataAt(source_pos)) {
                    zone_source_positions.push_back(source_pos);
                }
                result.tiles_merged++;
            }
        }
    });

    if (merge_zones) {
        if (!zone_clear_targets.empty()) {
            dst_zone_store->clearPositions(zone_clear_targets);
        }
        if (!zone_source_positions.empty()) {
            auto payload = src_zone_store->extractClipboardPayload(
                zone_source_positions, Domain::Position{0, 0, 0});
            if (payload && !payload->empty()) {
                dst_zone_store->applyClipboardPayload(
                    *payload, options.offset, options.overwrite_existing,
                    max_x, max_y);
            }
        }
    }

    if (result.tiles_merged > 0) {
        target_map->markChanged();
    }

    // Mark document as modified
    target.setModified(true);

    spdlog::info("Map merge complete: {} tiles merged, {} skipped",
                 result.tiles_merged, result.tiles_skipped);

    result.success = true;
    return result;
}

} // namespace MapEditor::Services
