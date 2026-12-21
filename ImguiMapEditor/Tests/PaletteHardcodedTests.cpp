#include "Domain/ChunkedMap.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Services/AppSettings.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "UI/Windows/Palettes/HardcodedPaletteFactory.h"
#include "UI/Windows/Palettes/ZonePaletteView.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testHardcodedPaletteRegistryAndZoneAvailability() {
  const auto palettes = UI::createHardcodedPalettes();
  require(palettes.size() == 5, "Expected 5 hardcoded palettes");

  std::unordered_set<std::string> ids;
  for (const auto &p : palettes) {
    ids.insert(std::string(p->id()));
  }
  for (const char *expected :
       {"all_items", "house", "waypoint", "zone", "town"}) {
    require(ids.contains(expected),
            std::string("Missing hardcoded palette: ") + expected);
  }

  Domain::ChunkedMap noZonesMap;
  Domain::MapFormatProfile noZoneProfile;
  noZoneProfile.zone_system_id.clear();
  noZonesMap.setFormatProfile(noZoneProfile);

  Domain::ChunkedMap canaryMap;
  Domain::MapFormatProfile canaryProfile;
  canaryProfile.zone_system_id = "canary";
  canaryMap.setFormatProfile(canaryProfile);

  Domain::ChunkedMap tfsMap;
  Domain::MapFormatProfile tfsProfile;
  tfsProfile.zone_system_id = "tfs";
  tfsMap.setFormatProfile(tfsProfile);

  UI::ZonePaletteView zoneView;
  UI::HardcodedPaletteContext ctx;
  ctx.map = nullptr;
  require(!zoneView.isAvailable(ctx), "Zone must be hidden with null map");
  ctx.map = &noZonesMap;
  require(!zoneView.isAvailable(ctx), "Zone must be hidden with no-zone map");
  ctx.map = &canaryMap;
  require(zoneView.isAvailable(ctx), "Zone must be visible with canary map");
  ctx.map = &tfsMap;
  require(zoneView.isAvailable(ctx), "Zone must be visible with tfs map");

  std::cout << "[PASS] Hardcoded palette factory & Zone availability\n";
}

void testPaletteWindowManagerMultiInstanceAndPersistence() {
  Domain::Palette::PaletteRegistry paletteReg;
  paletteReg.registerPalette(
      std::make_unique<Domain::Palette::Palette>("Terrain"));
  paletteReg.registerPalette(
      std::make_unique<Domain::Palette::Palette>("Raw"));
  Domain::Tileset::TilesetRegistry tilesetReg;
  Services::AppSettings settings;
  Domain::ChunkedMap canaryMap;
  Domain::MapFormatProfile canaryProfile;
  canaryProfile.zone_system_id = "canary";
  canaryMap.setFormatProfile(canaryProfile);

  // Legacy CSV restore: "Terrain,Raw"
  settings.openPaletteNames = "Terrain,Raw";
  UI::PaletteWindowManager mgr;
  mgr.setAppSettings(&settings);
  mgr.initialize(nullptr, nullptr, nullptr, tilesetReg, paletteReg, &settings,
                 nullptr);
  mgr.setMapSession(&canaryMap, nullptr);
  mgr.restoreState();
  require(mgr.getWindowCount() == 2, "Expected 2 windows from legacy CSV");
  require(mgr.isPaletteWindowVisible("Terrain"), "Terrain should be visible");
  require(mgr.isPaletteWindowVisible("Raw"), "Raw should be visible");

  // Second restoreState() (tab switch) must NOT duplicate windows!
  mgr.restoreState();
  require(mgr.getWindowCount() == 2, "restoreState() duplicated windows!");

  // MRU switch to hardcoded:house reuses active window instead of spawning #3.
  mgr.showOrFocusPalette("hardcoded:house");
  require(mgr.getWindowCount() == 2, "showOrFocusPalette spawned extra window");
  require(mgr.isPaletteWindowVisible("hardcoded:house"),
          "hardcoded:house should be visible");

  // New Palette spawns window #3.
  const uint32_t thirdId = mgr.createNewPaletteWindow("hardcoded:town");
  require(thirdId == 3 && mgr.getWindowCount() == 3,
          "createNewPaletteWindow failed");
  require(mgr.isPaletteWindowVisible("hardcoded:town"),
          "hardcoded:town should be visible");

  // toggleShowPalettes hides all then restores all.
  mgr.toggleShowPalettes();
  require(!mgr.arePalettesVisible(), "toggleShowPalettes should hide all");
  mgr.toggleShowPalettes();
  require(mgr.arePalettesVisible(), "toggleShowPalettes should restore all");

  // Save & restore new CSV format ("Terrain,hardcoded:house,hardcoded:town").
  mgr.saveState();
  require(settings.openPaletteNames.find("hardcoded:house") != std::string::npos,
          "Saved CSV missing hardcoded:house");
  require(settings.openPaletteNames.find("hardcoded:town") != std::string::npos,
          "Saved CSV missing hardcoded:town");

  UI::PaletteWindowManager mgr2;
  mgr2.setAppSettings(&settings);
  mgr2.initialize(nullptr, nullptr, nullptr, tilesetReg, paletteReg, &settings,
                  nullptr);
  mgr2.setMapSession(&canaryMap, nullptr);
  mgr2.restoreState();
  require(mgr2.getWindowCount() == 3, "Restored manager window count mismatch");
  require(mgr2.isPaletteWindowVisible("hardcoded:house"),
          "Restored hardcoded:house missing");
  require(mgr2.isPaletteWindowVisible("hardcoded:town"),
          "Restored hardcoded:town missing");

  // Zone availability follows bound map.
  require(mgr2.isHardcodedPaletteAvailable("zone"),
          "Zone should be available on Canary map");
  mgr2.unbindSession();
  require(!mgr2.isHardcodedPaletteAvailable("zone"),
          "Zone must be unavailable after unbindSession");

  std::cout << "[PASS] PaletteWindowManager multi-instance & persistence\n";
}

} // namespace

int main() {
  try {
    testHardcodedPaletteRegistryAndZoneAvailability();
    testPaletteWindowManagerMultiInstanceAndPersistence();
    std::cout << "PaletteHardcodedTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "PaletteHardcodedTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
