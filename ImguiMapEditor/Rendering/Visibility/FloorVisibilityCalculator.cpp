#include "Rendering/Visibility/FloorVisibilityCalculator.h"
#include <algorithm>
#include <cstdlib>

namespace MapEditor {
namespace Rendering {

FloorVisibilityCalculator::FloorVisibilityCalculator(Services::ClientDataService* client_data)
    : client_data_(client_data)
{
}

const Domain::ItemType* FloorVisibilityCalculator::getItemType(const Domain::Item* item) const {
    return getItemType(item, client_data_);
}

const Domain::ItemType* FloorVisibilityCalculator::getItemType(
    const Domain::Item* item,
    const Services::ClientDataService* client_data) const
{
    if (!item) return nullptr;
    if (const Domain::ItemType* cached = item->getType()) return cached;
    if (!client_data) return nullptr;
    return client_data->getItemTypeByServerId(item->getServerId());
}

bool FloorVisibilityCalculator::isTileFullyOpaque(const Domain::Tile* tile) const {
    if (!tile) return false;

    if (const Domain::Item* ground = tile->getGround()) {
        const Domain::ItemType* gt = getItemType(ground);
        if (gt && gt->hasFlag(Domain::ItemFlag::FullTile) &&
            !gt->hasFlag(Domain::ItemFlag::Translucent)) {
            return true;
        }
    }

    for (const auto& item : tile->getItems()) {
        const Domain::ItemType* it = getItemType(item.get());
        if (it && it->hasFlag(Domain::ItemFlag::FullTile) &&
            !it->hasFlag(Domain::ItemFlag::Translucent)) {
            return true;
        }
    }

    return false;
}

bool FloorVisibilityCalculator::tileLimitsFloorsView(const Domain::Tile* tile, bool is_free_view) const {
    if (!tile) return false;

    // Match OTClient v8 (tile.cpp:862-873) and RME Redux: check ONLY firstThing.
    const Domain::Item* first_thing = tile->getGround();
    if (!first_thing && !tile->getItems().empty()) {
        first_thing = tile->getItems().front().get();
    }
    if (!first_thing) return false;

    const Domain::ItemType* type = getItemType(first_thing);
    if (!type || type->isDontHide() || type->hasFlag(Domain::ItemFlag::Translucent)) {
        return false;
    }

    if (is_free_view) {
        return type->isGround() || type->isOnBottom();
    }
    return type->isGround() || (type->isOnBottom() && type->blocksProjectile());
}

bool FloorVisibilityCalculator::isLookPossible(const Domain::Tile* tile) const {
    if (!tile) return false;

    if (const Domain::Item* ground = tile->getGround()) {
        const Domain::ItemType* ground_type = getItemType(ground);
        if (ground_type && ground_type->blocksProjectile()) {
            return false;
        }
    }

    for (const auto& item : tile->getItems()) {
        const Domain::ItemType* item_type = getItemType(item.get());
        if (item_type && item_type->blocksProjectile()) {
            return false;
        }
    }

    return true;
}

bool FloorVisibilityCalculator::isLookPossible(
    const Domain::ChunkedMap& map, int x, int y, int z) const
{
    const Domain::Tile* tile = map.getTile(x, y, z);
    return tile != nullptr && isLookPossible(tile);
}

bool FloorVisibilityCalculator::isTileCovered(
    const Domain::ChunkedMap& map, int x, int y, int z, int first_visible_floor) const
{
    if (z <= 0 || z <= first_visible_floor) return false;

    const int min_z = std::clamp(first_visible_floor, 0, static_cast<int>(FloorConstants::MAX_Z));
    int cx = x;
    int cy = y;
    int cz = z;
    while (cz > 0) {
        ++cx;
        ++cy;
        --cz;
        if (cz < min_z) break;

        if (const Domain::Tile* tile = map.getTile(cx, cy, cz)) {
            if (isTileFullyOpaque(tile)) {
                return true;
            }
        }
    }

    return false;
}

bool FloorVisibilityCalculator::tileCanShade(
    const Domain::Tile* tile,
    const Services::ClientDataService* client_data) const
{
    if (!tile) return false;

    const Services::ClientDataService* lookup = client_data ? client_data : client_data_;

    if (const Domain::Item* ground = tile->getGround()) {
        const Domain::ItemType* gt = getItemType(ground, lookup);
        if (gt && !gt->hasFlag(Domain::ItemFlag::Translucent) &&
            (gt->hasFlag(Domain::ItemFlag::FullTile) || gt->isGround())) {
            return true;
        }
    }

    for (const auto& item : tile->getItems()) {
        const Domain::ItemType* it = getItemType(item.get(), lookup);
        if (it && it->hasFlag(Domain::ItemFlag::FullTile) &&
            !it->hasFlag(Domain::ItemFlag::Translucent)) {
            return true;
        }
    }

    return false;
}

int FloorVisibilityCalculator::calcFirstVisibleFloor(
    const Domain::ChunkedMap& map,
    int camera_x, int camera_y, int camera_z) const
{
    return calcFirstVisibleFloor(map, camera_x, camera_y, camera_z, true, -1);
}

int FloorVisibilityCalculator::calcFirstVisibleFloor(
    const Domain::ChunkedMap& map,
    int camera_x, int camera_y, int camera_z,
    bool check_limits_floors_view,
    int locked_floor) const
{
    using FC = FloorConstants;

    if (locked_floor >= 0) {
        return std::clamp(locked_floor, 0, static_cast<int>(FC::MAX_Z));
    }

    const int cz = std::clamp(camera_z, 0, static_cast<int>(FC::MAX_Z));
    int first_floor = 0;

    if (cz > FC::SEA_FLOOR) {
        first_floor = std::max(cz - FC::AWARE_UNDERGROUND_FLOOR_RANGE,
                               static_cast<int>(FC::UNDERGROUND_FLOOR));
    }

    // Check 3x3 area around camera matching OTClient MapView::calcFirstVisibleFloor
    for (int ix = -1; check_limits_floors_view && ix <= 1 && first_floor < cz; ++ix) {
        for (int iy = -1; check_limits_floors_view && iy <= 1 && first_floor < cz; ++iy) {
            const int pos_x = camera_x + ix;
            const int pos_y = camera_y + iy;
            const bool is_look_possible = isLookPossible(map, pos_x, pos_y, cz);

            // Process center tile OR cardinal neighbors where we can look through
            if ((ix == 0 && iy == 0) || ((std::abs(ix) != std::abs(iy)) && is_look_possible)) {
                int upper_z = cz;
                int covered_x = pos_x;
                int covered_y = pos_y;

                while (upper_z > 0) {
                    --upper_z;
                    ++covered_x;
                    ++covered_y;
                    if (upper_z < first_floor) {
                        break;
                    }

                    if (const Domain::Tile* upper_tile = map.getTile(pos_x, pos_y, upper_z)) {
                        if (tileLimitsFloorsView(upper_tile, !is_look_possible)) {
                            first_floor = upper_z + 1;
                            break;
                        }
                    }

                    if (const Domain::Tile* covered_tile = map.getTile(covered_x, covered_y, upper_z)) {
                        if (tileLimitsFloorsView(covered_tile, is_look_possible)) {
                            first_floor = upper_z + 1;
                            break;
                        }
                    }
                }
            }
        }
    }

    return std::clamp(first_floor, 0, static_cast<int>(FC::MAX_Z));
}

int FloorVisibilityCalculator::calcLastVisibleFloor(int camera_z) const {
    return calcLastVisibleFloor(camera_z, -1);
}

int FloorVisibilityCalculator::calcLastVisibleFloor(int camera_z, int locked_floor) const {
    using FC = FloorConstants;

    int z = (camera_z > FC::SEA_FLOOR)
                ? (camera_z + FC::AWARE_UNDERGROUND_FLOOR_RANGE)
                : static_cast<int>(FC::SEA_FLOOR);

    if (locked_floor >= 0) {
        z = std::max(locked_floor, z);
    }

    return std::clamp(z, 0, static_cast<int>(FC::MAX_Z));
}

} // namespace Rendering
} // namespace MapEditor
