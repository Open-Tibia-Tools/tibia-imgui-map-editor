#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Rendering/Selection/BucketRegionPreview.h"
#include "BrushActivationRotationTests.h"
#include "BucketFillTestHelpers.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Application/Coordination/MapBrushFeedbackCoordinator.h"
#include "Brushes/Types/WallBrush.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Core/CanvasToolTypes.h"
#include "Core/KeyCodes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapInstance.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/ConfigService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/SettingsRegistry.h"
#include "Services/ViewSettings.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Map/MapPanel.h"
#include "UI/Map/Tools/CanvasToolRouter.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "Tests/TestEntry.h"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>

namespace {

using namespace BucketFillTestHelpers;
using namespace MapEditor;
using namespace MapEditor::Core;
using MapEditor::Domain::Selection::SelectionEntry;
using namespace MapEditor::UI::Tools;

void testToolStateAndMagicWandCoexistence() {
  BrushRegistry reg;
  auto g1Ptr = std::make_unique<GroundBrush>("grass", 100, reg);
  g1Ptr->addGroundItem(100, 10);
  auto *g1 = g1Ptr.get();
  reg.addBrush(std::move(g1Ptr));

  auto g2Ptr = std::make_unique<GroundBrush>("sand", 101, reg);
  g2Ptr->addGroundItem(101, 10);
  auto *g2 = g2Ptr.get();
  reg.addBrush(std::move(g2Ptr));

  auto map = std::make_unique<ChunkedMap>();
  map->createNew(20, 20, 1098);
  for (int32_t x = 1; x <= 4; ++x) {
    map->getOrCreateTile({x, 2, 7})->emplaceGround(100, nullptr);
  }

  HistoryManager hist;
  Services::BrushSettingsService settings;
  Services::Preview::PreviewService preview;
  Services::Selection::SelectionService selection;

  BrushController ctrl;
  ctrl.initialize(map.get(), &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  ctrl.setSelectionService(&selection);
  AppLogic::CanvasModeCoordinator mode(ctrl);

  check(ctrl.getActiveTool() == CanvasBaseTool::Select,
        "Initial active tool must be Select");
  ::TestHarness::setTestBrush(ctrl, g1);
  check(ctrl.getActiveTool() == CanvasBaseTool::Paint,
        "setBrush from Select must transition to Paint");

  // Selection survives brush changes (no forced clear).
  selection.addEntity(SelectionEntry::forGround({1, 2, 7}, 100u));
  ::TestHarness::setTestBrush(ctrl, g2);
  check(!selection.isEmpty() && selection.isGroundSelected({1, 2, 7}),
        "Changing brush must preserve SelectionService");

  // Bucket mode persists across brush swaps and Space resume (with cleared PreviewService).
  check(mode.toggleBucketMode() &&
            ctrl.getActiveTool() == CanvasBaseTool::Bucket,
        "toggleBucketMode must enter Bucket");
  ::TestHarness::setTestBrush(ctrl, g1);
  check(ctrl.getActiveTool() == CanvasBaseTool::Bucket && !preview.hasPreview(),
        "setBrush in Bucket mode must remain in Bucket with PreviewService cleared");
  check(mode.toggleSelectionTool() &&
            ctrl.getActiveTool() == CanvasBaseTool::Select,
        "Space must switch Bucket -> Select");
  check(mode.toggleSelectionTool() &&
            ctrl.getActiveTool() == CanvasBaseTool::Bucket,
        "Space from Select must resume last Paint/Bucket tool (Bucket)");

  // Magic Wand preserves active brush & Bucket tool.
  auto doc = std::make_unique<Domain::MapInstance>(std::move(map));
  AppLogic::EditorSession session(std::move(doc), 1);
  AppLogic::CanvasModeCoordinator sessionMode(
      ctrl, {.isPasting = [&session]() { return session.isPasting(); },
             .cancelPaste = [&session]() { session.cancelPaste(); },
             .hasSelection =
                 [&session]() { return !session.getSelectionService().isEmpty(); },
             .clearSelection =
                 [&session]() { session.getSelectionService().clear(); }});
  Domain::SelectionSettings selSettings;
  selSettings.magic_wand_mode =
      static_cast<int>(Domain::MagicWandMode::Neighbour);
  Controllers::MapInputController inputCtrl(
      selSettings, nullptr,
      std::make_unique<AppLogic::MapBrushFeedbackCoordinator>());
  inputCtrl.setBrushController(&ctrl);
  inputCtrl.setModeCoordinator(&sessionMode);
  ctrl.initialize(session.getMap(), &session.getHistoryManager(), nullptr);
  ctrl.setSelectionService(&session.getSelectionService());
  ::TestHarness::setTestBrush(ctrl, g2);
  check(sessionMode.toggleBucketMode(), "Re-enter Bucket");
  DummyCamera cam;
  const size_t picked =
      inputCtrl.onMagicWandClick(cam, {2, 2, 7}, {1.0f, 1.0f}, 0, &session, 0);
  check(picked > 0 && ctrl.hasBrush() &&
            ctrl.getActiveTool() == CanvasBaseTool::Bucket &&
            !session.getSelectionService().isEmpty(),
        "Magic Wand click must select without clearing brush or Bucket mode");

  // Unsupported brush (Waypoint) reports NotAllowed cursor spec.
  ::TestHarness::setTestBrush(ctrl, ctrl.getWaypointBrush());
  check(ctrl.getActiveTool() == CanvasBaseTool::Bucket,
        "Waypoint pick stays in Bucket mode");
  const auto wpSpec = ctrl.getActiveCursorSpec();
  check(wpSpec.has_value() && wpSpec->kind == CanvasCursorKind::NotAllowed &&
            wpSpec->badgeText.find("unsupported") != std::string::npos,
        "Unsupported brush in Bucket mode must yield NotAllowed CursorSpec");

  // Tool router priority stack: Paste > TownTemple > MagicWand > Bucket.
  const auto wandState = sessionMode.resolveState(Core::CanvasFrameInput{
      .isHovered = true,
      .magicWandInputActive = true,
  });
  check(wandState.isMagicWandActive() && !wandState.isBucketActive(),
        "Held Tab must override Bucket with MagicWand");
  ::TestHarness::setTestBrush(ctrl, ctrl.getTownTempleBrush());
  const auto ttState = sessionMode.resolveState(Core::CanvasFrameInput{
      .isHovered = true,
      .magicWandInputActive = true,
  });
  check(ttState.activeOverride == CanvasToolOverride::TownTemplePick,
        "TownTemplePick must outrank spring-loaded MagicWand");
  sessionMode.cancelTownTempleMode();
  sessionMode.setBaseTool(CanvasBaseTool::Select);
}

void testStyleASelectionMaskAndContextMenuFill() {
  BrushRegistry reg;
  auto srcPtr = std::make_unique<GroundBrush>("src", 200, reg);
  srcPtr->addGroundItem(200, 10);
  reg.addBrush(std::move(srcPtr));

  auto dstPtr = std::make_unique<GroundBrush>("dst", 201, reg);
  dstPtr->addGroundItem(201, 10);
  auto *dst = dstPtr.get();
  reg.addBrush(std::move(dstPtr));

  auto mapPtr = std::make_unique<ChunkedMap>();
  mapPtr->createNew(16, 16, 1098);
  for (int32_t x = 1; x <= 6; ++x) {
    mapPtr->getOrCreateTile({x, 5, 7})->emplaceGround(200, nullptr);
  }
  mapPtr->getOrCreateTile({3, 5, 6})->emplaceGround(200, nullptr);
  auto doc = std::make_unique<Domain::MapInstance>(std::move(mapPtr));
  AppLogic::EditorSession session(std::move(doc), 2);
  ChunkedMap &map = *session.getMap();
  HistoryManager &hist = session.getHistoryManager();
  auto &selection = session.getSelectionService();

  Services::BrushSettingsService settings;
  settings.setAutoBorder(false);
  Domain::SelectionSettings selSettings;
  Controllers::MapInputController inputCtrl(
      selSettings, nullptr,
      std::make_unique<AppLogic::MapBrushFeedbackCoordinator>());

  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&session.getPreviewService());
  ctrl.setSelectionService(&selection);
  AppLogic::CanvasModeCoordinator mode(ctrl);
  inputCtrl.setBrushController(&ctrl);
  inputCtrl.setModeCoordinator(&mode);

  selection.addEntity(SelectionEntry::forGround({2, 5, 7}, 200u));
  selection.addEntity(SelectionEntry::forGround({3, 5, 7}, 200u));
  selection.addEntity(SelectionEntry::forGround({3, 5, 6}, 200u));

  ::TestHarness::setTestBrush(ctrl, dst);
  check(mode.toggleBucketMode(), "Enter Bucket with active mask");
  DummyCamera cam;

  // Hovering OUTSIDE live SelectionService mask seamlessly previews normal unmasked fill.
  inputCtrl.updateBucketPreview(cam, {6, 5, 7}, false, false, &session);
  const auto *pvOut = inputCtrl.getBucketPreview();
  check(pvOut && pvOut->valid && !pvOut->outside_selection_mask &&
            pvOut->total_matched_count == 6,
        "Hovering outside live Selection Mask must preview unmasked flood fill");
  const auto outSpec = ctrl.getActiveCursorSpec();
  check(outSpec.has_value() && outSpec->kind == CanvasCursorKind::Bucket,
        "Hovering outside live Selection Mask must show Bucket cursor, not NotAllowed");

  // Hovering & clicking INSIDE live mask fills ONLY the 3 selected tiles across floors.
  inputCtrl.updateBucketPreview(cam, {2, 5, 7}, false, false, &session);
  const auto *pvIn = inputCtrl.getBucketPreview();
  check(pvIn && pvIn->valid && !pvIn->outside_selection_mask &&
            pvIn->total_matched_count == 3,
        "Hovering inside live mask must preview exactly 3 masked tiles");
  check(ctrl.confirmBucketAt({2, 5, 7}).applied,
        "Confirm inside mask must succeed");
  check(map.getTile({2, 5, 7})->getGround()->getServerId() == 201 &&
            map.getTile({3, 5, 7})->getGround()->getServerId() == 201 &&
            map.getTile({3, 5, 6})->getGround()->getServerId() == 201 &&
            map.getTile({4, 5, 7})->getGround()->getServerId() == 200,
        "Masked fill must modify only selected multi-floor tiles");

  check(!hist.undo(&map).empty() &&
            map.getTile({2, 5, 7})->getGround()->getServerId() == 200 &&
            map.getTile({3, 5, 6})->getGround()->getServerId() == 200,
        "Masked fill undo must restore all floors");
  check(ctrl.confirmBucketAt({6, 5, 7}) &&
            map.getTile({1, 5, 7})->getGround()->getServerId() == 201 &&
            map.getTile({6, 5, 7})->getGround()->getServerId() == 201 &&
            map.getTile({3, 5, 6})->getGround()->getServerId() == 200,
        "Clicking outside live Selection Mask must apply unmasked flood fill");
  check(!hist.undo(&map).empty() &&
            map.getTile({6, 5, 7})->getGround()->getServerId() == 200,
        "Unmasked flood fill undo must restore z=7 tiles");

  // Explicit programmatic mask enforces strict masking (outside_selection_mask / no-op).
  Services::Map::Fill::BucketRegionResult maskRes;
  const Position explicitMask[1] = {{2, 5, 7}};
  check(!Services::Map::Fill::BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = dst,
             .cursor_pos = {6, 5, 7},
             .viewport_bounds = {0, 0, 15, 15},
             .selection_mask = explicitMask},
            maskRes) &&
            maskRes.outside_selection_mask,
        "Explicit mask must flag outside_selection_mask when hovering outside");
  check(!ctrl.confirmBucketAt({6, 5, 7}, 0, explicitMask) &&
            map.getTile({6, 5, 7})->getGround()->getServerId() == 200,
        "Clicking outside explicit mask must be a safe no-op");

  // Context Menu Fill Selection works even in Select mode.
  mode.setBaseTool(CanvasBaseTool::Select);
  check(ctrl.getActiveTool() == CanvasBaseTool::Select &&
            ctrl.getEffectiveBrushForFill() == dst,
        "getEffectiveBrushForFill must remember last brush in Select mode");
  const auto fillSelRes = ctrl.applyFillToSelection(selection.getPositions());
  check(fillSelRes && !fillSelRes.summary.empty() &&
            map.getTile({2, 5, 7})->getGround()->getServerId() == 201 &&
            map.getTile({3, 5, 6})->getGround()->getServerId() == 201 &&
            map.getTile({1, 5, 7})->getGround()->getServerId() == 200,
        "Context menu applyFillToSelection must work in Select mode");
}

