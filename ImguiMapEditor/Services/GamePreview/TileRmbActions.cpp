#include "Services/GamePreview/TileTraversalRules.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewItemResolver.h"

#include <limits>

namespace MapEditor::Services::GamePreview {
namespace {

bool isTopUseCandidate(const Domain::Item* item, const ClientDataService* client_data) {
    const auto* type = resolveItemType(item, client_data);
    if (!type) return true;
    return !type->isGround() && !type->isBorder() && !type->isOnBottom() && !type->isOnTop();
}

RmbActionResult checkItemRmbAction(
    const Domain::Item* item,
    const Domain::ChunkedMap& map,
    const Domain::Position& target_pos,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides& preview_overrides) {
    if (!item) return {};
    const uint32_t id = item->getServerId();
    const auto* type = resolveItemType(item, client_data);

    if (client_data) {
        const auto& catalog = client_data->getPreviewInteractions();

        if (catalog.isUpLadder(id) || catalog.isRopeSpot(id)) {
            if (target_pos.z > Config::Map::MIN_FLOOR) {
                return {
                    RmbActionType::Teleport,
                    moveUpstairs(map, target_pos, client_data, preview_overrides),
                    2
                };
            }
            return {};
        }

        if (catalog.isDownUse(id)) {
            if (target_pos.z < Config::Map::MAX_FLOOR) {
                const Domain::Position down_pos{
                    target_pos.x, target_pos.y, static_cast<int16_t>(target_pos.z + 1)
                };
                const Domain::Tile* down_tile = map.getTile(down_pos);
                const bool requires_ground = (type != nullptr && !type->isGround());
                if (down_tile && (!requires_ground || down_tile->getGround() != nullptr)) {
                    return {RmbActionType::Teleport, down_pos, 2};
                }
            }
            return {};
        }

        if (id <= std::numeric_limits<uint16_t>::max()) {
            if (const uint16_t toggled_door =
                    client_data->resolveToggledDoorId(static_cast<uint16_t>(id));
                toggled_door != 0) {
                return {RmbActionType::ToggleItem, target_pos, 2, id, toggled_door,
                        Domain::PreviewOverrideKind::ReplaceItem};
            }
        }

        if (const uint16_t light_target = catalog.resolveLightToggle(id); light_target != 0) {
            return {RmbActionType::ToggleItem, target_pos, 2, id, light_target};
        }
        if (const uint16_t lever_target = catalog.resolveLeverToggle(id); lever_target != 0) {
            return {RmbActionType::ToggleItem, target_pos, 2, id, lever_target};
        }
        if (const uint16_t hole_target = catalog.resolveOpenedHole(id); hole_target != 0) {
            return {RmbActionType::ToggleHole, target_pos, 2, id, hole_target};
        }
    }

    // Unpaired legacy type="door" fallback (excluded for explicit static_door_ids like 5302/5303).
    if (isDoorType(type) &&
        !(client_data && client_data->getPreviewInteractions().isStaticDoor(id))) {
        return {RmbActionType::ToggleItem, target_pos, 2, id, 0,
                Domain::PreviewOverrideKind::InvertDoorFlags};
    }

    return {};
}

} // namespace

RmbActionResult resolveRmbAction(
    const Domain::ChunkedMap& map,
    const Domain::Position& target_pos,
    const ClientDataService* client_data,
    const Domain::PreviewTileOverrides& preview_overrides) {
    const Domain::Tile* tile = map.getTile(target_pos);
    if (!tile) return {};

    const auto& items = tile->getItems();

    // 1. ForceUse items (top-to-bottom), matching Tile::getTopUseThing priority
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        const auto* type = resolveItemType(it->get(), client_data);
        if (type && type->hasFlag(Domain::ItemFlag::ForceUse)) {
            if (auto res = checkItemRmbAction(it->get(), map, target_pos, client_data, preview_overrides);
                res.type != RmbActionType::None) {
                return res;
            }
        }
    }

    // 2. Non-ground/border/bottom/top stacked items (top-to-bottom)
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        if (isTopUseCandidate(it->get(), client_data)) {
            if (auto res = checkItemRmbAction(it->get(), map, target_pos, client_data, preview_overrides);
                res.type != RmbActionType::None) {
                return res;
            }
        }
    }

    // 3. Remaining stacked items (top-to-bottom)
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        if (auto res = checkItemRmbAction(it->get(), map, target_pos, client_data, preview_overrides);
            res.type != RmbActionType::None) {
            return res;
        }
    }

    // 4. Ground item
    if (auto res = checkItemRmbAction(tile->getGround(), map, target_pos, client_data, preview_overrides);
        res.type != RmbActionType::None) {
        return res;
    }

    // 5. Structural rope-spot fallback: floorchange="down" directly above at (x, y, z-1)
    if (target_pos.z > Config::Map::MIN_FLOOR) {
        const Domain::Position above_pos{
            target_pos.x, target_pos.y, static_cast<int16_t>(target_pos.z - 1)
        };
        if (hasFloorChangeDown(map.getTile(above_pos), client_data, preview_overrides)) {
            return {
                RmbActionType::Teleport,
                moveUpstairs(map, target_pos, client_data, preview_overrides),
                2
            };
        }
    }

    return {};
}

} // namespace MapEditor::Services::GamePreview
