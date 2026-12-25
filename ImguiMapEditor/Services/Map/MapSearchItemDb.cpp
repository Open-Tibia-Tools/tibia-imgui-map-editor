#include "MapSearchService.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "Utils/AsciiStringUtils.h"
#include <cstdint>
#include <stdexcept>

namespace MapEditor::Services {

namespace {

bool matchesTypeFilter(const Domain::ItemType& item_type,
                       const Domain::Search::TypeFilter& types) {
    if (types.depot && item_type.isDepot()) return true;
    if (types.mailbox && item_type.isMailbox()) return true;
    if (types.trash_holder && item_type.isTrashHolder()) return true;
    if (types.container && item_type.isContainer()) return true;
    if (types.door && item_type.isDoor()) return true;
    if (types.magic_field && item_type.isMagicField()) return true;
    if (types.teleport && item_type.isTeleport()) return true;
    if (types.bed && item_type.isBed()) return true;
    if (types.key && item_type.isKey()) return true;
    if (types.podium && item_type.isPodium()) return true;
    if (types.weapon && (item_type.group == Domain::ItemGroup::Weapon ||
                         item_type.weapon_type != Domain::WeaponType::None)) return true;
    if (types.ammo && (item_type.group == Domain::ItemGroup::Ammunition ||
                       item_type.weapon_type == Domain::WeaponType::Ammo)) return true;
    if (types.armor && (item_type.group == Domain::ItemGroup::Armor ||
                        (item_type.slot_position & Domain::SlotPosition::Armor) != Domain::SlotPosition::None)) {
        return true;
    }
    return false;
}

bool matchesPropertyFilter(const Domain::ItemType& item_type,
                           const Domain::Search::PropertyFilter& properties) {
    if (properties.unpassable && !item_type.isBlocking()) return false;
    if (properties.unmovable && !item_type.isMoveable()) return false;
    if (properties.block_missiles && !item_type.blocksProjectile()) return false;
    if (properties.block_pathfinder && !item_type.hasFlag(Domain::ItemFlag::BlockPathfinder)) return false;
    if (properties.readable && !item_type.isReadable()) return false;
    if (properties.writeable && !item_type.isWriteable()) return false;
    if (properties.pickupable && !item_type.isPickupable()) return false;
    if (properties.stackable && !item_type.isStackable()) return false;
    if (properties.rotatable && !item_type.isRotatable()) return false;
    if (properties.hangable && !item_type.hasFlag(Domain::ItemFlag::IsHangable)) return false;
    if (properties.hook_east && !item_type.hasFlag(Domain::ItemFlag::HookEast)) return false;
    if (properties.hook_south && !item_type.hasFlag(Domain::ItemFlag::HookSouth)) return false;
    if (properties.has_elevation && !item_type.hasElevation()) return false;
    if (properties.ignore_look && !item_type.hasFlag(Domain::ItemFlag::IgnoreLook)) return false;
    if (properties.force_use && !item_type.hasFlag(Domain::ItemFlag::ForceUse)) return false;
    if (properties.allow_dist_read && !item_type.hasFlag(Domain::ItemFlag::AllowDistRead)) return false;
    if (properties.full_tile && !item_type.hasFlag(Domain::ItemFlag::FullTile)) return false;
    if (properties.client_charges && !item_type.hasFlag(Domain::ItemFlag::ClientCharges)) return false;
    if (properties.animation && !item_type.hasFlag(Domain::ItemFlag::Animation)) return false;
    if (properties.always_on_top &&
        !item_type.hasFlag(Domain::ItemFlag::AlwaysOnBottom) &&
        !item_type.hasFlag(Domain::ItemFlag::OnTop)) {
        return false;
    }
    if (properties.has_light && item_type.light_level == 0) return false;
    if (properties.has_speed && item_type.speed == 0) return false;
    if (properties.decays && item_type.decayTo == 0 && !item_type.decays()) return false;
    if (properties.has_charges && item_type.charges == 0 &&
        !item_type.extra_chargeable && !item_type.hasFlag(Domain::ItemFlag::ClientCharges)) {
        return false;
    }
    if (properties.floor_change) {
        const bool is_floor_change = item_type.floor_change ||
                                     item_type.floor_change_down ||
                                     item_type.floor_change_north ||
                                     item_type.floor_change_east ||
                                     item_type.floor_change_south ||
                                     item_type.floor_change_west;
        if (!is_floor_change) return false;
    }
    return true;
}

} // namespace

std::vector<const Domain::ItemType*> MapSearchService::searchItemDatabase(
    const std::string& query,
    const Domain::Search::TypeFilter& types,
    const Domain::Search::PropertyFilter& properties,
    size_t limit) const {

    std::vector<const Domain::ItemType*> results;
    if (!client_data_) {
        return results;
    }

    const std::string query_lower = Utils::toLowerAscii(query);
    uint16_t search_id = 0;
    bool is_numeric = false;
    if (!query.empty()) {
        try {
            const int parsed = std::stoi(query);
            if (parsed >= 0 && parsed <= 65535) {
                search_id = static_cast<uint16_t>(parsed);
                is_numeric = true;
            }
        } catch (const std::exception&) {
            is_numeric = false;
        }
    }

    for (const auto& item_type : client_data_->getItemTypes()) {
        if (results.size() >= limit) break;
        if (item_type.server_id == 0) continue;

        if (!query.empty()) {
            const bool matches_query = is_numeric
                ? (item_type.server_id == search_id || item_type.client_id == search_id)
                : matchesFuzzy(item_type.name, query_lower);
            if (!matches_query) continue;
        }

        if (types.hasAnySelected() && !matchesTypeFilter(item_type, types)) {
            continue;
        }

        if (properties.hasAnySelected() && !matchesPropertyFilter(item_type, properties)) {
            continue;
        }

        results.push_back(&item_type);
    }

    return results;
}

} // namespace MapEditor::Services
