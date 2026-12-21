#pragma once

#include "Core/TileIndicatorTypes.h"

namespace MapEditor {

namespace Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
} // namespace Domain

namespace Brushes {
class IBrush;
} // namespace Brushes

namespace Services {
class ClientDataService;
class TechnicalItemRegistry;
} // namespace Services

namespace UI::Utils {

// Resolves a TileIndicatorType for an item definition using TechnicalItemRegistry.
[[nodiscard]] Core::TileIndicatorType
resolveItemIndicator(const Domain::ItemType *type,
                     const Services::ClientDataService *clientData,
                     const Services::TechnicalItemRegistry *techRegistry) noexcept;

// Resolves a TileIndicatorType for any brush (tool badges + technical RAW items).
[[nodiscard]] Core::TileIndicatorType
resolveBrushIndicator(const Brushes::IBrush *brush,
                      const Services::ClientDataService *clientData,
                      const Services::TechnicalItemRegistry *techRegistry) noexcept;

} // namespace UI::Utils
} // namespace MapEditor
