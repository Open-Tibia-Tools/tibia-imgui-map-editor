#pragma once

#include "Domain/GamePreviewState.h"
#include "Domain/Position.h"
#include <cstdint>

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Services::GamePreview {

enum class RmbActionType : uint8_t {
    None,
    Teleport,
    ToggleItem,
    ToggleHole
};

struct RmbActionResult {
    RmbActionType type = RmbActionType::None;
    Domain::Position dest{};
    uint8_t new_direction = 2;
    uint32_t original_server_id = 0;
    uint16_t target_server_id = 0;
    Domain::PreviewOverrideKind override_kind = Domain::PreviewOverrideKind::ReplaceItem;
};

struct StepTriggerResult {
    bool triggered = false;
    Domain::Position dest{};
    uint8_t new_direction = 2;
    bool snap_fade = false;
};

[[nodiscard]] uint64_t packTilePos(const Domain::Position& pos) noexcept;

[[nodiscard]] bool isTileWalkable(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides& preview_overrides,
    bool ignore_creatures = true);

[[nodiscard]] bool isTilePathable(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides& preview_overrides);

[[nodiscard]] bool isTileSwimmable(
    const Domain::Tile* tile,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides* preview_overrides = nullptr) noexcept;

[[nodiscard]] int getGroundSpeed(
    const Domain::Tile* tile,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides* preview_overrides = nullptr);

[[nodiscard]] int getTileDrawElevation(
    const Domain::Tile* tile,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides* preview_overrides = nullptr);

[[nodiscard]] int getTileElevationItemCount(
    const Domain::Tile* tile,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides* preview_overrides = nullptr);

[[nodiscard]] bool hasFloorChangeDown(
    const Domain::Tile* tile,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides& preview_overrides);

[[nodiscard]] StepTriggerResult resolveTeleportDestination(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos);

[[nodiscard]] StepTriggerResult resolveFloorChangeDestination(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides& preview_overrides);

[[nodiscard]] StepTriggerResult resolveElevationClimb(
    const Domain::ChunkedMap& map,
    const Domain::Position& from_pos,
    const Domain::Position& to_xy_pos,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides& preview_overrides);

[[nodiscard]] Domain::Position moveUpstairs(
    const Domain::ChunkedMap& map,
    const Domain::Position& from_pos,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides& preview_overrides);

[[nodiscard]] RmbActionResult resolveRmbAction(
    const Domain::ChunkedMap& map,
    const Domain::Position& target_pos,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides& preview_overrides);

} // namespace MapEditor::Services::GamePreview
