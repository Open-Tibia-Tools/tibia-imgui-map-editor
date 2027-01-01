#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tile.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "Tests/PaletteHardcodedTabTests.h"
#include "Tests/AllBrushesPaletteTests.h"
#include "Tests/AllItemsPaletteTests.h"
#include "Tests/PaletteModalDrainTests.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include "UI/Windows/Palettes/HardcodedPaletteFactory.h"
#include "UI/Windows/Palettes/HousePaletteView.h"
#include "UI/Windows/Palettes/TownPaletteView.h"
#include "UI/Windows/Palettes/WaypointPaletteView.h"
#include "UI/Windows/Palettes/ZonePaletteView.h"
#include "Tests/TestEntry.h"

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
  require(palettes.size() == 6, "Expected 6 hardcoded palettes");

  std::unordered_set<std::string> ids;
  for (const auto &p : palettes) {
    ids.insert(std::string(p->id()));
  }
  for (const char *expected :
       {"all_items", "all_brushes", "house", "waypoint", "zone", "town"}) {
    require(ids.contains(expected),
            std::string("Missing hardcoded palette: ") + expected);
  }

  const auto descs = UI::getHardcodedPaletteDescriptors();
  require(descs.size() == palettes.size(),
          "Hardcoded palette descriptors count mismatch");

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
  require(mgr.findWindowById(1) != nullptr && mgr.findWindowById(2) != nullptr &&
              mgr.findWindowById(3) == nullptr,
          "Expected 2 windows from legacy CSV");
  require(mgr.isPaletteWindowVisible("Terrain"), "Terrain should be visible");
  require(mgr.isPaletteWindowVisible("Raw"), "Raw should be visible");

  // Second restoreState() (tab switch) must NOT duplicate windows!
  mgr.restoreState();
  require(mgr.findWindowById(1) != nullptr && mgr.findWindowById(2) != nullptr &&
              mgr.findWindowById(3) == nullptr,
          "restoreState() duplicated windows!");

  // MRU switch to hardcoded:house reuses active window instead of spawning #3.
  mgr.showOrFocusPalette("hardcoded:house");
  require(mgr.findWindowById(3) == nullptr,
          "showOrFocusPalette spawned extra window");
  require(mgr.isPaletteWindowVisible("hardcoded:house"),
          "hardcoded:house should be visible");

  // New Palette spawns window #3.
  const uint32_t thirdId = mgr.createNewPaletteWindow("hardcoded:town");
  require(thirdId == 3 && mgr.findWindowById(3) != nullptr &&
              mgr.findWindowById(4) == nullptr,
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
  require(mgr2.findWindowById(1) != nullptr &&
              mgr2.findWindowById(2) != nullptr &&
              mgr2.findWindowById(3) != nullptr &&
              mgr2.findWindowById(4) == nullptr,
          "Restored manager window count mismatch");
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

void testPaletteSwitchClearsForeignBrushAndTownTempleReturn() {
  Domain::ItemDefinitionStore itemStore;
  Domain::ItemType groundType;
  groundType.server_id = 100;
  groundType.client_id = 100;
  groundType.group = Domain::ItemGroup::Ground;
  itemStore.setItems({groundType});

  Domain::ChunkedMap map;
  map.createNew(64, 64, 1098, 2, 3, 57);
  const Domain::Position groundPos{10, 10, 7};
  auto *tile = map.getOrCreateTile(groundPos);
  auto g = std::make_unique<Domain::Item>(100);
  g->setType(itemStore.getItemTypeByServerId(100));
  tile->setGround(std::move(g));
  map.addTown(1, "Thais", {14, 14, 7});
  map.upsertWaypoint("wp1", {12, 12, 7});

  Domain::History::HistoryManager hist;
  Brushes::BrushRegistry reg;
  Services::BrushSettingsService settings;
  Brushes::BrushController bc;
  bc.setBrushRegistry(&reg);
  bc.setBrushSettingsService(&settings);
  bc.initialize(&map, &hist, nullptr);
  AppLogic::CanvasModeCoordinator mode(bc);

  UI::HardcodedPaletteContext ctx;
  ctx.map = &map;
  ctx.history = &hist;
  ctx.brushController = &bc;
  ctx.modeCoordinator = &mode;

  // WaypointBrush active -> switch to Towns palette -> clears foreign brush!
  bc.getWaypointBrush()->setWaypointName("wp1");
  ::TestHarness::setTestBrush(bc, bc.getWaypointBrush());
  require(bc.isCurrentBrush(bc.getWaypointBrush()), "WaypointBrush not active");

  UI::TownPaletteView townView;
  townView.onActivated(ctx);
  require(!bc.hasBrush(),
          "TownPaletteView::onActivated must clear foreign WaypointBrush");

  // Click Set Temple -> apply on map -> must NOT bounce back to WaypointBrush!
  bc.getTownTempleBrush()->setTownId(1, "Thais");
  ::TestHarness::setTestBrush(bc, bc.getTownTempleBrush());
  require(bc.isCurrentBrush(bc.getTownTempleBrush()),
          "TownTempleBrush not activated");
  require(bc.applyBrush(groundPos), "TownTempleBrush apply failed");
  require(map.getTown(1)->temple_position == groundPos && !bc.hasBrush(),
          "TownTempleBrush completion from Towns must clear brush, not bounce to Waypoint");

  // Start Set Temple again from Towns and press Esc (cancelTownTempleMode):
  // must also leave !hasBrush() instead of restoring stale WaypointBrush!
  bc.getTownTempleBrush()->setTownId(1, "Thais");
  ::TestHarness::setTestBrush(bc, bc.getTownTempleBrush());
  require(mode.cancelTownTempleMode() && !bc.hasBrush(),
          "TownTempleBrush Esc cancel from Towns must leave no active brush");

  // Pick from Map started while holding FlagBrush MUST restore FlagBrush on
  // pick AND on Esc cancel!
  ::TestHarness::setTestBrush(bc, bc.getPZBrush());
  Domain::Position picked{};
  bool cancelled = false;
  bc.getTownTempleBrush()->beginPickMode(
      [&](const Domain::Position &p) { picked = p; },
      [&]() { cancelled = true; });
  ::TestHarness::setTestBrush(bc, bc.getTownTempleBrush());
  require(bc.applyBrush(groundPos) && picked == groundPos && !cancelled &&
              bc.isCurrentBrush(bc.getPZBrush()),
          "Pick from Map must restore active FlagBrush on pick");

  cancelled = false;
  bc.getTownTempleBrush()->beginPickMode(
      [&](const Domain::Position &p) { picked = p; },
      [&]() { cancelled = true; });
  ::TestHarness::setTestBrush(bc, bc.getTownTempleBrush());
  require(mode.cancelTownTempleMode() && cancelled &&
              bc.isCurrentBrush(bc.getPZBrush()),
          "Pick from Map Esc cancel must restore active FlagBrush");

  // Other entity palettes clear foreign brush when nothing selected, and
  // activate their own brush when a valid entity is selected.
  UI::HousePaletteView houseView;
  houseView.onActivated(ctx);
  require(!bc.hasBrush(), "Empty HousePaletteView::onActivated must clear foreign brush");

  ::TestHarness::setTestBrush(bc, bc.getPZBrush());
  UI::WaypointPaletteView wpView;
  wpView.onActivated(ctx);
  require(!bc.hasBrush(), "Empty WaypointPaletteView::onActivated must clear foreign brush");

  Domain::MapBrushSessionState wpState;
  wpState.waypoint_name = "wp1";
  wpView.restoreMapSessionState(wpState, &map);
  wpView.onActivated(ctx);
  require(bc.isCurrentBrush(bc.getWaypointBrush()) &&
              bc.getWaypointBrush()->getWaypointName() == "wp1",
          "WaypointPaletteView::onActivated with selected waypoint must activate WaypointBrush");

  std::cout << "[PASS] Palette onActivated brush clearing & TownTemple return target\n";
}

void testWaypointDirectDeleteBrushClearAndRmbSafeDeferred() {
  Domain::ChunkedMap map;
  map.createNew(64, 64, 1098);
  require(map.upsertWaypoint("wp1", Domain::Position{10, 10, 7}), "upsert wp1");
  require(map.upsertWaypoint("wp2", Domain::Position{11, 10, 7}), "upsert wp2");
  require(map.upsertWaypoint("wp3", Domain::Position{12, 10, 7}), "upsert wp3");

  Domain::History::HistoryManager hist;
  Services::BrushSettingsService settings;
  Brushes::BrushController bc;
  bc.setBrushSettingsService(&settings);
  bc.initialize(&map, &hist, nullptr);
  AppLogic::CanvasModeCoordinator mode(bc);

  UI::WaypointPaletteView wpView;
  UI::HardcodedPaletteContext ctx;
  ctx.map = &map;
  ctx.history = &hist;
  ctx.brushController = &bc;
  ctx.modeCoordinator = &mode;

  // Select wp1 and activate WaypointBrush("wp1")
  Domain::MapBrushSessionState wpState;
  wpState.waypoint_name = "wp1";
  wpView.restoreMapSessionState(wpState, &map);
  wpView.onActivated(ctx);
  require(bc.isCurrentBrush(bc.getWaypointBrush()) &&
              bc.getWaypointBrush()->getWaypointName() == "wp1",
          "Precondition: WaypointBrush active with wp1");

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  auto step = [&]() {
    TestHarness::runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(320.0f, 360.0f), ImGuiCond_Always);
      if (ImGui::Begin("##WpTestHost")) {
        const float body_h =
            std::max(120.0f, ImGui::GetContentRegionAvail().y -
                                 wpView.footerHeight(ctx) - 8.0f);
        if (ImGui::BeginChild("##WpBodyWrap", ImVec2(0.0f, body_h))) {
          wpView.renderBody(ctx, false);
        }
        ImGui::EndChild();
        wpView.renderFooter(ctx);
      }
      ImGui::End();
    });
  };
  step();
  step();

  // 1) Footer Remove must delete wp1, clear selectedName_, AND clear active WaypointBrush
  //    (regression guard against const std::string& aliasing selectedName_).
  ImGuiWindow *host = PropertiesUiTestSupport::findWindowContaining("##WpTestHost");
  require(host != nullptr, "##WpTestHost must exist");
  PropertiesUiTestSupport::activateItem(
      host, host->GetID(ICON_FA_CIRCLE_MINUS " Remove"), step);
  require(map.getWaypointByName("wp1") == nullptr &&
              map.getWaypoints().size() == 2u,
          "Footer Remove must delete selected waypoint immediately");
  require(bc.getWaypointBrush()->getWaypointName().empty() && !bc.hasBrush(),
          "Footer Remove must clear active WaypointBrush without selectedName_ aliasing");
  require(!hist.undo(&map).empty() && map.getWaypointByName("wp1") != nullptr &&
              map.getWaypoints().size() == 3u,
          "Footer Remove must be 1-step Ctrl+Z undoable");
  require(!hist.redo(&map).empty() && map.getWaypointByName("wp1") == nullptr &&
              map.getWaypoints().size() == 2u,
          "Footer Remove must redo cleanly");
  require(!hist.undo(&map).empty() && map.getWaypointByName("wp1") != nullptr &&
              map.getWaypoints().size() == 3u,
          "Footer Remove undo must restore all 3 waypoints before RMB Delete test");

  // 2) RMB context menu Delete on first card in a 3-waypoint list must defer
  //    deletion until after ImGuiListClipper exits (no UAF/invalidation).
  step();
  const std::string first_wp = map.getWaypoints().front().name;
  ImGuiWindow *list_win = PropertiesUiTestSupport::findWindowByLeaf("##WaypointList");
  require(list_win != nullptr, "##WaypointList child must exist");
  const float card_x = (list_win->InnerRect.Min.x + list_win->InnerRect.Max.x) * 0.5f;
  const float card0_y = list_win->InnerRect.Min.y + 18.0f;
  ImGuiWindow *popup =
      PropertiesUiTestSupport::openContextPopupAt(step, card_x, card0_y);
  require(popup != nullptr, "RMB on waypoint card 0 must open context menu");
  PropertiesUiTestSupport::activateItem(popup, popup->GetID("Delete"), step);
  step();
  require(map.getWaypoints().size() == 2u &&
              map.getWaypointByName(first_wp) == nullptr,
          "RMB Delete must delete first waypoint safely without invalidating clipper");
  require(!hist.undo(&map).empty() && map.getWaypoints().size() == 3u &&
              map.getWaypointByName(first_wp) != nullptr,
          "RMB Delete must be 1-step Ctrl+Z undoable");
  require(!hist.redo(&map).empty() && map.getWaypoints().size() == 2u &&
              map.getWaypointByName(first_wp) == nullptr,
          "RMB Delete must redo cleanly");

  std::cout << "[PASS] WaypointPaletteView direct Remove brush-clear & deferred RMB Delete\n";
}

} // namespace