void testMultiFloorWallSwapSelectionMask() {
  BrushRegistry reg;
  auto srcPtr = std::make_unique<WallBrush>("wall_src", 1000, reg);
  registerBasicWall(*srcPtr);
  auto *src = srcPtr.get();
  reg.addBrush(std::move(srcPtr));

  auto dstPtr = std::make_unique<WallBrush>("wall_dst", 2000, reg);
  dstPtr->addWallItem(WallAlign::Pole, 2000, 10);
  dstPtr->addWallItem(WallAlign::Horizontal, 2001, 10);
  dstPtr->addWallItem(WallAlign::Vertical, 2002, 10);
  dstPtr->addWallItem(WallAlign::NorthwestDiagonal, 2003, 10);
  dstPtr->addWallItem(WallAlign::NortheastDiagonal, 2004, 10);
  dstPtr->addWallItem(WallAlign::SouthwestDiagonal, 2005, 10);
  dstPtr->addWallItem(WallAlign::SoutheastDiagonal, 2006, 10);
  auto *dst = dstPtr.get();
  reg.addBrush(std::move(dstPtr));

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  map.getOrCreateTile({3, 3, 7})->addItemDirect(makeOwned(reg, *src, 1000));
  map.getOrCreateTile({4, 3, 7})->addItemDirect(makeOwned(reg, *src, 1000));
  map.getOrCreateTile({3, 3, 6})->addItemDirect(makeOwned(reg, *src, 1000));

  HistoryManager hist;
  Services::BrushSettingsService settings;
  Services::Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);
  ::TestHarness::setTestBrush(ctrl, dst);
  check(mode.toggleBucketMode(), "Enter Bucket");

  const Position mask[2] = {{3, 3, 7}, {3, 3, 6}};
  check(ctrl.confirmBucketAt({3, 3, 7}, 0, mask).applied,
        "Multi-floor masked wall swap must succeed");
  check(dst->ownsItem(map.getTile({3, 3, 7})->getItem(0)) &&
            dst->ownsItem(map.getTile({3, 3, 6})->getItem(0)) &&
            src->ownsItem(map.getTile({4, 3, 7})->getItem(0)),
        "Masked wall swap must swap only masked tiles across floors");
  check(!hist.undo(&map).empty() &&
            src->ownsItem(map.getTile({3, 3, 7})->getItem(0)) &&
            src->ownsItem(map.getTile({3, 3, 6})->getItem(0)),
        "Masked multi-floor wall swap undo must restore both floors");
}

