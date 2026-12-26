#include "Services/GamePreview/PreviewItemResolver.h"

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"

namespace MapEditor::Services::GamePreview {
namespace {

[[nodiscard]] bool effectiveDoorAwareFlag(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    Domain::ItemFlag flag,
    const Domain::TileOverrideList* tile_overrides) noexcept {
    if (!resolved_type) return false;
    const bool has_flag = resolved_type->hasFlag(flag);
    if (item && tile_overrides && isDoorType(resolved_type)) {
        if (const auto* ov =
                Domain::PreviewTileOverrides::findInTile(tile_overrides, item->getServerId());
            ov && ov->kind == Domain::PreviewOverrideKind::InvertDoorFlags) {
            return !has_flag;
        }
    }
    return has_flag;
}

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

bool isToggleableHoleId(
    uint32_t server_id,
    const ClientDataService* client_data) noexcept {
    return client_data != nullptr &&
           client_data->getPreviewInteractions().isOpenableHole(server_id);
}

const Domain::ItemType* resolvePreviewItemType(
    const Domain::Item* item,
    const Domain::TileOverrideList* tile_overrides,
    const ClientDataService* client_data) {
    const Domain::ItemType* raw_type = resolveItemType(item, client_data);
    if (!item || !tile_overrides || !client_data) {
        return raw_type;
    }

    const auto* ov =
        Domain::PreviewTileOverrides::findInTile(tile_overrides, item->getServerId());
    if (!ov || ov->kind != Domain::PreviewOverrideKind::ReplaceItem || ov->target_server_id == 0) {
        return raw_type;
    }

    if (const auto* override_type = client_data->getItemTypeByServerId(ov->target_server_id)) {
        return override_type;
    }
    return raw_type;
}

bool effectiveItemBlocksProjectile(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    const Domain::TileOverrideList* tile_overrides) {
    return effectiveDoorAwareFlag(
        item, resolved_type, Domain::ItemFlag::BlockMissiles, tile_overrides);
}

bool effectiveItemIsUnpassable(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    const Domain::TileOverrideList* tile_overrides) {
    return effectiveDoorAwareFlag(
        item, resolved_type, Domain::ItemFlag::Unpassable, tile_overrides);
}

Domain::Outfit resolveEffectivePlayerOutfit(
    const Domain::PreviewPlayerState& player,
    const ClientDataService* client_data) noexcept {
    if (player.swimming && client_data) {
        const auto& catalog = client_data->getPreviewInteractions();
        const uint16_t swim_look = catalog.getSwimLookType();
        if (catalog.isSwimmingEnabled() && swim_look > 0 &&
            client_data->getOutfitData(swim_look) != nullptr) {
            return Domain::Outfit{
                .lookType = swim_look,
                .lookItem = 0,
                .lookHead = player.outfit.lookHead,
                .lookBody = player.outfit.lookBody,
                .lookLegs = player.outfit.lookLegs,
                .lookFeet = player.outfit.lookFeet,
                .lookAddons = 0,
                .lookMount = 0,
            };
        }
    }
    return player.outfit;
}

} // namespace MapEditor::Services::GamePreview
