#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/EditorSession.h"
#include "Application/SessionWiringService.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/MapInstance.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "UI/Windows/PaletteWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "UI/Windows/Palettes/ZonePaletteView.h"

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace MapEditor::UI {
struct PaletteWindowManagerTestAccess {
  static PaletteWindow *findWindowById(const PaletteWindowManager &mgr,
                                       uint32_t id) {
    return mgr.findWindowById(id);
  }
};
} // namespace MapEditor::UI

namespace PaletteHardcodedTestUtil {

using namespace MapEditor;

inline void requireCheck(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline AppLogic::EditorSession makeCanarySession(uint64_t id) {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(64, 64, 1525, 4, 0, 0);
  map->setFormatProfile(Domain::MapFormatProfile{
      .otbm_version = Domain::OtbmVersion::V5,
      .spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc,
      .zone_system_id = std::string(Domain::ZoneSystems::kCanary)});
  map->setZoneStore(std::make_unique<Domain::CanaryZoneStore>());
  map->addHouse(std::make_unique<Domain::House>(1));
  map->addHouse(std::make_unique<Domain::House>(2));
  map->addTown(1, "Thais", {10, 10, 7});
  map->upsertWaypoint("wpA", {12, 12, 7});
  map->addZone(7, "BossA");
  return AppLogic::EditorSession(
      std::make_unique<Domain::MapInstance>(std::move(map)), id);
}

inline AppLogic::EditorSession makeStandardSession(uint64_t id) {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(64, 64, 1098, 2, 3, 57);
  return AppLogic::EditorSession(
      std::make_unique<Domain::MapInstance>(std::move(map)), id);
}

inline AppLogic::EditorSession makeTfsSession(uint64_t id) {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(64, 64, 1098, 2, 3, 57);
  map->setFormatProfile(Domain::MapFormatProfile{
      .otbm_version = Domain::OtbmVersion::V3,
      .spawn_mode = Domain::SpawnStorageMode::Unified,
      .zone_system_id = std::string(Domain::ZoneSystems::kTfs)});
  map->setZoneStore(std::make_unique<Domain::TfsZoneStore>());
  return AppLogic::EditorSession(
      std::make_unique<Domain::MapInstance>(std::move(map)), id);
}

inline void testMultiWindowSavePrecedence() {
  auto sessionA = makeCanarySession(1);
  auto sessionB = makeStandardSession(2);

  Domain::Palette::PaletteRegistry paletteReg;
  paletteReg.registerPalette(
      std::make_unique<Domain::Palette::Palette>("Terrain"));
  Domain::Tileset::TilesetRegistry tilesetReg;
  Services::AppSettings appSettings;
  Brushes::BrushRegistry reg;
  Services::BrushSettingsService brushSettings;
  Services::Preview::BrushPreviewFactory previewFactory;
  Brushes::BrushController bc;
  bc.setBrushRegistry(&reg);
  bc.setBrushSettingsService(&brushSettings);
  bc.setPreviewFactory(&previewFactory);
  AppLogic::CanvasModeCoordinator mode(bc);

  UI::PaletteWindowManager pwm;
  pwm.setAppSettings(&appSettings);
  pwm.setModeCoordinator(&mode);
  pwm.initialize(nullptr, nullptr, &bc, tilesetReg, paletteReg, &appSettings,
                 &reg);

  SessionWiringService::handleTabSessionSwitch(nullptr, &sessionA, &bc, mode,
                                               &pwm, nullptr, nullptr);

  const uint32_t w1Id = pwm.createNewPaletteWindow("hardcoded:house");
  const uint32_t w2Id = pwm.createNewPaletteWindow("hardcoded:house");
  auto *w1 = UI::PaletteWindowManagerTestAccess::findWindowById(pwm, w1Id);
  auto *w2 = UI::PaletteWindowManagerTestAccess::findWindowById(pwm, w2Id);
  requireCheck(w1 != nullptr && w2 != nullptr &&
                   pwm.getActiveWindowId() == w2Id,
               "Expected two palette windows with w2 as MRU");

  Domain::MapBrushSessionState sHouse2;
  sHouse2.house_id = 2;
  Domain::MapBrushSessionState sHouse1;
  sHouse1.house_id = 1;

  // 1) Closed MRU window (visible_ == false) must NOT overwrite visible w1.
  w1->restoreMapSessionState(sHouse2, sessionA.getMap());
  w2->restoreMapSessionState(sHouse1, sessionA.getMap());
  w2->setVisible(false);
  mode.resetMapScopedBrushState();
  mode.setBaseTool(Core::CanvasBaseTool::Select);
  SessionWiringService::handleTabSessionSwitch(&sessionA, &sessionB, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(sessionA.getMapBrushState().house_id == 2,
               "Closed MRU palette window overwrote visible window house selection");

  // 2) Visible MRU window showing dynamic "Terrain" (inactive HousePaletteView)
  //    must NOT overwrite visible w1 actively displaying hardcoded:house.
  SessionWiringService::handleTabSessionSwitch(&sessionB, &sessionA, &bc, mode,
                                               &pwm, nullptr, nullptr);
  w2->setVisible(true);
  pwm.showOrFocusPalette("Terrain");
  requireCheck(w2->isShowingPalette("Terrain") &&
                   w1->isShowingPalette("hardcoded:house") &&
                   pwm.getActiveWindowId() == w2Id,
               "Expected w2 visible MRU on Terrain and w1 visible on House");
  w1->restoreMapSessionState(sHouse2, sessionA.getMap());
  w2->restoreMapSessionState(sHouse1, sessionA.getMap());
  mode.resetMapScopedBrushState();
  mode.setBaseTool(Core::CanvasBaseTool::Select);
  SessionWiringService::handleTabSessionSwitch(&sessionA, &sessionB, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(sessionA.getMapBrushState().house_id == 2,
               "Inactive hidden palette inside MRU window overwrote displayed palette");

  // 3) Visible MRU window actively displaying hardcoded:house beats non-MRU w1.
  SessionWiringService::handleTabSessionSwitch(&sessionB, &sessionA, &bc, mode,
                                               &pwm, nullptr, nullptr);
  w2->selectHardcodedPalette("house");
  w1->restoreMapSessionState(sHouse2, sessionA.getMap());
  w2->restoreMapSessionState(sHouse1, sessionA.getMap());
  mode.resetMapScopedBrushState();
  mode.setBaseTool(Core::CanvasBaseTool::Select);
  SessionWiringService::handleTabSessionSwitch(&sessionA, &sessionB, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(sessionA.getMapBrushState().house_id == 1,
               "Visible MRU window displaying House should take precedence");

  std::cout << "[PASS] Multi-window PaletteWindowManager save precedence\n";
}

inline void testTabSwitchEndToEnd() {
  auto sessionA = makeCanarySession(1);
  auto sessionB = makeStandardSession(2);
  auto sessionC = makeTfsSession(3);

  Domain::Palette::PaletteRegistry paletteReg;
  paletteReg.registerPalette(
      std::make_unique<Domain::Palette::Palette>("Terrain"));
  Domain::Tileset::TilesetRegistry tilesetReg;
  Services::AppSettings appSettings;
  Brushes::BrushRegistry reg;
  Services::BrushSettingsService brushSettings;
  Services::Preview::BrushPreviewFactory previewFactory;
  Brushes::BrushController bc;
  bc.setBrushRegistry(&reg);
  bc.setBrushSettingsService(&brushSettings);
  bc.setPreviewFactory(&previewFactory);
  AppLogic::CanvasModeCoordinator mode(bc);

  UI::PaletteWindowManager pwm;
  pwm.setAppSettings(&appSettings);
  pwm.setModeCoordinator(&mode);
  pwm.initialize(nullptr, nullptr, &bc, tilesetReg, paletteReg, &appSettings,
                 &reg);
  pwm.createNewPaletteWindow("hardcoded:house");

  SessionWiringService::handleTabSessionSwitch(nullptr, &sessionA, &bc, mode,
                                               &pwm, nullptr, nullptr);

  // Seed Map A entity palettes + active HouseBrush #1.
  Domain::MapBrushSessionState seedA;
  seedA.house_id = 1;
  seedA.town_id = 1;
  seedA.waypoint_name = "wpA";
  seedA.zone_id = 7;
  pwm.restoreMapSessionState(seedA);
  bc.getHouseBrush()->setHouseId(1);
  ::TestHarness::setTestBrush(bc, bc.getHouseBrush());

  // Switch A -> B: dead id=0 HouseBrush cleared + Space restore scrubbed.
  SessionWiringService::handleTabSessionSwitch(&sessionA, &sessionB, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(!bc.hasBrush() && bc.getHouseBrush()->getHouseId() == 0 &&
                   !mode.toggleSelectionTool() && !bc.hasBrush(),
               "Switching to fresh Map B must clear HouseBrush and Space restore");

  // Switch B -> A: HouseBrush #1 and entity palettes restore.
  SessionWiringService::handleTabSessionSwitch(&sessionB, &sessionA, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(bc.isCurrentBrush(bc.getHouseBrush()) &&
                   bc.getHouseBrush()->getHouseId() == 1,
               "Returning to Map A must restore HouseBrush #1");
  Domain::MapBrushSessionState checkA;
  pwm.saveMapSessionState(checkA);
  requireCheck(checkA.house_id == 1 && checkA.town_id == 1 &&
                   checkA.waypoint_name == "wpA" && checkA.zone_id == 7,
               "Returning to Map A must restore all entity palette selections");

  // HouseExit mode across tabs A -> B -> A.
  bc.getHouseExitBrush()->setHouseId(1);
  ::TestHarness::setTestBrush(bc, bc.getHouseExitBrush());
  SessionWiringService::handleTabSessionSwitch(&sessionA, &sessionB, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(sessionA.getMapBrushState().house_exit_mode &&
                   sessionA.getMapBrushState().active_brush ==
                       Domain::ActiveMapScopedBrush::HouseExit &&
                   !bc.hasBrush() && bc.getHouseExitBrush()->getHouseId() == 0,
               "HouseExit must save on A and clear on fresh Map B");
  SessionWiringService::handleTabSessionSwitch(&sessionB, &sessionA, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(bc.isCurrentBrush(bc.getHouseExitBrush()) &&
                   bc.getHouseExitBrush()->getHouseId() == 1,
               "Returning to Map A must restore active HouseExitBrush #1");
  Domain::MapBrushSessionState checkExit;
  pwm.saveMapSessionState(checkExit);
  requireCheck(checkExit.house_id == 1 && checkExit.house_exit_mode,
               "HousePaletteView must restore house_exit_mode on Map A");

  // Deleted house on Map A must not restore stale ID or brush.
  SessionWiringService::handleTabSessionSwitch(&sessionA, &sessionB, &bc, mode,
                                               &pwm, nullptr, nullptr);
  sessionA.getMap()->removeHouse(1);
  SessionWiringService::handleTabSessionSwitch(&sessionB, &sessionA, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(!bc.hasBrush() && bc.getHouseBrush()->getHouseId() == 0 &&
                   bc.getHouseExitBrush()->getHouseId() == 0,
               "Deleted house must not restore stale House/HouseExit brush");
  Domain::MapBrushSessionState checkDel;
  pwm.saveMapSessionState(checkDel);
  requireCheck(checkDel.house_id == 0,
               "Deleted house must not restore stale HousePaletteView selection");

  // Non-map-scoped FlagBrush preserved across tab switch; Space toggle
  // round-trips PZBrush rather than restoring Map A's scrubbed WaypointBrush.
  Domain::MapBrushSessionState seedHouse2;
  seedHouse2.house_id = 2;
  pwm.restoreMapSessionState(seedHouse2);
  bc.getWaypointBrush()->setWaypointName("wpA");
  ::TestHarness::setTestBrush(bc, bc.getWaypointBrush());
  ::TestHarness::setTestBrush(bc, bc.getPZBrush());
  SessionWiringService::handleTabSessionSwitch(&sessionA, &sessionB, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(bc.isCurrentBrush(bc.getPZBrush()) &&
                   mode.toggleSelectionTool() && !bc.hasBrush() &&
                   mode.toggleSelectionTool() &&
                   bc.isCurrentBrush(bc.getPZBrush()),
               "FlagBrush must stay active on Map B and round-trip via Space toggle");
  SessionWiringService::handleTabSessionSwitch(&sessionB, &sessionA, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(bc.isCurrentBrush(bc.getPZBrush()) &&
                   bc.getHouseBrush()->getHouseId() == 2,
               "FlagBrush must stay active on A while restoring house #2 in background");

  // Canary -> TFS -> Canary zones + TFS Erase (0) preservation.
  bc.getZoneBrush()->setZoneId(7, "BossA");
  ::TestHarness::setTestBrush(bc, bc.getZoneBrush());
  SessionWiringService::handleTabSessionSwitch(&sessionA, &sessionC, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(!bc.hasBrush(),
               "Canary ZoneBrush must clear when switching to fresh TFS map");
  bc.getZoneBrush()->setZoneId(0, "Clear Zones");
  ::TestHarness::setTestBrush(bc, bc.getZoneBrush());
  SessionWiringService::handleTabSessionSwitch(&sessionC, &sessionA, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(bc.isCurrentBrush(bc.getZoneBrush()) &&
                   bc.getZoneBrush()->getZoneId() == 7,
               "Switching TFS -> Canary must restore Canary ZoneBrush #7");
  SessionWiringService::handleTabSessionSwitch(&sessionA, &sessionC, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(bc.isCurrentBrush(bc.getZoneBrush()) &&
                   bc.getZoneBrush()->getZoneId() == 0,
               "Switching Canary -> TFS must preserve TFS Erase (0) ZoneBrush");

  // TownTempleBrush active during tab switch: clean cancel + no stale return.
  SessionWiringService::handleTabSessionSwitch(&sessionC, &sessionA, &bc, mode,
                                               &pwm, nullptr, nullptr);
  ::TestHarness::setTestBrush(bc, bc.getPZBrush());
  bool pickCancelled = false;
  bc.getTownTempleBrush()->beginPickMode(
      [](const Domain::Position &) {}, [&]() { pickCancelled = true; });
  ::TestHarness::setTestBrush(bc, bc.getTownTempleBrush());
  SessionWiringService::handleTabSessionSwitch(&sessionA, &sessionB, &bc, mode,
                                               &pwm, nullptr, nullptr);
  requireCheck(pickCancelled && !bc.hasBrush() &&
                   bc.getTownTempleBrush()->getTownId() == 0 &&
                   !mode.cancelTownTempleMode(),
               "Tab switch during TownTemple pick must cancel pick and clear brush");
  bool pickCancelledB = false;
  bc.getTownTempleBrush()->beginPickMode(
      [](const Domain::Position &) {}, [&]() { pickCancelledB = true; });
  ::TestHarness::setTestBrush(bc, bc.getTownTempleBrush());
  requireCheck(mode.cancelTownTempleMode() && pickCancelledB && !bc.hasBrush(),
               "TownTemple cancel on Map B must not return to stale FlagBrush from A");

  std::cout << "[PASS] End-to-end SessionWiringService tab switch regression\n";
}

inline void testZonePaletteOnActivated() {
  auto sessionCanary = makeCanarySession(10);
  auto sessionTfs = makeTfsSession(11);

  Brushes::BrushRegistry reg;
  Services::BrushSettingsService settings;
  Brushes::BrushController bc;
  bc.setBrushRegistry(&reg);
  bc.setBrushSettingsService(&settings);
  AppLogic::CanvasModeCoordinator mode(bc);

  uint16_t lastNotifiedZone = 999;
  UI::ZonePaletteView zoneView;

  // Canary: empty selection clears foreign brush.
  bc.initialize(sessionCanary.getMap(), &sessionCanary.getHistoryManager(),
                nullptr);
  UI::HardcodedPaletteContext canaryCtx;
  canaryCtx.map = sessionCanary.getMap();
  canaryCtx.history = &sessionCanary.getHistoryManager();
  canaryCtx.brushController = &bc;
  canaryCtx.modeCoordinator = &mode;
  canaryCtx.onActiveZoneChanged = [&](uint16_t id) { lastNotifiedZone = id; };

  ::TestHarness::setTestBrush(bc, bc.getPZBrush());
  zoneView.onActivated(canaryCtx);
  requireCheck(!bc.hasBrush() && lastNotifiedZone == 0,
               "Empty Canary ZonePaletteView::onActivated must clear foreign brush");

  // Canary: valid selected zone activates ZoneBrush(7).
  Domain::MapBrushSessionState canaryState;
  canaryState.zone_id = 7;
  zoneView.restoreMapSessionState(canaryState, sessionCanary.getMap());
  zoneView.onActivated(canaryCtx);
  requireCheck(bc.isCurrentBrush(bc.getZoneBrush()) &&
                   bc.getZoneBrush()->getZoneId() == 7 && lastNotifiedZone == 7,
               "Canary ZonePaletteView::onActivated with zone 7 must activate ZoneBrush");

  // TFS: active Erase (0) ZoneBrush must be preserved by onActivated.
  zoneView.onMapSessionChanged();
  bc.initialize(sessionTfs.getMap(), &sessionTfs.getHistoryManager(), nullptr);
  UI::HardcodedPaletteContext tfsCtx;
  tfsCtx.map = sessionTfs.getMap();
  tfsCtx.history = &sessionTfs.getHistoryManager();
  tfsCtx.brushController = &bc;
  tfsCtx.modeCoordinator = &mode;
  tfsCtx.onActiveZoneChanged = [&](uint16_t id) { lastNotifiedZone = id; };

  bc.getZoneBrush()->setZoneId(0, "Clear Zones");
  ::TestHarness::setTestBrush(bc, bc.getZoneBrush());
  lastNotifiedZone = 999;
  zoneView.onActivated(tfsCtx);
  requireCheck(bc.isCurrentBrush(bc.getZoneBrush()) &&
                   bc.getZoneBrush()->getZoneId() == 0 && lastNotifiedZone == 0,
               "TFS ZonePaletteView::onActivated must preserve active Erase (0) brush");

  // TFS: foreign brush with activeZoneId == 0 must be cleared.
  ::TestHarness::setTestBrush(bc, bc.getPZBrush());
  lastNotifiedZone = 999;
  zoneView.onActivated(tfsCtx);
  requireCheck(!bc.hasBrush() && lastNotifiedZone == 0,
               "TFS ZonePaletteView::onActivated with foreign brush must clear it");

  std::cout << "[PASS] ZonePaletteView::onActivated (Canary & TFS Erase 0)\n";
}

} // namespace PaletteHardcodedTestUtil
