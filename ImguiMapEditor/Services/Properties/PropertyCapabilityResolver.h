#pragma once

#include "Domain/ChunkedMap.h"
#include "Services/Properties/PropertyTypes.h"
#include <string_view>

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class Item;
class ItemDefinitionStore;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Properties::PropertyCapabilityResolver {

/**
 * Resolves orthogonal, additive item capabilities using ItemDefinition,
 * live instance state fallbacks, OTBM/OTB version gates, and WallBrush door
 * metadata (excluding Archway, Window, and HatchWindow from real house doors).
 */
[[nodiscard]] ItemPropertyCapabilities resolveItemCapabilities(
    const Domain::Item &item, const Domain::Tile *tile,
    const Domain::ItemDefinitionStore *store,
    const Domain::ChunkedMap::MapVersion &version,
    const Brushes::BrushRegistry *brushes = nullptr);

/**
 * Returns the canonical RME Redux modal window title for an item's resolved
 * capabilities.
 */
[[nodiscard]] std::string_view
resolveModalDisplayTitle(const ItemPropertyCapabilities &caps) noexcept;

} // namespace MapEditor::Services::Properties::PropertyCapabilityResolver
