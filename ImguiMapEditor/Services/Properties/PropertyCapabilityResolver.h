#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Services/Properties/PropertyTypes.h"
#include <string_view>

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ClientVersion;
class Item;
class ItemDefinitionStore;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Properties::PropertyCapabilityResolver {

/**
 * Resolves orthogonal, additive item capabilities using ItemDefinition,
 * live instance state fallbacks, Domain::EffectiveFormatRules, and WallBrush
 * door metadata (excluding Archway, Window, and HatchWindow from real house
 * doors).
 */
[[nodiscard]] ItemPropertyCapabilities resolveItemCapabilities(
    const Domain::Item &item, const Domain::Tile *tile,
    const Domain::ItemDefinitionStore *store,
    const Domain::EffectiveFormatRules &rules,
    const Brushes::BrushRegistry *brushes = nullptr);

/**
 * Convenience overload resolving EffectiveFormatRules from the map's
 * MapFormatProfile and MapVersion (plus optional active ClientVersion).
 */
[[nodiscard]] ItemPropertyCapabilities resolveItemCapabilities(
    const Domain::Item &item, const Domain::Tile *tile,
    const Domain::ItemDefinitionStore *store, const Domain::ChunkedMap &map,
    const Brushes::BrushRegistry *brushes = nullptr,
    const Domain::ClientVersion *client = nullptr);

/**
 * Compatibility overload for callers that only hold ChunkedMap::MapVersion:
 * synthesizes EffectiveFormatRules via Domain::resolveFormatRules().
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
