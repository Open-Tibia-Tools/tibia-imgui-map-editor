#pragma once

#include "Domain/GamePreviewState.h"
#include "Domain/Outfit.h"
#include <cstdint>

namespace MapEditor::Domain {
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Services::GamePreview {

/**
 * Pure item-definition, preview item-override substitution, and swimming outfit
 * helpers shared by gameplay traversal, floor visibility, and preview rendering.
 */

[[nodiscard]] const Domain::ItemType* resolveItemType(
    const Domain::Item* item,
    const ClientDataService* client_data);

[[nodiscard]] bool isDoorType(const Domain::ItemType* type) noexcept;

[[nodiscard]] bool isDoorItem(
    const Domain::Item* item,
    const ClientDataService* client_data);

[[nodiscard]] bool isToggleableHoleId(
    uint32_t server_id,
    const ClientDataService* client_data) noexcept;

[[nodiscard]] const Domain::ItemType* resolvePreviewItemType(
    const Domain::Item* item,
    const Domain::TileOverrideList* tile_overrides,
    const ClientDataService* client_data);

[[nodiscard]] bool effectiveItemBlocksProjectile(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    const Domain::TileOverrideList* tile_overrides);

[[nodiscard]] bool effectiveItemIsUnpassable(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    const Domain::TileOverrideList* tile_overrides);

[[nodiscard]] Domain::Outfit resolveEffectivePlayerOutfit(
    const Domain::PreviewPlayerState& player,
    const ClientDataService* client_data) noexcept;

} // namespace MapEditor::Services::GamePreview
