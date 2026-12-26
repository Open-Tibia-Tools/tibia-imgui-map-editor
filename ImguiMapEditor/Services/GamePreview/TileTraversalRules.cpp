#include "Services/GamePreview/TileTraversalRules.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>

namespace MapEditor::Services::GamePreview {
namespace {

constexpr int kMaxFloorChainSteps = 16;

constexpr std::array<uint32_t, 7> kToggleableHoleIds = {
    468, 481, 483, 7932, 23712, 293, 461
};

struct TileFloorFlags {
    bool any = false;
    bool down = false;
    bool north = false;
    bool south = false;
    bool east = false;
    bool west = false;
    bool north_ex = false;
    bool south_ex = false;
    bool east_ex = false;
    bool west_ex = false;

    bool hasAnyUp() const noexcept {
        return any || north || south || east || west ||
               north_ex || south_ex || east_ex || west_ex;
    }
};

void accumulateFloorFlags(
    const Domain::Item* item,
    const ClientDataService* client_data,
    bool tile_opened,
    TileFloorFlags& out) {
    if (!item) return;
    if (tile_opened && isToggleableHoleId(item->getServerId())) {
        out.any = true;
        out.down = true;
    }
    const auto* type = resolveItemType(item, client_data);
    if (!type) return;

    const bool down = type->floor_change_down || type->hasFlag(Domain::ItemFlag::FloorChangeDown);
    const bool north = type->floor_change_north || type->hasFlag(Domain::ItemFlag::FloorChangeNorth);
    const bool south = type->floor_change_south || type->hasFlag(Domain::ItemFlag::FloorChangeSouth);
    const bool east = type->floor_change_east || type->hasFlag(Domain::ItemFlag::FloorChangeEast);
    const bool west = type->floor_change_west || type->hasFlag(Domain::ItemFlag::FloorChangeWest);
    const bool any_flag = type->floor_change || type->hasFlag(Domain::ItemFlag::FloorChange);

    out.down = out.down || down;
    out.north = out.north || north;
    out.south = out.south || south;
    out.east = out.east || east;
    out.west = out.west || west;
    out.north_ex = out.north_ex || type->floor_change_north_ex;
    out.south_ex = out.south_ex || type->floor_change_south_ex;
    out.east_ex = out.east_ex || type->floor_change_east_ex;
    out.west_ex = out.west_ex || type->floor_change_west_ex;
    out.any = out.any || any_flag || down || north || south || east || west ||
              type->floor_change_north_ex || type->floor_change_south_ex ||
              type->floor_change_east_ex || type->floor_change_west_ex;
}

TileFloorFlags gatherFloorFlags(
    const Domain::Tile* tile,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles) {
    TileFloorFlags flags;
    if (!tile) return flags;
    const bool tile_opened = opened_preview_tiles.contains(packTilePos(tile->getPosition()));
    accumulateFloorFlags(tile->getGround(), client_data, tile_opened, flags);
    for (const auto& item : tile->getItems()) {
        accumulateFloorFlags(item.get(), client_data, tile_opened, flags);
    }
    return flags;
}

bool hasTeleportOnTile(const Domain::Tile* tile) {
    if (!tile) return false;
    if (const auto* ground = tile->getGround(); ground && ground->getTeleportDestination()) {
        return true;
    }
    for (const auto& item : tile->getItems()) {
        if (item && item->getTeleportDestination()) return true;
    }
    return false;
}

uint8_t cardinalDirFromDelta(int dx, int dy, uint8_t fallback) noexcept {
    if (dx == 0 && dy == 0) return fallback;
    if (std::abs(dx) >= std::abs(dy)) {
        return (dx > 0) ? uint8_t{1} : uint8_t{3};
    }
    return (dy > 0) ? uint8_t{2} : uint8_t{0};
}

} // namespace

uint64_t packTilePos(const Domain::Position& pos) noexcept {
    return pos.pack();
}

const Domain::ItemType* resolveItemType(
    const Domain::Item* item,
    const ClientDataService* client_data) {
    if (!item) return nullptr;
    if (const auto* type = item->getType()) return type;
    return client_data ? client_data->getItemTypeByServerId(item->getServerId()) : nullptr;
}

bool isDoorType(const Domain::ItemType* type) noexcept {
    return type != nullptr &&
           (type->isDoor() || type->group == Domain::ItemGroup::Door);
}

bool isDoorItem(
    const Domain::Item* item,
    const ClientDataService* client_data) {
    return isDoorType(resolveItemType(item, client_data));
}

bool isToggleableHoleId(uint32_t server_id) noexcept {
    return std::find(kToggleableHoleIds.begin(), kToggleableHoleIds.end(), server_id) !=
           kToggleableHoleIds.end();
}

const Domain::ItemType* resolvePreviewItemType(
    const Domain::Item* item,
    bool tile_opened,
    const ClientDataService* client_data) {
    const Domain::ItemType* raw_type = resolveItemType(item, client_data);
    if (!item || !tile_opened || !client_data) {
        return raw_type;
    }

    const uint32_t sid = item->getServerId();
    if (sid <= std::numeric_limits<uint16_t>::max()) {
        const auto sid16 = static_cast<uint16_t>(sid);
        if (isDoorType(raw_type)) {
            const uint16_t toggled_id = client_data->resolveToggledDoorId(sid16);
            if (toggled_id != 0) {
                if (const auto* toggled_type = client_data->getItemTypeByServerId(toggled_id)) {
                    return toggled_type;
                }
            }
        }
        if (isToggleableHoleId(sid)) {
            const uint16_t open_id = ClientDataService::resolveOpenedHoleId(sid16);
            if (open_id != 0) {
                if (const auto* open_type = client_data->getItemTypeByServerId(open_id)) {
                    return open_type;
                }
            }
        }
    }
    return raw_type;
}

bool effectiveItemBlocksProjectile(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    bool tile_opened,
    const ClientDataService* client_data) {
    if (!resolved_type) return false;
    if (tile_opened && isDoorType(resolved_type)) {
        const Domain::ItemType* raw_type = resolveItemType(item, client_data);
        if (resolved_type == raw_type) {
            // Fallback when no paired door ID exists in client_data: invert blocking.
            return !resolved_type->blocksProjectile();
        }
    }
    return resolved_type->blocksProjectile();
}

bool isTileWalkable(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles,
    bool ignore_creatures) {
    const Domain::Tile* tile = map.getTile(pos);
    if (!tile || !tile->getGround()) return false;
    if (!ignore_creatures && tile->hasCreature()) return false;

    if (const auto* gtype = resolveItemType(tile->getGround(), client_data);
        gtype && gtype->hasFlag(Domain::ItemFlag::Unpassable)) {
        return false;
    }

    const bool tile_opened = opened_preview_tiles.contains(packTilePos(pos));
    for (const auto& item : tile->getItems()) {
        if (!item) continue;
        const auto* type = resolveItemType(item.get(), client_data);
        if (!type) continue;
        if (tile_opened && isDoorItem(item.get(), client_data)) {
            const uint16_t toggled_id = client_data
                ? client_data->resolveToggledDoorId(static_cast<uint16_t>(item->getServerId()))
                : 0u;
            const auto* toggled_type =
                (toggled_id != 0 && client_data) ? client_data->getItemTypeByServerId(toggled_id) : nullptr;
            if (toggled_type) {
                if (toggled_type->hasFlag(Domain::ItemFlag::Unpassable)) {
                    return false;
                }
                continue;
            }
            // Fallback when no paired door ID exists: invert original passability.
            if (!type->hasFlag(Domain::ItemFlag::Unpassable)) {
                return false;
            }
            continue;
        }
        if (type->hasFlag(Domain::ItemFlag::Unpassable)) {
            return false;
        }
    }
    return true;
}

bool isTilePathable(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles) {
    const Domain::Tile* tile = map.getTile(pos);
    if (!tile) return false;

    if (const auto* gtype = resolveItemType(tile->getGround(), client_data);
        gtype && gtype->hasFlag(Domain::ItemFlag::BlockPathfinder)) {
        return false;
    }
    for (const auto& item : tile->getItems()) {
        const auto* type = resolveItemType(item.get(), client_data);
        if (type && type->hasFlag(Domain::ItemFlag::BlockPathfinder)) {
            return false;
        }
    }

    const TileFloorFlags floor_flags = gatherFloorFlags(tile, client_data, opened_preview_tiles);
    if (floor_flags.down || floor_flags.hasAnyUp()) return false;
    if (hasTeleportOnTile(tile)) return false;
    return true;
}

int getGroundSpeed(
    const Domain::Tile* tile,
    const ClientDataService* client_data) {
    if (!tile || !tile->getGround()) return 150;
    const auto* type = resolveItemType(tile->getGround(), client_data);
    if (!type) return 150;
    if (type->speed > 0) return static_cast<int>(type->speed);
    if (type->ground_speed > 0) return static_cast<int>(type->ground_speed);
    return 150;
}

int getTileDrawElevation(
    const Domain::Tile* tile,
    const ClientDataService* client_data) {
    if (!tile) return 0;
    int total = 0;
    if (const auto* gtype = resolveItemType(tile->getGround(), client_data)) {
        total += static_cast<int>(gtype->elevation);
    }
    for (const auto& item : tile->getItems()) {
        if (const auto* type = resolveItemType(item.get(), client_data)) {
            total += static_cast<int>(type->elevation);
        }
    }
    return std::min(total, static_cast<int>(Config::Rendering::MAX_TILE_ELEVATION));
}

int getTileElevationItemCount(
    const Domain::Tile* tile,
    const ClientDataService* client_data) {
    if (!tile) return 0;
    int count = 0;
    if (const auto* gtype = resolveItemType(tile->getGround(), client_data);
        gtype && gtype->elevation > 0) {
        ++count;
    }
    for (const auto& item : tile->getItems()) {
        if (const auto* type = resolveItemType(item.get(), client_data);
            type && type->elevation > 0) {
            ++count;
        }
    }
    return count;
}

bool hasFloorChangeDown(
    const Domain::Tile* tile,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles) {
    return gatherFloorFlags(tile, client_data, opened_preview_tiles).down;
}

StepTriggerResult resolveTeleportDestination(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos) {
    std::array<uint64_t, kMaxFloorChainSteps> visited{};
    size_t visited_count = 0;

    Domain::Position cur = pos;
    bool triggered = false;

    for (int step = 0; step < kMaxFloorChainSteps; ++step) {
        const Domain::Tile* tile = map.getTile(cur);
        if (!tile) break;

        const Domain::Position* dest = nullptr;
        const auto& items = tile->getItems();
        for (auto it = items.rbegin(); it != items.rend(); ++it) {
            if (*it && (*it)->getTeleportDestination()) {
                dest = (*it)->getTeleportDestination();
                break;
            }
        }
        if (!dest && tile->getGround()) {
            dest = tile->getGround()->getTeleportDestination();
        }
        if (!dest || !dest->isValid() || *dest == cur) break;

        const uint64_t cur_key = packTilePos(cur);
        const uint64_t dest_key = packTilePos(*dest);
        visited[visited_count++] = cur_key;

        bool cycle = false;
        for (size_t i = 0; i < visited_count; ++i) {
            if (visited[i] == dest_key) {
                cycle = true;
                break;
            }
        }
        if (cycle) break;

        cur = *dest;
        triggered = true;
        if (visited_count >= kMaxFloorChainSteps) break;
    }

    if (!triggered) {
        return {false, pos, 2, false};
    }
    const uint8_t new_dir = (pos.x > cur.x) ? uint8_t{3} : uint8_t{1};
    return {true, cur, new_dir, true};
}

StepTriggerResult resolveFloorChangeDestination(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles) {
    std::array<uint64_t, kMaxFloorChainSteps> visited{};
    size_t visited_count = 0;

    Domain::Position cur = pos;
    Domain::Position last_from = pos;
    bool triggered = false;

    for (int step = 0; step < kMaxFloorChainSteps; ++step) {
        const Domain::Tile* tile = map.getTile(cur);
        if (!tile) break;

        const TileFloorFlags flags = gatherFloorFlags(tile, client_data, opened_preview_tiles);
        Domain::Position next = cur;
        bool has_candidate = false;

        if (flags.down && cur.z < Config::Map::MAX_FLOOR) {
            int32_t dx = cur.x;
            int32_t dy = cur.y;
            const int16_t dz = static_cast<int16_t>(cur.z + 1);

            const Domain::Tile* south_down = map.getTile(dx, dy - 1, dz);
            const Domain::Tile* east_down = map.getTile(dx - 1, dy, dz);
            if (south_down && gatherFloorFlags(south_down, client_data, opened_preview_tiles).south_ex) {
                dy -= 2;
                has_candidate = (map.getTile(dx, dy, dz) != nullptr);
            } else if (east_down && gatherFloorFlags(east_down, client_data, opened_preview_tiles).east_ex) {
                dx -= 2;
                has_candidate = (map.getTile(dx, dy, dz) != nullptr);
            } else if (const Domain::Tile* down_tile = map.getTile(dx, dy, dz)) {
                const TileFloorFlags df = gatherFloorFlags(down_tile, client_data, opened_preview_tiles);
                if (df.north) ++dy;
                if (df.south) --dy;
                if (df.south_ex) dy -= 2;
                if (df.north_ex) dy += 2;
                if (df.east) --dx;
                if (df.east_ex) dx -= 2;
                if (df.west) ++dx;
                if (df.west_ex) dx += 2;
                has_candidate = (map.getTile(dx, dy, dz) != nullptr);
            }
            if (has_candidate) next = Domain::Position{dx, dy, dz};
        } else if (flags.hasAnyUp() && cur.z > Config::Map::MIN_FLOOR) {
            int32_t dx = cur.x;
            int32_t dy = cur.y;
            const int16_t dz = static_cast<int16_t>(cur.z - 1);

            if (flags.north) --dy;
            if (flags.south) ++dy;
            if (flags.east) ++dx;
            if (flags.west) --dx;
            if (flags.south_ex) dy += 2;
            if (flags.east_ex) dx += 2;
            if (flags.north_ex) dy -= 2;
            if (flags.west_ex) dx -= 2;
            if (map.getTile(dx, dy, dz) != nullptr) {
                next = Domain::Position{dx, dy, dz};
                has_candidate = true;
            }
        }

        if (!has_candidate || next == cur) break;

        const uint64_t cur_key = packTilePos(cur);
        const uint64_t next_key = packTilePos(next);
        visited[visited_count++] = cur_key;

        bool cycle = false;
        for (size_t i = 0; i < visited_count; ++i) {
            if (visited[i] == next_key) {
                cycle = true;
                break;
            }
        }
        if (cycle) break;

        last_from = cur;
        cur = next;
        triggered = true;
        if (visited_count >= kMaxFloorChainSteps) break;
    }

    if (!triggered) {
        return {false, pos, 2, false};
    }
    const uint8_t new_dir = cardinalDirFromDelta(cur.x - last_from.x, cur.y - last_from.y, 2);
    return {true, cur, new_dir, false};
}

StepTriggerResult resolveElevationClimb(
    const Domain::ChunkedMap& map,
    const Domain::Position& from_pos,
    const Domain::Position& to_xy_pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles) {
    if (to_xy_pos.z != from_pos.z) return {};
    const int dx = to_xy_pos.x - from_pos.x;
    const int dy = to_xy_pos.y - from_pos.y;
    if (std::abs(dx) + std::abs(dy) != 1) return {};

    const uint8_t dir = cardinalDirFromDelta(dx, dy, 2);

    // Climb UP: 3-parcel rule (forbidden on floor 8 -> 7 underground transition)
    if (from_pos.z != 8 && from_pos.z > Config::Map::MIN_FLOOR) {
        const Domain::Tile* from_tile = map.getTile(from_pos);
        if (getTileElevationItemCount(from_tile, client_data) >= 3 &&
            !isTileWalkable(map, to_xy_pos, client_data, opened_preview_tiles, true)) {
            const Domain::Position up_pos{
                to_xy_pos.x,
                to_xy_pos.y,
                static_cast<int16_t>(from_pos.z - 1)
            };
            if (isTileWalkable(map, up_pos, client_data, opened_preview_tiles, true)) {
                return {true, up_pos, dir, false};
            }
        }
    }

    // Climb DOWN: 3-parcel rule (forbidden on floor 7 -> 8 surface transition)
    if (from_pos.z != 7 && from_pos.z < Config::Map::MAX_FLOOR) {
        const Domain::Tile* to_tile = map.getTile(to_xy_pos);
        if (!to_tile || !to_tile->getGround()) {
            const Domain::Position down_pos{
                to_xy_pos.x,
                to_xy_pos.y,
                static_cast<int16_t>(from_pos.z + 1)
            };
            const Domain::Tile* down_tile = map.getTile(down_pos);
            if (down_tile &&
                getTileElevationItemCount(down_tile, client_data) >= 3 &&
                isTileWalkable(map, down_pos, client_data, opened_preview_tiles, true)) {
                return {true, down_pos, dir, false};
            }
        }
    }

    return {};
}

Domain::Position moveUpstairs(
    const Domain::ChunkedMap& map,
    const Domain::Position& from_pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles) {
    if (from_pos.z <= Config::Map::MIN_FLOOR) return from_pos;
    const int16_t up_z = static_cast<int16_t>(from_pos.z - 1);

    // TFS Position:moveUpstairs order: South first, then N, E, W, SW, SE, NW, NE
    static constexpr std::array<std::pair<int, int>, 8> kOffsets = {{
        {0, 1}, {0, -1}, {1, 0}, {-1, 0},
        {-1, 1}, {1, 1}, {-1, -1}, {1, -1}
    }};

    for (const auto& [ox, oy] : kOffsets) {
        const Domain::Position cand{from_pos.x + ox, from_pos.y + oy, up_z};
        if (isTileWalkable(map, cand, client_data, opened_preview_tiles, true)) {
            return cand;
        }
    }
    return Domain::Position{from_pos.x, from_pos.y + 1, up_z};
}

} // namespace MapEditor::Services::GamePreview