void testTownTempleRegistryAndRightClickPreservation() {
  // SelectionService::restoreSnapshot() bumps revision with 0 observers.
  {
    ChunkedMap map;
    map.createNew(8, 8, 1098);
    map.getOrCreateTile({2, 2, 7})->emplaceGround(100, nullptr);
    Services::Selection::SelectionService sel;
    sel.addEntity(SelectionEntry::forGround({2, 2, 7}, 100u));
    const auto snap = sel.createSnapshot();
    sel.clear();
    const uint64_t revBefore = sel.getRevision();
    sel.restoreSnapshot(snap);
    check(sel.getRevision() > revBefore && sel.isGroundSelected({2, 2, 7}),
          "restoreSnapshot with 0 observers must increment revision_");
  }

  auto mapPtr = std::make_unique<ChunkedMap>();
  mapPtr->createNew(10, 10, 1098);
  mapPtr->getOrCreateTile({2, 2, 7})->emplaceGround(100, nullptr);
  mapPtr->getOrCreateTile({5, 5, 7})->emplaceGround(100, nullptr);
  auto doc = std::make_unique<Domain::MapInstance>(std::move(mapPtr));
  AppLogic::EditorSession session(std::move(doc), 2);
  BrushRegistry reg;
  auto g1 = std::make_unique<GroundBrush>("g1", 100, reg);
  g1->addGroundItem(100, 10);
  auto *g1p = g1.get();
  reg.addBrush(std::move(g1));

  Domain::SelectionSettings selSettings;
  Controllers::MapInputController inputCtrl(
      selSettings, nullptr,
      std::make_unique<AppLogic::MapBrushFeedbackCoordinator>());
  Services::BrushSettingsService settings;
  Services::Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(session.getMap(), &session.getHistoryManager(), nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  ctrl.setSelectionService(&session.getSelectionService());
  AppLogic::CanvasModeCoordinator mode(ctrl);
  inputCtrl.setBrushController(&ctrl);
  inputCtrl.setModeCoordinator(&mode);

  ::TestHarness::setTestBrush(ctrl, g1p);
  session.getSelectionService().addEntity(SelectionEntry::forGround({2, 2, 7}, 100u));
  check(mode.toggleBucketMode(), "Enter Bucket");
  inputCtrl.onRightClick({5, 5, 7}, 0, {1.0f, 1.0f}, &session, 1.0f, 0);
  check(ctrl.isBucketMode() &&
            session.getSelectionService().isGroundSelected({2, 2, 7}) &&
            session.getSelectionService().size() == 1,
        "PPM outside selection in Bucket must preserve both Bucket and mask");

  ::TestHarness::setTestBrush(ctrl, ctrl.getTownTempleBrush());
  check(!ctrl.isBucketMode() && !mode.toggleBucketMode() &&
            !mode.setBaseTool(Core::CanvasBaseTool::Bucket),
        "TownTempleBrush must refuse Bucket mode");
  mode.setBaseTool(Core::CanvasBaseTool::Select);
  check(ctrl.getEffectiveBrushForFill() == g1p,
        "setBaseTool(Select) must not overwrite selectedBrush_ with TownTemple");
  reg.clear();
  check(ctrl.getEffectiveBrushForFill() == nullptr,
        "getEffectiveBrushForFill must reject stale pointer after clear()");
}

void testCtrlDIgnoreUntilReleased() {
  BrushRegistry reg;
  auto ca = std::make_unique<CarpetBrush>("ca", 3300, reg);
  ca->addAlignedItem(EdgeType::Center, 3300, 10);
  auto *caP = ca.get();
  reg.addBrush(std::move(ca));
  auto cb = std::make_unique<CarpetBrush>("cb", 3400, reg);
  cb->addAlignedItem(EdgeType::Center, 3400, 10);
  auto *cbP = cb.get();
  reg.addBrush(std::move(cb));

  ChunkedMap map;
  map.createNew(8, 8, 1098);
  auto *t = map.getOrCreateTile({3, 3, 7});
  t->emplaceGround(400, nullptr);
  t->addItemDirect(makeOwned(reg, *caP, 3300));
  HistoryManager hist;
  Services::BrushSettingsService settings;
  Services::Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);

  // Erase guard when holding same carpet brush.
  ::TestHarness::setTestBrush(ctrl, caP);
  check(mode.toggleBucketMode(true), "Enter Bucket suppressing initial Ctrl");
  check((ctrl.resolveEffectiveBucketModifiers(Modifiers::Ctrl) &
         Modifiers::Ctrl) == 0,
        "Initial held Ctrl after Ctrl+D must not enable erase modifier");
  check(!ctrl.confirmBucketAt({3, 3, 7}, Modifiers::Ctrl) &&
            caP->ownsItem(t->getItem(0)) &&
            (ctrl.resolveEffectiveBucketModifiers(Modifiers::Ctrl) &
             Modifiers::Ctrl) == 0,
        "Held Ctrl after Ctrl+D must keep preview/commit parity");
  (void)ctrl.resolveEffectiveBucketModifiers(0);
  check((ctrl.resolveEffectiveBucketModifiers(Modifiers::Ctrl) &
         Modifiers::Ctrl) != 0 &&
            ctrl.confirmBucketAt({3, 3, 7}, Modifiers::Ctrl) &&
            !caP->ownsItem(t->getItem(0)),
        "After Ctrl release, Ctrl+LPM must commit erase");

  // Swap guard when holding different carpet brush.
  t->addItemDirect(makeOwned(reg, *caP, 3300));
  mode.cancelBucketMode();
  ::TestHarness::setTestBrush(ctrl, cbP);
  check(mode.toggleBucketMode(true), "Enter Carpet Bucket toggle");
  check((ctrl.resolveEffectiveBucketModifiers(Modifiers::Ctrl) &
         Modifiers::Ctrl) == 0,
        "Toggle-mode Ctrl+D must suppress erase modifier while Ctrl is held");
  check(ctrl.confirmBucketAt({3, 3, 7}, Modifiers::Ctrl) &&
            cbP->ownsItem(t->getItem(0)) &&
            (ctrl.resolveEffectiveBucketModifiers(Modifiers::Ctrl) &
             Modifiers::Ctrl) == 0,
        "Click with held Ctrl after Ctrl+D must swap (not erase) and keep guard");
  (void)ctrl.resolveEffectiveBucketModifiers(0);
  check((ctrl.resolveEffectiveBucketModifiers(Modifiers::Ctrl) &
         Modifiers::Ctrl) != 0 &&
            ctrl.confirmBucketAt({3, 3, 7}, Modifiers::Ctrl) &&
            t->getItemCount() == 0,
        "After physical Ctrl release, Ctrl+LPM must commit erase");
}

