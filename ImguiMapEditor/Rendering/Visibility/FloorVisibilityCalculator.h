#pragma once
#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include <cstdint>
#include <unordered_set>

namespace MapEditor {
namespace Rendering {

/**
 * Floor visibility constants matching OTClient
 */
struct FloorConstants {
    static constexpr int SEA_FLOOR = 7;
    static constexpr int MAX_Z = 15;
    static constexpr int UNDERGROUND_FLOOR = 8;
    static constexpr int AWARE_UNDERGROUND_FLOOR_RANGE = 2;
};

/**
 * Calculates floor visibility for client-accurate rendering.
 * 
 * This class implements OTClient's floor visibility algorithm:
 * - On surface (Z <= 7): Sees floors 0-7, with upper floors hidden by roofs
 * - Underground (Z > 7): Sees only Z ± 2 floors
 * 
 * Floor visibility is determined by checking tiles for blocking properties:
 * - Ground tiles block view unless translucent
 * - isOnBottom items (walls) block view unless isDontHide
 * - Windows/doors (isLookPossible) allow viewing diagonal tiles
 */
class FloorVisibilityCalculator {
public:
    explicit FloorVisibilityCalculator(Services::ClientDataService* client_data);
    
    /**
     * Calculate first (topmost) visible floor from camera position.
     * 
     * @param map The map to check tiles from
     * @param camera_x Camera X position
     * @param camera_y Camera Y position
     * @param camera_z Camera Z position (floor)
     * @return First visible floor (0-15)
     */
    int calcFirstVisibleFloor(
        const Domain::ChunkedMap& map,
        int camera_x, int camera_y, int camera_z) const;

    /**
     * Calculate first (topmost) visible floor with optional view limiting,
     * locked floor override, and preview opened-tile overrides matching
     * OTClient MapView::calcFirstVisibleFloor.
     */
    int calcFirstVisibleFloor(
        const Domain::ChunkedMap& map,
        int camera_x, int camera_y, int camera_z,
        bool check_limits_floors_view,
        int locked_floor = -1,
        const std::unordered_set<uint64_t>* opened_preview_tiles = nullptr) const;
    
    /**
     * Calculate last (deepest) visible floor from camera position.
     * 
     * @param camera_z Camera Z position (floor)
     * @return Last visible floor (0-15)
     */
    int calcLastVisibleFloor(int camera_z) const;

    /**
     * Calculate last visible floor clamping against an optional locked floor.
     */
    int calcLastVisibleFloor(int camera_z, int locked_floor) const;
    
    /**
     * Check if a tile limits the view of floors above it.
     * 
     * @param tile Tile to check
     * @param is_free_view True for free camera / geometrically covered view, false for physically above view
     * @param tile_opened True if preview-only door/hole toggle is active on this tile
     * @return True if tile blocks view of upper floors
     */
    bool tileLimitsFloorsView(const Domain::Tile* tile, bool is_free_view,
                              bool tile_opened = false) const;
    
    /**
     * Check if a tile allows looking through (windows, doors).
     * 
     * @param tile Tile to check
     * @param tile_opened True if preview-only door/hole toggle is active on this tile
     * @return True if tile exists and does not block projectiles
     */
    bool isLookPossible(const Domain::Tile* tile, bool tile_opened = false) const;

    /**
     * Check if map position exists and allows looking through.
     */
    bool isLookPossible(const Domain::ChunkedMap& map, int x, int y, int z,
                        const std::unordered_set<uint64_t>* opened_preview_tiles = nullptr) const;

    /**
     * Check if a tile is covered by an opaque/full-ground tile along (+1, +1, -1)
     * up to first_visible_floor.
     */
    bool isTileCovered(const Domain::ChunkedMap& map, int x, int y, int z,
                       int first_visible_floor) const;

    /**
     * Check if a tile can reset shading for lighting (full ground or opaque ground item).
     */
    bool tileCanShade(const Domain::Tile* tile,
                      const Services::ClientDataService* client_data) const;

private:
    Services::ClientDataService* client_data_;
    
    struct ResolvedThing {
        const Domain::Item* item = nullptr;
        const Domain::ItemType* type = nullptr;
    };

    ResolvedThing findFirstThing(const Domain::Tile* tile, bool tile_opened) const;
    bool isTileFullGround(const Domain::Tile* tile) const;
};

} // namespace Rendering
} // namespace MapEditor
