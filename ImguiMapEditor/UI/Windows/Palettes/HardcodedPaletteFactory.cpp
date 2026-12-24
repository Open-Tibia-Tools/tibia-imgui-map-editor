#include "UI/Windows/Palettes/HardcodedPaletteFactory.h"

#include "Domain/ChunkedMap.h"
#include "UI/Windows/Palettes/AllBrushesPaletteView.h"
#include "UI/Windows/Palettes/AllItemsPaletteView.h"
#include "UI/Windows/Palettes/HousePaletteView.h"
#include "UI/Windows/Palettes/TownPaletteView.h"
#include "UI/Windows/Palettes/WaypointPaletteView.h"
#include "UI/Windows/Palettes/ZonePaletteView.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI {

std::vector<std::unique_ptr<IHardcodedPalette>> createHardcodedPalettes() {
  std::vector<std::unique_ptr<IHardcodedPalette>> out;
  out.reserve(6);
  out.push_back(std::make_unique<AllItemsPaletteView>());
  out.push_back(std::make_unique<AllBrushesPaletteView>());
  out.push_back(std::make_unique<HousePaletteView>());
  out.push_back(std::make_unique<WaypointPaletteView>());
  out.push_back(std::make_unique<ZonePaletteView>());
  out.push_back(std::make_unique<TownPaletteView>());
  return out;
}

std::vector<HardcodedPaletteDescriptor> getHardcodedPaletteDescriptors() {
  return {
      {"all_items", "All items", ICON_FA_BOXES_STACKED, ""},
      {"all_brushes", "All brushes", ICON_FA_SWATCHBOOK, ""},
      {"house", "House", ICON_FA_HOUSE, "H"},
      {"waypoint", "Waypoint", ICON_FA_FLAG, "W"},
      {"zone", "Zone", ICON_FA_VECTOR_SQUARE, ""},
      {"town", "Town", ICON_FA_CITY, "T"},
  };
}

bool isHardcodedPaletteAvailableForMap(std::string_view hardcodedId,
                                       const Domain::ChunkedMap *map) noexcept {
  if (hardcodedId == "zone") {
    return map != nullptr && map->getFormatProfile().hasZones();
  }
  return true;
}

} // namespace MapEditor::UI