void testToolShortcutsPreferenceAndHotkeyModes() {
  using namespace MapEditor::Services;

  const auto uniq = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto tmpPath = std::filesystem::temp_directory_path() /
                       ("tme_tool_shortcut_mode_" + std::to_string(uniq) + ".toml");
  {
    ConfigService emptyCfg;
    Domain::SelectionSettings defaults;
    defaults.tool_shortcuts_press_to_hold = true;
    SettingsRegistry::loadSelectionSettings(emptyCfg, defaults);
    check(!defaults.tool_shortcuts_press_to_hold,
          "Missing tool_shortcuts_press_to_hold key must default to false (Toggle)");
  }
  for (bool value : {true, false}) {
    ConfigService writeCfg;
    writeCfg.setConfigPath(tmpPath);
    Domain::SelectionSettings saved;
    saved.tool_shortcuts_press_to_hold = value;
    SettingsRegistry::saveSelectionSettings(writeCfg, saved);
    check(writeCfg.save(), "ConfigService::save must succeed for shortcut mode");

    ConfigService readCfg;
    readCfg.setConfigPath(tmpPath);
    check(readCfg.load(), "ConfigService::load must succeed for shortcut mode");
    Domain::SelectionSettings reloaded;
    reloaded.tool_shortcuts_press_to_hold = !value;
    SettingsRegistry::loadSelectionSettings(readCfg, reloaded);
    check(reloaded.tool_shortcuts_press_to_hold == value,
          "tool_shortcuts_press_to_hold TOML round-trip mismatch");
  }
  std::error_code ec;
  std::filesystem::remove(tmpPath, ec);

  BrushRegistry reg;
  auto g1Ptr = std::make_unique<GroundBrush>("hk_g1", 100, reg);
  g1Ptr->addGroundItem(100, 10);
  auto *g1 = g1Ptr.get();
  reg.addBrush(std::move(g1Ptr));

  auto hkRegistry = HotkeyRegistry::createDefaults();
  ViewSettings viewSettings;
  UI::IngameBoxWindow ingameBox;
  AppLogic::MapTabManager tabManager;
  {
    auto initMap = std::make_unique<Domain::ChunkedMap>();
    initMap->createNew(16, 16, 1098);
    tabManager.openMap(std::move(initMap));
  }
  auto *session = tabManager.getActiveSession();
  session->getMap()->getOrCreateTile({2, 2, 7})->emplaceGround(100, nullptr);

  Preview::PreviewService preview;
  BrushSettingsService brushSettings;
  BrushController ctrl;
  ctrl.initialize(session->getMap(), &session->getHistoryManager(), nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&brushSettings);
  ctrl.setPreviewService(&preview);
  ctrl.setSelectionService(&session->getSelectionService());
  ::TestHarness::setTestBrush(ctrl, g1);

  AppLogic::CanvasModeCoordinator modeCoord(
      ctrl, TestHarness::makeSessionModeCallbacks(tabManager));
  Domain::SelectionSettings selSettings;
  selSettings.tool_shortcuts_press_to_hold = false;
  AppLogic::HotkeyController hkCtrl(hkRegistry, viewSettings, nullptr,
                                    ingameBox, tabManager);
  hkCtrl.setBrushController(&ctrl);
  hkCtrl.setModeCoordinator(&modeCoord);
  hkCtrl.setSelectionSettings(&selSettings);

  hkCtrl.processKey(KeyCode::D, KeyMod::Control, true, false);
  check(ctrl.isBucketMode() && !ctrl.isBucketHoldActive(),
        "Toggle mode Ctrl+D must activate persistent Bucket mode");
  check((ctrl.resolveEffectiveBucketModifiers(Modifiers::Ctrl) &
         Modifiers::Ctrl) == 0,
        "Toggle mode Ctrl+D must suppress initial held Ctrl erase flash");

  hkCtrl.processKey(KeyCode::D, KeyMod::Control, true, true);
  check(ctrl.isBucketMode(),
        "Repeated Ctrl+D key event must not flicker Bucket mode off");

  hkCtrl.processKey(KeyCode::D, KeyMod::Control, true, false);
  check(!ctrl.isBucketMode(),
        "Second Ctrl+D press in Toggle mode must exit Bucket mode");

  selSettings.tool_shortcuts_press_to_hold = true;
  hkCtrl.processKey(KeyCode::D, KeyMod::Control, true, false);
  check(!ctrl.isBucketMode(),
        "Press & Hold mode must not toggle persistent Bucket via HotkeyController");

  // Escape priority: Magic Wand toggle -> Selection -> Bucket.
  UI::MapPanel panel;
  panel.setModeCoordinator(&modeCoord);
  AppLogic::HotkeyController hkPanel(hkRegistry, viewSettings, &panel,
                                     ingameBox, tabManager);
  hkPanel.setBrushController(&ctrl);
  hkPanel.setModeCoordinator(&modeCoord);
  hkPanel.setSelectionSettings(&selSettings);
  selSettings.tool_shortcuts_press_to_hold = false;
  modeCoord.toggleBucketMode(true);
  session->getSelectionService().addEntity(SelectionEntry::forGround({2, 2, 7}, 100u));
  check(ctrl.isBucketMode() && !session->getSelectionService().isEmpty(),
        "Precondition: Bucket active and tile selected");
  check(!modeCoord.isMagicWandToggled() && !modeCoord.cancelMagicWandToggle(),
        "CanvasModeCoordinator Magic Wand toggle must start OFF");
  hkPanel.processKey(KeyCode::Escape, KeyMod::None, true, false);
  check(session->getSelectionService().isEmpty() && ctrl.isBucketMode(),
        "1st Esc (no Magic Wand toggle) must clear selection while keeping Bucket");
  hkPanel.processKey(KeyCode::Escape, KeyMod::None, true, false);
  check(!ctrl.isBucketMode(), "2nd Esc must exit Bucket mode");
}

