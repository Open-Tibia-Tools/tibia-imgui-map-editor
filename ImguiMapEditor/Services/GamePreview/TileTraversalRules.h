#pragma once

#include "Domain/Position.h"
#include <cstdint>
#include <unordered_set>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Services::GamePreview {

enum class RmbActionType : uint8_t {
    None,
    Teleport,
    ToggleDoor,
    ToggleHole
};

struct RmbActionResult {
    RmbActionType type = RmbActionType::None;
    Domain::Position dest{};
    uint8_t new_direction = 2;
};

struct StepTriggerResult {
    bool triggered = false;
    Domain::Position dest{};
    uint8_t new_direction = 2;
    bool snap_fade = false;
};

[[nodiscard]] uint64_t packTilePos(const Domain::Position& pos) noexcept;

[[nodiscard]] const Domain::ItemType* resolveItemType(
    const Domain::Item* item,
    const ClientDataService* client_data);

[[nodiscard]] bool isDoorType(const Domain::ItemType* type) noexcept;

[[nodiscard]] bool isDoorItem(
    const Domain::Item* item,
    const ClientDataService* client_data);

[[nodiscard]] bool isToggleableHoleId(uint32_t server_id) noexcept;

[[nodiscard]] const Domain::ItemType* resolvePreviewItemType(
    const Domain::Item* item,
    bool tile_opened,
    const ClientDataService* client_data);

[[nodiscard]] bool effectiveItemBlocksProjectile(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    bool tile_opened,
    const ClientDataService* client_data);

[[nodiscard]] bool isTileWalkable(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles,
    bool ignore_creatures = true);

[[nodiscard]] bool isTilePathable(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles);

[[nodiscard]] int getGroundSpeed(
    const Domain::Tile* tile,
    const ClientDataService* client_data);

[[nodiscard]] int getTileDrawElevation(
    const Domain::Tile* tile,
    const ClientDataService* client_data);

[[nodiscard]] int getTileElevationItemCount(
    const Domain::Tile* tile,
    const ClientDataService* client_data);

[[nodiscard]] bool hasFloorChangeDown(
    const Domain::Tile* tile,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles);

[[nodiscard]] StepTriggerResult resolveTeleportDestination(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos);

[[nodiscard]] StepTriggerResult resolveFloorChangeDestination(
    const Domain::ChunkedMap& map,
    const Domain::Position& pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles);

[[nodiscard]] StepTriggerResult resolveElevationClimb(
    const Domain::ChunkedMap& map,
    const Domain::Position& from_pos,
    const Domain::Position& to_xy_pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles);

[[nodiscard]] Domain::Position moveUpstairs(
    const Domain::ChunkedMap& map,
    const Domain::Position& from_pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles);

[[nodiscard]] RmbActionResult resolveRmbAction(
    const Domain::ChunkedMap& map,
    const Domain::Position& target_pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles);

} // namespace MapEditor::Services::GamePreview
