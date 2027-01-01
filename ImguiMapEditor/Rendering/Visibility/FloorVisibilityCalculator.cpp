#include "Rendering/Visibility/FloorVisibilityCalculator.h"
#include "Services/GamePreview/PreviewItemResolver.h"
#include <algorithm>
#include <cstdlib>

namespace MapEditor {
namespace Rendering {
namespace {

constexpr int kMaxMapCoord = 65535;

// OTClient v8 Thing::getStackPriority() ordering for items (thing.cpp:54-69).
// Creatures (priority 4 in OTClient) are intentionally omitted because they
// never limit floor visibility.
enum class ClientStackPriority : int {
    Ground = 0,
    GroundBorder = 1,
    OnBottom = 2,
    OnTop = 3,
    Common = 5,
    None = 6
};

// OTClient v8 distinguishes GroundBorder (always_on_top_order == 1) from
// OnBottom (always_on_top_order == 2). Ground borders never clip upper floors.
[[nodiscard]] bool isClientOnBottom(const Domain::ItemType* type) noexcept {
    return type != nullptr && type->isOnBottom() && !type->isBorder();
}

[[nodiscard]] ClientStackPriority otclientStackPriority(
    const Domain::ItemType* type) noexcept {
    if (!type) return ClientStackPriority::Common;
    if (type->isGround()) return ClientStackPriority::Ground;
    if (type->isBorder()) return ClientStackPriority::GroundBorder;
    if (type->isOnBottom()) return ClientStackPriority::OnBottom;
    if (type->isOnTop()) return ClientStackPriority::OnTop;
    return ClientStackPriority::Common;
}

[[nodiscard]] const Domain::TileOverrideList* findTileOverridesAt(
    const Domain::PreviewTileOverrides* preview_overrides,
    int x, int y, int z) noexcept {
    if (!preview_overrides || preview_overrides->empty()) return nullptr;
    return preview_overrides->findTile(
        Domain::Position{x, y, static_cast<int16_t>(z)}.pack());
}

} // namespace

FloorVisibilityCalculator::FloorVisibilityCalculator(const Services::ClientDataService* client_data)
    : client_data_(client_data)
{
}

FloorVisibilityCalculator::ResolvedThing FloorVisibilityCalculator::findFirstThing(
    const Domain::Tile* tile, const Domain::TileOverrideList* tile_overrides) const
{
    if (!tile) return {};

    if (const Domain::Item* ground = tile->getGround()) {
        return ResolvedThing{
            ground,
            Services::GamePreview::resolvePreviewItemType(ground, tile_overrides, client_data_)};
    }

    ResolvedThing best{};
    ClientStackPriority best_prio = ClientStackPriority::None;
    for (const auto& item_ptr : tile->getItems()) {
        const Domain::Item* item = item_ptr.get();
        if (!item) continue;
        const Domain::ItemType* type =
            Services::GamePreview::resolvePreviewItemType(item, tile_overrides, client_data_);
        const ClientStackPriority prio = otclientStackPriority(type);
        if (prio < best_prio) {
            best = ResolvedThing{item, type};
            best_prio = prio;
            if (best_prio == ClientStackPriority::Ground) break;
        }
    }
    return best;
}

bool FloorVisibilityCalculator::isTileFullGround(
    const Domain::Tile* tile,
    const Domain::TileOverrideList* tile_overrides) const {
    if (!tile) return false;

    // Match OTClient v8 Map::isCovered / Tile::isFullGround (map.cpp:711, tile.cpp:740).
    const Domain::Item* ground = tile->getGround();
    const Domain::ItemType* gt =
        Services::GamePreview::resolvePreviewItemType(ground, tile_overrides, client_data_);
    return gt != nullptr && gt->hasFlag(Domain::ItemFlag::FullTile);
}

bool FloorVisibilityCalculator::tileLimitsFloorsView(
    const Domain::Tile* tile, FloorViewMode view_mode,
    const Domain::TileOverrideList* tile_overrides) const
{
    if (!tile) return false;

    // Match OTClient v8 Tile::limitsFloorsView (tile.cpp:862-873):
    // inspect ONLY firstThing (lowest stackPriority); check DontHide only (never Translucent),
    // and treat GroundBorder (order 1) as distinct from OnBottom (order 2).
    const ResolvedThing first = findFirstThing(tile, tile_overrides);
    if (!first.item || !first.type || first.type->isDontHide()) {
        return false;
    }

    if (view_mode == FloorViewMode::FreeView) {
        return first.type->isGround() || isClientOnBottom(first.type);
    }
    return first.type->isGround() ||
           (isClientOnBottom(first.type) &&
            Services::GamePreview::effectiveItemBlocksProjectile(
                first.item, first.type, tile_overrides));
}

bool FloorVisibilityCalculator::isLookPossible(
    const Domain::Tile* tile, const Domain::TileOverrideList* tile_overrides) const
{
    if (!tile) return false;

    if (const Domain::Item* ground = tile->getGround()) {
        const Domain::ItemType* ground_type =
            Services::GamePreview::resolvePreviewItemType(ground, tile_overrides, client_data_);
        if (Services::GamePreview::effectiveItemBlocksProjectile(
                ground, ground_type, tile_overrides)) {
            return false;
        }
    }

    for (const auto& item : tile->getItems()) {
        const Domain::ItemType* item_type =
            Services::GamePreview::resolvePreviewItemType(item.get(), tile_overrides, client_data_);
        if (Services::GamePreview::effectiveItemBlocksProjectile(
                item.get(), item_type, tile_overrides)) {
            return false;
        }
    }

    return true;
}

bool FloorVisibilityCalculator::isLookPossible(
    const Domain::ChunkedMap& map, int x, int y, int z,
    const Domain::PreviewTileOverrides* preview_overrides) const
{
    const Domain::Tile* tile = map.getTile(x, y, z);
    if (!tile) return false;
    return isLookPossible(tile, findTileOverridesAt(preview_overrides, x, y, z));
}

bool FloorVisibilityCalculator::isTileCovered(
    const Domain::ChunkedMap& map, int x, int y, int z, int first_visible_floor,
    const Domain::PreviewTileOverrides* preview_overrides) const
{
    if (z <= 0 || z <= first_visible_floor) return false;

    const int min_z = std::clamp(first_visible_floor, 0, static_cast<int>(FloorConstants::MAX_Z));
    int cx = x;
    int cy = y;
    int cz = z;
    while (cz > 0 && cx < kMaxMapCoord && cy < kMaxMapCoord) {
        ++cx;
        ++cy;
        --cz;
        if (cz < min_z) break;

        if (const Domain::Tile* tile = map.getTile(cx, cy, cz)) {
            const auto* tile_overrides = findTileOverridesAt(preview_overrides, cx, cy, cz);
            if (isTileFullGround(tile, tile_overrides)) {
                return true;
            }
        }
    }

    return false;
}

bool FloorVisibilityCalculator::tileCanShade(
    const Domain::Tile* tile,
    const Services::ClientDataService* client_data,
    const Domain::TileOverrideList* tile_overrides) const
{
    if (!tile) return false;

    const Services::ClientDataService* lookup = client_data ? client_data : client_data_;

    if (const Domain::Item* ground = tile->getGround()) {
        const Domain::ItemType* gt =
            Services::GamePreview::resolvePreviewItemType(ground, tile_overrides, lookup);
        if (gt && !gt->hasFlag(Domain::ItemFlag::Translucent) &&
            (gt->hasFlag(Domain::ItemFlag::FullTile) || gt->isGround())) {
            return true;
        }
    }

    for (const auto& item : tile->getItems()) {
        const Domain::ItemType* it =
            Services::GamePreview::resolvePreviewItemType(item.get(), tile_overrides, lookup);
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
    return calcFirstVisibleFloor(map, camera_x, camera_y, camera_z, FloorVisibilityOptions{});
}

int FloorVisibilityCalculator::calcFirstVisibleFloor(
    const Domain::ChunkedMap& map,
    int camera_x, int camera_y, int camera_z,
    const FloorVisibilityOptions& options) const
{
    using FC = FloorConstants;

    if (options.locked_floor.has_value()) {
        return std::clamp(*options.locked_floor, 0, static_cast<int>(FC::MAX_Z));
    }

    const int cz = std::clamp(camera_z, 0, static_cast<int>(FC::MAX_Z));
    int first_floor = 0;

    if (cz > FC::SEA_FLOOR) {
        first_floor = std::max(cz - FC::AWARE_UNDERGROUND_FLOOR_RANGE,
                               static_cast<int>(FC::UNDERGROUND_FLOOR));
    }

    // Check 3x3 area around camera matching OTClient MapView::calcFirstVisibleFloor
    for (int ix = -1; options.check_limits_floors_view && ix <= 1 && first_floor < cz; ++ix) {
        for (int iy = -1; options.check_limits_floors_view && iy <= 1 && first_floor < cz; ++iy) {
            const int pos_x = camera_x + ix;
            const int pos_y = camera_y + iy;
            const bool is_look_possible =
                isLookPossible(map, pos_x, pos_y, cz, options.preview_overrides);

            // Process center tile OR cardinal neighbors where we can look through
            if ((ix == 0 && iy == 0) || ((std::abs(ix) != std::abs(iy)) && is_look_possible)) {
                int upper_z = cz;
                int covered_x = pos_x;
                int covered_y = pos_y;

                while (upper_z > 0 && covered_x < kMaxMapCoord && covered_y < kMaxMapCoord) {
                    --upper_z;
                    ++covered_x;
                    ++covered_y;
                    if (upper_z < first_floor) {
                        break;
                    }

                    if (const Domain::Tile* upper_tile = map.getTile(pos_x, pos_y, upper_z)) {
                        const auto* upper_overrides =
                            findTileOverridesAt(options.preview_overrides, pos_x, pos_y, upper_z);
                        const FloorViewMode upper_mode = is_look_possible
                            ? FloorViewMode::PhysicallyAbove
                            : FloorViewMode::FreeView;
                        if (tileLimitsFloorsView(upper_tile, upper_mode, upper_overrides)) {
                            first_floor = upper_z + 1;
                            break;
                        }
                    }

                    if (const Domain::Tile* covered_tile = map.getTile(covered_x, covered_y, upper_z)) {
                        const auto* covered_overrides =
                            findTileOverridesAt(options.preview_overrides, covered_x, covered_y, upper_z);
                        const FloorViewMode covered_mode = is_look_possible
                            ? FloorViewMode::FreeView
                            : FloorViewMode::PhysicallyAbove;
                        if (tileLimitsFloorsView(covered_tile, covered_mode, covered_overrides)) {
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

int FloorVisibilityCalculator::calcLastVisibleFloor(
    int camera_z, std::optional<int> locked_floor) const {
    using FC = FloorConstants;

    int z = (camera_z > FC::SEA_FLOOR)
                ? (camera_z + FC::AWARE_UNDERGROUND_FLOOR_RANGE)
                : static_cast<int>(FC::SEA_FLOOR);

    if (locked_floor.has_value()) {
        z = std::max(*locked_floor, z);
    }

    return std::clamp(z, 0, static_cast<int>(FC::MAX_Z));
}

} // namespace Rendering
} // namespace MapEditor
