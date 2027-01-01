#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include <cstdint>
#include <optional>

namespace MapEditor {
namespace Rendering {

/**
 * Floor visibility constants matching OTClient.
 */
struct FloorConstants {
    static constexpr int SEA_FLOOR = 7;
    static constexpr int MAX_Z = 15;
    static constexpr int UNDERGROUND_FLOOR = 8;
    static constexpr int AWARE_UNDERGROUND_FLOOR_RANGE = 2;
};

/**
 * Distinguishes checking a tile directly above the camera from checking a
 * geometrically covered tile along (+1, +1, -1) (OTClient isFreeView flag).
 */
enum class FloorViewMode : uint8_t {
    PhysicallyAbove,
    FreeView,
};

/**
 * Optional overrides for FloorVisibilityCalculator::calcFirstVisibleFloor.
 */
struct FloorVisibilityOptions {
    bool check_limits_floors_view = true;
    std::optional<int> locked_floor = std::nullopt;
    const Domain::PreviewTileOverrides* preview_overrides = nullptr;
};

/**
 * Calculates floor visibility matching OTClient v8 (MapView::calcFirstVisibleFloor,
 * Tile::limitsFloorsView, Tile::isLookPossible, Map::isCovered):
 * - On surface (Z <= 7): sees floors 0-7, clipped by upper roofs/walls
 * - Underground (Z > 7): sees only [max(Z - 2, 8), min(Z + 2, 15)]
 * - Inspects only the tile's firstThing by OTClient stackPriority
 *   (Ground < GroundBorder < OnBottom < OnTop < Common)
 * - GroundBorder (order 1) never clips upper floors; DontHide exempts clipping
 * - Preview-opened doors/holes update look-through and floor clipping without mutating map
 */
class FloorVisibilityCalculator {
public:
    explicit FloorVisibilityCalculator(const Services::ClientDataService* client_data);

    /**
     * Calculate first (topmost) visible floor from camera position using default options.
     */
    [[nodiscard]] int calcFirstVisibleFloor(
        const Domain::ChunkedMap& map,
        int camera_x, int camera_y, int camera_z) const;

    /**
     * Calculate first (topmost) visible floor with optional view limiting,
     * locked floor override, and preview opened-tile overrides.
     */
    [[nodiscard]] int calcFirstVisibleFloor(
        const Domain::ChunkedMap& map,
        int camera_x, int camera_y, int camera_z,
        const FloorVisibilityOptions& options) const;

    /**
     * Calculate last (deepest) visible floor from camera position, optionally
     * clamped against a locked floor.
     */
    [[nodiscard]] int calcLastVisibleFloor(
        int camera_z,
        std::optional<int> locked_floor = std::nullopt) const;

    /**
     * Check if a tile limits the view of floors above it.
     */
    [[nodiscard]] bool tileLimitsFloorsView(
        const Domain::Tile* tile,
        FloorViewMode view_mode,
        const Domain::TileOverrideList* tile_overrides = nullptr) const;

    /**
     * Check if a tile allows looking through (windows, opened doors).
     */
    [[nodiscard]] bool isLookPossible(
        const Domain::Tile* tile,
        const Domain::TileOverrideList* tile_overrides = nullptr) const;

    /**
     * Check if map position exists and allows looking through.
     */
    [[nodiscard]] bool isLookPossible(
        const Domain::ChunkedMap& map, int x, int y, int z,
        const Domain::PreviewTileOverrides* preview_overrides = nullptr) const;

    /**
     * Check if a tile is covered by a full-ground tile along (+1, +1, -1)
     * up to first_visible_floor (OTClient Map::isCovered / Tile::isFullGround).
     */
    [[nodiscard]] bool isTileCovered(
        const Domain::ChunkedMap& map, int x, int y, int z,
        int first_visible_floor,
        const Domain::PreviewTileOverrides* preview_overrides = nullptr) const;

    /**
     * Check if a tile can reset shading for lighting (non-translucent full ground or FullTile item).
     */
    [[nodiscard]] bool tileCanShade(
        const Domain::Tile* tile,
        const Services::ClientDataService* client_data,
        const Domain::TileOverrideList* tile_overrides = nullptr) const;

private:
    const Services::ClientDataService* client_data_;

    struct ResolvedThing {
        const Domain::Item* item = nullptr;
        const Domain::ItemType* type = nullptr;
    };

    [[nodiscard]] ResolvedThing findFirstThing(
        const Domain::Tile* tile,
        const Domain::TileOverrideList* tile_overrides) const;
    [[nodiscard]] bool isTileFullGround(
        const Domain::Tile* tile,
        const Domain::TileOverrideList* tile_overrides = nullptr) const;
};

} // namespace Rendering
} // namespace MapEditor