TME_TEST_MAIN(PaletteHardcodedTests) {
  try {
    testHardcodedPaletteRegistryAndZoneAvailability();
    testPaletteWindowManagerMultiInstanceAndPersistence();
    AllBrushesTestUtil::testAllBrushesCatalogXmlOnlyAndStubFiltering();
    AllBrushesTestUtil::testAllBrushesShowUnassignedFilter();
    AllBrushesTestUtil::testBrushRegistryClearMaterialsPreservesExternalBrushes();
    AllBrushesTestUtil::testJumpToBrushXmlPriorityAndAllBrushesFallback();
    AllItemsTestUtil::testAllItemsHardFilterAndPlaceholderClassification();
    AllItemsTestUtil::testAllItemsPaletteViewDefaultOnToggleAndCaching();
    PaletteHardcodedTestUtil::testMultiWindowSavePrecedence();
    PaletteHardcodedTestUtil::testTabSwitchEndToEnd();
    PaletteHardcodedTestUtil::testZonePaletteOnActivated();
    testPaletteSwitchClearsForeignBrushAndTownTempleReturn();
    testWaypointDirectDeleteBrushClearAndRmbSafeDeferred();
    PaletteModalDrainTestUtil::testConfirmationAndEditHouseModalDrain();
    PaletteModalDrainTestUtil::testTwoWindowZonePaletteIsolatedModalsAndDrain();
    PaletteModalDrainTestUtil::testTownEditDialogPickResetNoReopenOnMapB();
    PaletteModalDrainTestUtil::testRemainingModalsAndCustomZoneClone();
    std::cout << "PaletteHardcodedTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "PaletteHardcodedTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