void testImGuiShortcutsAndEscapeLayering() {
  using namespace MapEditor::Services;

  ScopedHeadlessImGui imgui;
  BrushRegistry reg;
  auto g1Ptr = std::make_unique<GroundBrush>("w4_g1", 100, reg);
  g1Ptr->addGroundItem(100, 10);
  auto *g1 = g1Ptr.get();
  reg.addBrush(std::move(g1Ptr));

  auto hkRegistry = HotkeyRegistry::createDefaults();
  ViewSettings viewSettings;
  UI::IngameBoxWindow ingameBox;
  AppLogic::MapTabManager tabManager;
  {
    auto initMap = std::make_unique<Domain::ChunkedMap>();
    initMap->createNew(16, 16, 1098);
    tabManager.openMap(std::move(initMap));
  }
  auto *session = tabManager.getActiveSession();
  session->getMap()->getOrCreateTile({2, 2, 7})->emplaceGround(100, nullptr);

  Preview::PreviewService preview;
  BrushSettingsService brushSettings;
  BrushController ctrl;
  ctrl.initialize(session->getMap(), &session->getHistoryManager(), nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&brushSettings);
  ctrl.setPreviewService(&preview);
  ctrl.setSelectionService(&session->getSelectionService());
  ::TestHarness::setTestBrush(ctrl, g1);

  AppLogic::CanvasModeCoordinator modeCoord(
      ctrl, TestHarness::makeSessionModeCallbacks(tabManager));

  Domain::SelectionSettings selSettings;
  selSettings.tool_shortcuts_press_to_hold = false;

  UI::MapPanel panel;
  panel.setEditorSession(session);
  panel.setBrushController(&ctrl);
  panel.setModeCoordinator(&modeCoord);
  panel.setSelectionSettings(&selSettings);

  AppLogic::HotkeyController hkPanel(hkRegistry, viewSettings, &panel,
                                     ingameBox, tabManager);
  hkPanel.setBrushController(&ctrl);
  hkPanel.setModeCoordinator(&modeCoord);
  hkPanel.setSelectionSettings(&selSettings);

  auto pump = [&](bool tabDown, bool shift, bool wantText, bool popup,
                  bool hovered, bool focused) {
    ImGuiIO &io = ImGui::GetIO();
    io.DeltaTime = 1.0f / 60.0f;
    io.AddKeyEvent(ImGuiMod_Shift, shift);
    io.AddKeyEvent(ImGuiKey_Tab, tabDown);
    ImGui::NewFrame();
    io.WantTextInput = wantText;
    panel.syncToolShortcuts(
        {.is_hovered = hovered, .is_focused = focused, .any_popup_open = popup});
    ImGui::EndFrame();
  };

  pump(true, false, false, false, true, true);
  check(modeCoord.isMagicWandToggled(), "Tab press must toggle Magic Wand ON");
  pump(false, false, false, false, true, true);
  check(modeCoord.isMagicWandToggled(), "Tab release must keep toggle ON");

  pump(true, true, false, false, true, true);
  check(modeCoord.isMagicWandToggled(), "Shift+Tab must not toggle Magic Wand");
  pump(false, false, false, false, true, true);
  pump(true, false, true, false, true, true);
  check(modeCoord.isMagicWandToggled(), "WantTextInput must block Tab toggle");
  pump(false, false, false, false, true, true);
  pump(true, false, false, true, true, true);
  check(modeCoord.isMagicWandToggled(), "Popup open must block Tab toggle");
  pump(false, false, false, false, true, true);
  pump(true, false, false, false, false, false);
  check(modeCoord.isMagicWandToggled(), "Unfocused canvas must ignore Tab toggle");
  pump(false, false, false, false, true, true);

  modeCoord.toggleBucketMode(true);
  check(!modeCoord.isMagicWandToggled() && ctrl.isBucketMode(),
        "Entering Bucket via coordinator must clear prior Magic Wand toggle");
  pump(true, false, false, false, true, true);
  pump(false, false, false, false, true, true);
  check(modeCoord.isMagicWandToggled(), "Tab inside Bucket toggles Magic Wand ON");
  session->getSelectionService().addEntity(SelectionEntry::forGround({2, 2, 7}, 100u));
  hkPanel.processKey(KeyCode::Escape, KeyMod::None, true, false);
  check(!modeCoord.isMagicWandToggled() &&
            !session->getSelectionService().isEmpty() &&
            ctrl.isBucketMode(),
        "1st Esc must cancel ON Magic Wand toggle, keeping selection & Bucket");
  hkPanel.processKey(KeyCode::Escape, KeyMod::None, true, false);
  check(session->getSelectionService().isEmpty() && ctrl.isBucketMode(),
        "2nd Esc must clear selection while keeping Bucket");
  hkPanel.processKey(KeyCode::Escape, KeyMod::None, true, false);
  check(!ctrl.isBucketMode(), "3rd Esc must exit Bucket");

  pump(true, false, false, false, true, true);
  check(modeCoord.isMagicWandToggled(), "Tab re-enables toggle ON");
  pump(false, false, false, false, true, true);
  selSettings.tool_shortcuts_press_to_hold = true;
  pump(false, false, false, false, true, true);
  check(!modeCoord.isMagicWandToggled(),
        "Switching to Press & Hold must immediately clear Magic Wand toggle");
}

} // namespace

TME_TEST_MAIN(CanvasToolRouterTests) {
  try {
    testToolStateAndMagicWandCoexistence();
    testStyleASelectionMaskAndContextMenuFill();
    testMultiFloorWallSwapSelectionMask();
    testTownTempleRegistryAndRightClickPreservation();
    testCtrlDIgnoreUntilReleased();
    testToolShortcutsPreferenceAndHotkeyModes();
    testImGuiShortcutsAndEscapeLayering();
    BrushActivationRotationTests::runAll();
    std::cout << "CanvasToolRouterTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "CanvasToolRouterTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
