#pragma once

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
 * Pure item-definition and In-Game Preview substitution helpers shared by
 * gameplay traversal, floor visibility, and preview tile rendering.
 */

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

[[nodiscard]] bool effectiveItemIsUnpassable(
    const Domain::Item* item,
    const Domain::ItemType* resolved_type,
    bool tile_opened,
    const ClientDataService* client_data);

} // namespace MapEditor::Services::GamePreview
