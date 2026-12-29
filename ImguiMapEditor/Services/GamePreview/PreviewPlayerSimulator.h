#pragma once

#include "Domain/GamePreviewState.h"
#include "Domain/Position.h"
#include <cstdint>

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Services::GamePreview {

/**
 * Pure simulation helper operating on Domain::GamePreviewState without
 * mutating ChunkedMap. Step-in triggers (floorChange / teleport) fire when
 * a walk finishes crossing cardinal_duration_ms so the player visibly lands
 * on the stair, hole, or portal tile before transitioning.
 */
class PreviewPlayerSimulator {
public:
    [[nodiscard]] static int64_t computeStepDurationMs(
        int32_t speed,
        int ground_speed,
        int client_version,
        bool is_diagonal) noexcept;

    static void update(
        Domain::GamePreviewState& state,
        const Domain::ChunkedMap& map,
        const ClientDataService* client_data,
        int client_version,
        int64_t dt_ms,
        int held_dir = -1);

    static bool requestStep(
        Domain::GamePreviewState& state,
        uint8_t dir_8way,
        const Domain::ChunkedMap& map,
        const ClientDataService* client_data,
        int client_version);

    static void turn(Domain::GamePreviewState& state, uint8_t dir_4way) noexcept;

    static bool requestAutoWalk(
        Domain::GamePreviewState& state,
        const Domain::Position& goal_pos,
        const Domain::ChunkedMap& map,
        const ClientDataService* client_data,
        int client_version);

    static bool requestRmbInteract(
        Domain::GamePreviewState& state,
        const Domain::Position& target_pos,
        const Domain::ChunkedMap& map,
        const ClientDataService* client_data,
        int client_version);

    static void changeFloorNoClip(
        Domain::GamePreviewState& state,
        int delta_z) noexcept;

    static void teleportTo(
        Domain::GamePreviewState& state,
        const Domain::Position& pos,
        const Domain::ChunkedMap* map = nullptr,
        const ClientDataService* client_data = nullptr);

private:
    static bool executeRmbActionNow(
        Domain::GamePreviewState& state,
        const Domain::Position& target_pos,
        const Domain::ChunkedMap& map,
        const ClientDataService* client_data);
};

} // namespace MapEditor::Services::GamePreview
