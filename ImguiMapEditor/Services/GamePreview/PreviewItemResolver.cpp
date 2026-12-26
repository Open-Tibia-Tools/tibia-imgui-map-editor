#include "Services/GamePreview/PreviewItemResolver.h"

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"

#include <algorithm>
#include <array>
#include <limits>

namespace MapEditor::Services::GamePreview {
namespace {

constexpr std::array<uint32_t, 7> kToggleableHoleIds = {
    468, 481, 483, 7932, 23712, 293, 461
};

} // namespace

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

namespace {

bool effectiveDoorAwareFlag(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    Domain::ItemFlag flag,
    bool tile_opened,
    const ClientDataService* client_data) {
    if (!resolved_type) return false;
    const bool has_flag = resolved_type->hasFlag(flag);
    if (tile_opened && isDoorType(resolved_type)) {
        const Domain::ItemType* raw_type = resolveItemType(item, client_data);
        if (resolved_type == raw_type) {
            // Fallback when no paired door ID exists in client_data: invert flag.
            return !has_flag;
        }
    }
    return has_flag;
}

} // namespace

bool effectiveItemBlocksProjectile(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    bool tile_opened,
    const ClientDataService* client_data) {
    return effectiveDoorAwareFlag(
        item, resolved_type, Domain::ItemFlag::BlockMissiles, tile_opened, client_data);
}

bool effectiveItemIsUnpassable(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    bool tile_opened,
    const ClientDataService* client_data) {
    return effectiveDoorAwareFlag(
        item, resolved_type, Domain::ItemFlag::Unpassable, tile_opened, client_data);
}

} // namespace MapEditor::Services::GamePreview
