#pragma once

#include "Domain/GamePreviewState.h"
#include "Domain/Position.h"
#include <cstdint>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Services::GamePreview {

// 8-way direction encoding shared across pathfinder, simulator, and UI
inline constexpr uint8_t DIR_NORTH = 0;
inline constexpr uint8_t DIR_EAST = 1;
inline constexpr uint8_t DIR_SOUTH = 2;
inline constexpr uint8_t DIR_WEST = 3;
inline constexpr uint8_t DIR_SOUTHWEST = 4;
inline constexpr uint8_t DIR_SOUTHEAST = 5;
inline constexpr uint8_t DIR_NORTHWEST = 6;
inline constexpr uint8_t DIR_NORTHEAST = 7;

constexpr void directionDelta(uint8_t dir, int& dx, int& dy) noexcept {
    switch (dir) {
        case DIR_NORTH:     dx = 0;  dy = -1; break;
        case DIR_EAST:      dx = 1;  dy = 0;  break;
        case DIR_SOUTH:     dx = 0;  dy = 1;  break;
        case DIR_WEST:      dx = -1; dy = 0;  break;
        case DIR_SOUTHWEST: dx = -1; dy = 1;  break;
        case DIR_SOUTHEAST: dx = 1;  dy = 1;  break;
        case DIR_NORTHWEST: dx = -1; dy = -1; break;
        case DIR_NORTHEAST: dx = 1;  dy = -1; break;
        default:            dx = 0;  dy = 0;  break;
    }
}

[[nodiscard]] constexpr bool isDiagonalDirection(uint8_t dir) noexcept {
    return dir >= DIR_SOUTHWEST && dir <= DIR_NORTHEAST;
}

[[nodiscard]] constexpr uint8_t directionToFacing4(uint8_t dir) noexcept {
    switch (dir) {
        case DIR_NORTH:     return DIR_NORTH;
        case DIR_EAST:
        case DIR_SOUTHEAST:
        case DIR_NORTHEAST: return DIR_EAST;
        case DIR_SOUTH:     return DIR_SOUTH;
        case DIR_WEST:
        case DIR_SOUTHWEST:
        case DIR_NORTHWEST: return DIR_WEST;
        default:            return DIR_SOUTH;
    }
}

[[nodiscard]] constexpr uint8_t directionFromDelta(int dx, int dy) noexcept {
    if (dx == 0 && dy < 0) return DIR_NORTH;
    if (dx > 0 && dy == 0) return DIR_EAST;
    if (dx == 0 && dy > 0) return DIR_SOUTH;
    if (dx < 0 && dy == 0) return DIR_WEST;
    if (dx < 0 && dy > 0)  return DIR_SOUTHWEST;
    if (dx > 0 && dy > 0)  return DIR_SOUTHEAST;
    if (dx < 0 && dy < 0)  return DIR_NORTHWEST;
    if (dx > 0 && dy < 0)  return DIR_NORTHEAST;
    return DIR_SOUTH;
}

[[nodiscard]] std::vector<uint8_t> findPath(
    const Domain::ChunkedMap& map,
    const Domain::Position& start,
    const Domain::Position& goal,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides& preview_overrides,
    bool no_clip,
    int max_dist_from_goal = 0,
    int max_nodes = 10000);

[[nodiscard]] inline Domain::Position projectClickToPlayerFloor(
    const Domain::Position& clicked_pos,
    int player_z) noexcept {
    const int dz = static_cast<int>(clicked_pos.z) - player_z;
    return Domain::Position{
        clicked_pos.x + dz,
        clicked_pos.y + dz,
        static_cast<int16_t>(player_z)
    };
}

} // namespace MapEditor::Services::GamePreview
