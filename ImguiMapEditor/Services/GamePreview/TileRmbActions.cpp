#include "Services/GamePreview/TileTraversalRules.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace MapEditor::Services::GamePreview {
namespace {

constexpr std::array<uint32_t, 5> kUpLadderIds = {
    1386, 3678, 5543, 22845, 22846
};
constexpr uint32_t kSewerGrateId = 430;
constexpr std::array<uint32_t, 15> kRopeSpotIds = {
    384, 418, 8278, 8592, 13189, 14435, 14436, 14857,
    15635, 19518, 24621, 24622, 24623, 24624, 26019
};

template <size_t N>
bool containsId(const std::array<uint32_t, N>& ids, uint32_t id) noexcept {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

const Domain::ItemType* resolveItemType(
    const Domain::Item* item,
    const ClientDataService* client_data) {
    if (!item) return nullptr;
    if (const auto* type = item->getType()) return type;
    return client_data ? client_data->getItemTypeByServerId(item->getServerId()) : nullptr;
}

std::string toLowerCopy(const std::string& text) {
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return out;
}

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
    const std::unordered_set<uint64_t>& opened_preview_tiles) {
    if (!item) return {};
    const uint32_t id = item->getServerId();

    if (containsId(kUpLadderIds, id)) {
        if (target_pos.z > Config::Map::MIN_FLOOR) {
            return {
                RmbActionType::Teleport,
                moveUpstairs(map, target_pos, client_data, opened_preview_tiles),
                2
            };
        }
        return {};
    }

    if (id == kSewerGrateId) {
        if (target_pos.z < Config::Map::MAX_FLOOR) {
            const Domain::Position down_pos{
                target_pos.x, target_pos.y, static_cast<int16_t>(target_pos.z + 1)
            };
            if (map.getTile(down_pos)) {
                return {RmbActionType::Teleport, down_pos, 2};
            }
        }
        return {};
    }

    if (containsId(kRopeSpotIds, id)) {
        if (target_pos.z > Config::Map::MIN_FLOOR) {
            return {
                RmbActionType::Teleport,
                moveUpstairs(map, target_pos, client_data, opened_preview_tiles),
                2
            };
        }
        return {};
    }

    const auto* type = resolveItemType(item, client_data);
    if (type && !type->description.empty()) {
        if (toLowerCopy(type->description).find("hole in the ceiling") != std::string::npos) {
            if (target_pos.z > Config::Map::MIN_FLOOR) {
                return {
                    RmbActionType::Teleport,
                    moveUpstairs(map, target_pos, client_data, opened_preview_tiles),
                    2
                };
            }
            return {};
        }
    }

    if (isDoorItem(item, client_data)) {
        return {RmbActionType::ToggleDoor, target_pos, 2};
    }

    if (isToggleableHoleId(id)) {
        return {RmbActionType::ToggleHole, target_pos, 2};
    }

    return {};
}

} // namespace

RmbActionResult resolveRmbAction(
    const Domain::ChunkedMap& map,
    const Domain::Position& target_pos,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles) {
    const Domain::Tile* tile = map.getTile(target_pos);
    if (!tile) return {};

    const auto& items = tile->getItems();

    // 1. ForceUse items (top-to-bottom), matching Tile::getTopUseThing priority
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        const auto* type = resolveItemType(it->get(), client_data);
        if (type && type->hasFlag(Domain::ItemFlag::ForceUse)) {
            if (auto res = checkItemRmbAction(it->get(), map, target_pos, client_data, opened_preview_tiles);
                res.type != RmbActionType::None) {
                return res;
            }
        }
    }

    // 2. Non-ground/border/bottom/top stacked items (top-to-bottom)
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        if (isTopUseCandidate(it->get(), client_data)) {
            if (auto res = checkItemRmbAction(it->get(), map, target_pos, client_data, opened_preview_tiles);
                res.type != RmbActionType::None) {
                return res;
            }
        }
    }

    // 3. Remaining stacked items (top-to-bottom)
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        if (auto res = checkItemRmbAction(it->get(), map, target_pos, client_data, opened_preview_tiles);
            res.type != RmbActionType::None) {
            return res;
        }
    }

    // 4. Ground item
    if (auto res = checkItemRmbAction(tile->getGround(), map, target_pos, client_data, opened_preview_tiles);
        res.type != RmbActionType::None) {
        return res;
    }

    // 5. Structural rope-spot fallback: floor_change_down directly above at (x, y, z-1)
    if (target_pos.z > Config::Map::MIN_FLOOR) {
        const Domain::Position above_pos{
            target_pos.x, target_pos.y, static_cast<int16_t>(target_pos.z - 1)
        };
        if (hasFloorChangeDown(map.getTile(above_pos), client_data, opened_preview_tiles)) {
            return {
                RmbActionType::Teleport,
                moveUpstairs(map, target_pos, client_data, opened_preview_tiles),
                2
            };
        }
    }

    return {};
}

} // namespace MapEditor::Services::GamePreview
