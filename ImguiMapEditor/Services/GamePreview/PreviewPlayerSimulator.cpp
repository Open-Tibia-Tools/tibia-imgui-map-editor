#include "Services/GamePreview/PreviewPlayerSimulator.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewPathfinder.h"
#include "Services/GamePreview/TileTraversalRules.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace MapEditor::Services::GamePreview {
namespace {

constexpr int64_t kIdleGraceMs = 50;

int chebyshevDist(const Domain::Position& a, const Domain::Position& b) noexcept {
    return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

void clearWalkState(Domain::PreviewPlayerState& player) noexcept {
    player.walking = false;
    player.diagonal_step = false;
    player.step_duration_ms = 0;
    player.cardinal_duration_ms = 0;
    player.walk_elapsed_ms = 0;
    player.walk_offset_x = 0.0f;
    player.walk_offset_y = 0.0f;
}

void applyStepOffset(Domain::PreviewPlayerState& player) noexcept {
    int dx = 0;
    int dy = 0;
    directionDelta(player.last_step_dir, dx, dy);

    const double cardinal_ms = static_cast<double>(std::max<int64_t>(1, player.cardinal_duration_ms));
    const float t = std::clamp(
        static_cast<float>(static_cast<double>(player.walk_elapsed_ms) / cardinal_ms),
        0.0f, 1.0f);
    const float remaining_px = Config::Rendering::TILE_SIZE * (1.0f - t);
    player.walk_offset_x = -static_cast<float>(dx) * remaining_px;
    player.walk_offset_y = -static_cast<float>(dy) * remaining_px;
    player.current_elevation = player.to_elevation;
}

void applyStepTileEffects(
    Domain::GamePreviewState& state,
    const Domain::Position& left_pos,
    const Domain::ChunkedMap& map,
    const ClientDataService* client_data) {
    auto& player = state.player;
    if (left_pos != player.pos) {
        player.preview_overrides.clearStepSwitchesAt(packTilePos(left_pos));
    }

    const Domain::Tile* cur_tile = map.getTile(player.pos);
    player.swimming = !player.no_clip &&
                      isTileSwimmable(cur_tile, client_data, &player.preview_overrides);
    if (player.no_clip || !cur_tile || !client_data) {
        return;
    }

    const Domain::Item* ground = cur_tile->getGround();
    if (!ground) return;
    const uint32_t gid = ground->getServerId();
    const auto& catalog = client_data->getPreviewInteractions();

    if (const uint16_t switch_target = catalog.resolvePressureSwitchToggle(gid);
        switch_target != 0) {
        player.preview_overrides.setStepSwitch(packTilePos(player.pos), gid, switch_target);
    }
    if (const auto snow = catalog.resolveSnowFootprint(gid); snow.has_value()) {
        player.preview_overrides.setTimedItem(
            packTilePos(player.pos), gid, snow->target_id, snow->duration_ms);
    }
}

void moveWithTrigger(
    Domain::GamePreviewState& state,
    const StepTriggerResult& trig,
    const Domain::ChunkedMap& map,
    const ClientDataService* client_data) {
    auto& player = state.player;
    const Domain::Position old_pos = player.pos;
    player.pos = trig.dest;
    if (trig.snap_fade) {
        player.prev_pos = trig.dest;
    } else {
        player.prev_pos = old_pos;
    }
    if (trig.dest.x != old_pos.x || trig.dest.y != old_pos.y) {
        player.direction = trig.new_direction;
    }
    const float elev = static_cast<float>(
        getTileDrawElevation(map.getTile(trig.dest), client_data, &player.preview_overrides));
    player.to_elevation = elev;
    player.current_elevation = elev;
    clearWalkState(player);
    player.auto_walk_path.clear();
    player.has_pending_rmb = false;
    player.walk_anim_ms = 0;
    player.last_cardinal_duration_ms = 0;
    player.idle_grace_ms = 0;
    applyStepTileEffects(state, old_pos, map, client_data);
}

bool tryStepInTriggers(
    Domain::GamePreviewState& state,
    const Domain::ChunkedMap& map,
    const ClientDataService* client_data) {
    if (state.player.no_clip) return false;
    if (const auto floor_res = resolveFloorChangeDestination(
            map, state.player.pos, client_data, state.player.preview_overrides);
        floor_res.triggered) {
        moveWithTrigger(state, floor_res, map, client_data);
        return true;
    }
    if (const auto tp_res = resolveTeleportDestination(map, state.player.pos); tp_res.triggered) {
        moveWithTrigger(state, tp_res, map, client_data);
        return true;
    }
    return false;
}

} // namespace

int64_t PreviewPlayerSimulator::computeStepDurationMs(
    int32_t speed,
    int ground_speed,
    int client_version,
    bool is_diagonal) noexcept {
    const int gs = std::max(1, ground_speed);
    const int32_t clamped_speed = std::clamp(speed, 10, 1500);

    double calc_speed = static_cast<double>(clamped_speed);
    if (client_version >= 981) {
        calc_speed = std::max(
            1.0,
            std::floor(857.36 * std::log(clamped_speed / 2.0 + 261.29) - 4795.01 + 0.5));
    }

    int64_t duration = static_cast<int64_t>((1000.0 * static_cast<double>(gs)) / calc_speed);
    if (client_version >= 860) {
        duration = ((duration + 49) / 50) * 50;
    }
    if (is_diagonal) {
        duration *= (client_version > 810) ? 3 : 2;
    }
    return std::max<int64_t>(1, duration);
}

void PreviewPlayerSimulator::update(
    Domain::GamePreviewState& state,
    const Domain::ChunkedMap& map,
    const ClientDataService* client_data,
    int client_version,
    int64_t dt_ms,
    int held_dir) {
    auto& player = state.player;
    int64_t remaining_ms = std::max<int64_t>(0, dt_ms);
    player.preview_overrides.tickTimed(remaining_ms);
    if (player.no_clip) {
        player.swimming = false;
        player.preview_overrides.clearAllStepSwitches();
    } else if (!player.walking || player.walk_elapsed_ms >= player.cardinal_duration_ms) {
        player.swimming = isTileSwimmable(
            map.getTile(player.pos), client_data, &player.preview_overrides);
    }

    auto startNextStepIfReady = [&]() -> bool {
        if (player.has_pending_rmb &&
            player.pos.z == player.pending_rmb_pos.z &&
            chebyshevDist(player.pos, player.pending_rmb_pos) <= 1) {
            const Domain::Position target = player.pending_rmb_pos;
            player.has_pending_rmb = false;
            player.auto_walk_path.clear();
            executeRmbActionNow(state, target, map, client_data);
            return false;
        }
        if (!player.auto_walk_path.empty()) {
            const uint8_t next_dir = player.auto_walk_path.front();
            player.auto_walk_path.erase(player.auto_walk_path.begin());
            if (!requestStep(state, next_dir, map, client_data, client_version)) {
                player.auto_walk_path.clear();
                player.has_pending_rmb = false;
                return false;
            }
            return true;
        }
        if (held_dir >= 0 && held_dir <= DIR_NORTHEAST) {
            return requestStep(state, static_cast<uint8_t>(held_dir), map, client_data, client_version);
        }
        return false;
    };

    if (!player.walking) {
        if (!startNextStepIfReady()) {
            if (remaining_ms > 0 && player.idle_grace_ms > 0) {
                player.idle_grace_ms = std::max<int64_t>(0, player.idle_grace_ms - remaining_ms);
                if (player.idle_grace_ms == 0) {
                    player.walk_anim_ms = 0;
                    player.last_cardinal_duration_ms = 0;
                }
            }
            return;
        }
    }

    // Carry overflow_ms directly into consecutive steps for zero dead frames.
    constexpr int kMaxStepsPerTick = 8;
    for (int iter = 0; iter < kMaxStepsPerTick && player.walking; ++iter) {
        const int64_t step_dur = std::max<int64_t>(1, player.step_duration_ms);
        const int64_t step_left = std::max<int64_t>(0, step_dur - player.walk_elapsed_ms);
        const int64_t advance = std::min(remaining_ms, step_left);
        const int64_t prev_elapsed = player.walk_elapsed_ms;
        player.walk_elapsed_ms += advance;
        remaining_ms -= advance;

        const bool in_diag_pause =
            player.diagonal_step && prev_elapsed >= player.cardinal_duration_ms;
        if (!in_diag_pause) {
            const int64_t anim_end = player.diagonal_step
                ? std::min(player.walk_elapsed_ms, player.cardinal_duration_ms)
                : player.walk_elapsed_ms;
            player.walk_anim_ms += std::max<int64_t>(0, anim_end - prev_elapsed);
        }

        applyStepOffset(player);

        // Fire step-out/step-in effects & triggers once the visual step reaches destination.
        if (prev_elapsed < player.cardinal_duration_ms &&
            player.walk_elapsed_ms >= player.cardinal_duration_ms) {
            player.walk_offset_x = 0.0f;
            player.walk_offset_y = 0.0f;
            player.current_elevation = player.to_elevation;
            applyStepTileEffects(state, player.prev_pos, map, client_data);
            if (tryStepInTriggers(state, map, client_data)) {
                return;
            }
        }

        if (player.walk_elapsed_ms < step_dur) {
            break;
        }

        player.last_cardinal_duration_ms = player.cardinal_duration_ms;
        clearWalkState(player);
        player.current_elevation = player.to_elevation;
        player.idle_grace_ms = kIdleGraceMs;

        if (!startNextStepIfReady()) {
            if (remaining_ms > 0 && player.idle_grace_ms > 0) {
                player.idle_grace_ms = std::max<int64_t>(0, player.idle_grace_ms - remaining_ms);
                if (player.idle_grace_ms == 0) {
                    player.walk_anim_ms = 0;
                    player.last_cardinal_duration_ms = 0;
                }
            }
            break;
        }
        if (remaining_ms <= 0) {
            break;
        }
    }
}

bool PreviewPlayerSimulator::requestStep(
    Domain::GamePreviewState& state,
    uint8_t dir_8way,
    const Domain::ChunkedMap& map,
    const ClientDataService* client_data,
    int client_version) {
    auto& player = state.player;
    if (player.walking || dir_8way > DIR_NORTHEAST) return false;

    int dx = 0;
    int dy = 0;
    directionDelta(dir_8way, dx, dy);
    if (dx == 0 && dy == 0) return false;

    const Domain::Position next_pos{player.pos.x + dx, player.pos.y + dy, player.pos.z};
    if (!next_pos.isValid()) return false;

    if (!player.no_clip) {
        if (!isTileWalkable(map, next_pos, client_data, player.preview_overrides, true)) {
            if (const auto climb = resolveElevationClimb(
                    map, player.pos, next_pos, client_data, player.preview_overrides);
                climb.triggered) {
                moveWithTrigger(state, climb, map, client_data);
                return true;
            }
            return false;
        }
    }

    const bool is_diag = isDiagonalDirection(dir_8way);
    const Domain::Tile* next_tile = map.getTile(next_pos);
    const int ground_speed = player.no_clip
        ? 150
        : getGroundSpeed(next_tile, client_data, &player.preview_overrides);

    const Domain::Position old_pos = player.pos;
    player.prev_pos = old_pos;
    player.pos = next_pos;
    player.spawned = true;
    player.direction = directionToFacing4(dir_8way);
    player.last_step_dir = dir_8way;
    player.walking = true;
    player.diagonal_step = is_diag;
    player.cardinal_duration_ms = computeStepDurationMs(player.speed, ground_speed, client_version, false);
    player.last_cardinal_duration_ms = player.cardinal_duration_ms;
    player.step_duration_ms = computeStepDurationMs(player.speed, ground_speed, client_version, is_diag);
    player.walk_elapsed_ms = 0;
    player.idle_grace_ms = 0;
    player.walk_offset_x = -static_cast<float>(dx) * Config::Rendering::TILE_SIZE;
    player.walk_offset_y = -static_cast<float>(dy) * Config::Rendering::TILE_SIZE;
    player.to_elevation = static_cast<float>(
        getTileDrawElevation(next_tile, client_data, &player.preview_overrides));
    player.current_elevation = player.to_elevation;

    if (player.cardinal_duration_ms <= 0) {
        player.walk_offset_x = 0.0f;
        player.walk_offset_y = 0.0f;
        applyStepTileEffects(state, old_pos, map, client_data);
        tryStepInTriggers(state, map, client_data);
    }
    return true;
}

void PreviewPlayerSimulator::turn(Domain::GamePreviewState& state, uint8_t dir_4way) noexcept {
    if (dir_4way <= DIR_WEST) {
        state.player.direction = dir_4way;
    }
}

bool PreviewPlayerSimulator::requestAutoWalk(
    Domain::GamePreviewState& state,
    const Domain::Position& goal_pos,
    const Domain::ChunkedMap& map,
    const ClientDataService* client_data,
    int client_version) {
    auto& player = state.player;
    player.has_pending_rmb = false;

    const Domain::Position projected = projectClickToPlayerFloor(goal_pos, player.pos.z);
    auto path = findPath(map, player.pos, projected, client_data,
                         player.preview_overrides, player.no_clip, 0);
    if (path.empty()) {
        player.auto_walk_path.clear();
        return false;
    }

    player.auto_walk_path = std::move(path);
    if (!player.walking) {
        const uint8_t first_dir = player.auto_walk_path.front();
        player.auto_walk_path.erase(player.auto_walk_path.begin());
        if (!requestStep(state, first_dir, map, client_data, client_version)) {
            player.auto_walk_path.clear();
            return false;
        }
    }
    return true;
}

bool PreviewPlayerSimulator::requestRmbInteract(
    Domain::GamePreviewState& state,
    const Domain::Position& target_pos,
    const Domain::ChunkedMap& map,
    const ClientDataService* client_data,
    int client_version) {
    auto& player = state.player;
    const Domain::Position projected = projectClickToPlayerFloor(target_pos, player.pos.z);

    if (chebyshevDist(player.pos, projected) <= 1) {
        player.auto_walk_path.clear();
        player.has_pending_rmb = false;
        return executeRmbActionNow(state, projected, map, client_data);
    }

    auto path = findPath(map, player.pos, projected, client_data,
                         player.preview_overrides, player.no_clip, 1);
    if (path.empty()) {
        return false;
    }

    player.auto_walk_path = std::move(path);
    player.has_pending_rmb = true;
    player.pending_rmb_pos = projected;

    if (!player.walking) {
        const uint8_t first_dir = player.auto_walk_path.front();
        player.auto_walk_path.erase(player.auto_walk_path.begin());
        if (!requestStep(state, first_dir, map, client_data, client_version)) {
            player.auto_walk_path.clear();
            player.has_pending_rmb = false;
            return false;
        }
    }
    return true;
}

void PreviewPlayerSimulator::changeFloorNoClip(
    Domain::GamePreviewState& state,
    int delta_z) noexcept {
    auto& player = state.player;
    const int new_z = std::clamp(
        static_cast<int>(player.pos.z) + delta_z,
        static_cast<int>(Config::Map::MIN_FLOOR),
        static_cast<int>(Config::Map::MAX_FLOOR));
    if (new_z == player.pos.z) return;

    player.prev_pos = player.pos;
    player.pos.z = static_cast<int16_t>(new_z);
    player.spawned = true;
    player.swimming = false;
    player.preview_overrides.clearAllStepSwitches();
    clearWalkState(player);
    player.auto_walk_path.clear();
    player.has_pending_rmb = false;
    player.walk_anim_ms = 0;
    player.last_cardinal_duration_ms = 0;
    player.idle_grace_ms = 0;
}

void PreviewPlayerSimulator::teleportTo(
    Domain::GamePreviewState& state,
    const Domain::Position& pos,
    const Domain::ChunkedMap* map,
    const ClientDataService* client_data) {
    auto& player = state.player;
    player.pos = pos;
    player.prev_pos = pos;
    player.spawned = true;
    player.swimming = false;
    player.preview_overrides.clearAllStepSwitches();
    clearWalkState(player);
    player.auto_walk_path.clear();
    player.has_pending_rmb = false;
    player.walk_anim_ms = 0;
    player.last_cardinal_duration_ms = 0;
    player.idle_grace_ms = 0;
    if (map) {
        const float elev = static_cast<float>(
            getTileDrawElevation(map->getTile(pos), client_data, &player.preview_overrides));
        player.to_elevation = elev;
        player.current_elevation = elev;
        applyStepTileEffects(state, pos, *map, client_data);
    }
}

bool PreviewPlayerSimulator::executeRmbActionNow(
    Domain::GamePreviewState& state,
    const Domain::Position& target_pos,
    const Domain::ChunkedMap& map,
    const ClientDataService* client_data) {
    auto& player = state.player;
    const RmbActionResult action =
        resolveRmbAction(map, target_pos, client_data, player.preview_overrides);
    if (action.type == RmbActionType::None) return false;

    switch (action.type) {
        case RmbActionType::Teleport: {
            const StepTriggerResult trig{true, action.dest, action.new_direction, false};
            moveWithTrigger(state, trig, map, client_data);
            return true;
        }
        case RmbActionType::ToggleItem: {
            (void)player.preview_overrides.toggleItem(
                packTilePos(target_pos), action.original_server_id,
                action.target_server_id, action.override_kind);
            return true;
        }
        case RmbActionType::ToggleHole: {
            const bool opened = player.preview_overrides.toggleItem(
                packTilePos(target_pos), action.original_server_id, action.target_server_id);
            if (!opened) {
                return true;
            }
            if (!player.no_clip && player.pos == target_pos) {
                if (const auto floor_res = resolveFloorChangeDestination(
                        map, player.pos, client_data, player.preview_overrides);
                    floor_res.triggered) {
                    moveWithTrigger(state, floor_res, map, client_data);
                }
            }
            return true;
        }
        case RmbActionType::None:
            break;
    }
    return false;
}

} // namespace MapEditor::Services::GamePreview
