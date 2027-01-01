#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Application/Coordination/MapBrushFeedbackCoordinator.h"
#include "BucketFillTestHelpers.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Core/CanvasToolTypes.h"
#include "Core/KeyCodes.h"
#include "Domain/House.h"
#include "Domain/ItemType.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Windows/IngameBoxWindow.h"
#include <memory>
#include <utility>
#include <vector>

namespace BrushActivationRotationTests {

using namespace BucketFillTestHelpers;
using namespace MapEditor;
using namespace MapEditor::Core;
using MapEditor::Domain::Selection::SelectionEntry;

inline void addRotatableItemType(std::vector<Domain::ItemType> &items,
                                 uint16_t id, uint16_t rotateTo) {
  Domain::ItemType type;
  type.server_id = id;
  type.client_id = id;
  type.group = Domain::ItemGroup::None;
  type.flags = Domain::ItemFlag::Rotatable;
  type.rotateTo = rotateTo;
  items.push_back(std::move(type));
}

inline void runAll() {
  Services::ClientDataService cd;
  std::vector<Domain::ItemType> items;
  {
    Domain::ItemType ground;
    ground.server_id = 100;
    ground.client_id = 100;
    ground.group = Domain::ItemGroup::Ground;
    items.push_back(std::move(ground));
  }
  addRotatableItemType(items, 1650, 1651);
  addRotatableItemType(items, 1651, 1652);
  addRotatableItemType(items, 1652, 1653);
  addRotatableItemType(items, 1653, 1650);
  cd.setItems(std::move(items));

  BrushRegistry reg;
  reg.setClientDataService(&cd);

  auto chairDoodadPtr = std::make_unique<DoodadBrush>("wooden_chair", 1650, reg, false);
  for (uint16_t id : {1650u, 1651u, 1652u, 1653u}) {
    DoodadAlternative alt;
    alt.addSingleItem({.itemId = id, .chance = 10});
    chairDoodadPtr->addAlternative(std::move(alt));
  }
  auto *chairDoodad = chairDoodadPtr.get();
  reg.addBrush(std::move(chairDoodadPtr));

  auto g1Ptr = std::make_unique<GroundBrush>("rot_grass", 100, reg);
  g1Ptr->addGroundItem(100, 10);
  auto *g1 = g1Ptr.get();
  reg.addBrush(std::move(g1Ptr));

  auto g2Ptr = std::make_unique<GroundBrush>("rot_sand", 101, reg);
  g2Ptr->addGroundItem(101, 10);
  auto *g2 = g2Ptr.get();
  reg.addBrush(std::move(g2Ptr));

  AppLogic::MapTabManager tabManager;
  tabManager.setClientData(&cd);
  {
    auto initMap = std::make_unique<Domain::ChunkedMap>();
    initMap->createNew(16, 16, 1098);
    tabManager.openMap(std::move(initMap));
  }
  auto *session = tabManager.getActiveSession();
  auto *map = session->getMap();
  const Position chairPos{5, 5, 7};
  auto *tile = map->getOrCreateTile(chairPos);
  tile->emplaceGround(100, cd.getItemTypeByServerId(100));
  auto chairItem = std::make_unique<Domain::Item>(1650);
  chairItem->setType(cd.getItemTypeByServerId(1650));
  chairItem->setOwnerBrushId(reg.getBrushId(chairDoodad));
  tile->addItemDirect(std::move(chairItem));

  auto house = std::make_unique<Domain::House>(77);
  house->name = "TabRestoreHouse";
  map->addHouse(std::move(house));

  Services::BrushSettingsService brushSettings;
  brushSettings.setStandardSize(0);
  Services::Preview::BrushPreviewFactory previewFactory;
  BrushController ctrl;
  ctrl.initialize(map, &session->getHistoryManager(), &cd);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&brushSettings);
  ctrl.setPreviewFactory(&previewFactory);
  ctrl.setPreviewService(&session->getPreviewService());
  ctrl.setSelectionService(&session->getSelectionService());

  AppLogic::CanvasModeCoordinator modeCoord(
      ctrl, TestHarness::makeSessionModeCallbacks(tabManager));

  Domain::SelectionSettings selSettings;
  selSettings.use_pixel_perfect = false;
  Controllers::MapInputController inputCtrl(
      selSettings, &cd,
      std::make_unique<AppLogic::MapBrushFeedbackCoordinator>());
  inputCtrl.setBrushController(&ctrl);
  inputCtrl.setModeCoordinator(&modeCoord);

  auto hkRegistry = Services::HotkeyRegistry::createDefaults();
  Services::ViewSettings viewSettings;
  UI::IngameBoxWindow ingameBox;
  AppLogic::HotkeyController hkCtrl(hkRegistry, viewSettings, nullptr, ingameBox,
                                    tabManager);
  hkCtrl.setBrushController(&ctrl);
  hkCtrl.setModeCoordinator(&modeCoord);
  hkCtrl.setSelectionSettings(&selSettings);

  // 1) Right-click selects chair -> Select Doodadbrush clears selection and enters Paint.
  inputCtrl.onRightClick(chairPos, 0, {1.0f, 1.0f}, session, 1.0f, 0);
  check(!session->getSelectionService().isEmpty(),
        "Right-click must select chair for context menu");
  const Domain::Item *pickedChair = tile->getItem(0);
  check(modeCoord.selectBrushFromTile(*tile, BrushPickMode::Doodad, pickedChair,
                                      BrushActivationReason::ContextMenuPick),
        "selectBrushFromTile(Doodad) must succeed on chair");
  check(ctrl.getCurrentBrush() == chairDoodad &&
            ctrl.getActiveTool() == CanvasBaseTool::Paint &&
            session->getSelectionService().isEmpty(),
        "Select Doodadbrush must activate Doodad in Paint mode and clear selection");

  // 2) Active DoodadBrush + non-empty selection (e.g. Magic Wand):
  //    Z/X and Shift+Z/X must cycle the brush under cursor, NOT rotate selected chair or toggle zones.
  session->getSelectionService().addEntity(SelectionEntry::forItem(chairPos, 0u, 1650u));
  check(!session->getSelectionService().isEmpty(), "Precondition: chair selected");
  const size_t var0 = chairDoodad->getVariation();
  const bool zonesBefore = viewSettings.show_zones;

  hkCtrl.processKey(KeyCode::X, KeyMod::None, true, false);
  check(chairDoodad->getVariation() == var0 + 1u &&
            tile->getItem(0)->getServerId() == 1650,
        "X in Paint mode with Doodad must advance brush variation without rotating selected chair");

  hkCtrl.processKey(KeyCode::Z, KeyMod::None, true, false);
  check(chairDoodad->getVariation() == var0 &&
            tile->getItem(0)->getServerId() == 1650,
        "Z in Paint mode with Doodad must rewind brush variation without rotating selected chair");

  const auto seedBefore = session->getPreviewService().getCurrentSeed();
  hkCtrl.processKey(KeyCode::X, KeyMod::Shift, true, false);
  check(chairDoodad->getVariation() == (var0 + 1u) % 4u &&
            session->getPreviewService().getCurrentSeed() == seedBefore &&
            tile->getItem(0)->getServerId() == 1650,
        "Shift+X with Doodad must cycle variant in-place without rotating selected chair");

  hkCtrl.processKey(KeyCode::Z, KeyMod::Shift, true, false);
  check(chairDoodad->getVariation() == var0 &&
            session->getPreviewService().getCurrentSeed() == seedBefore &&
            viewSettings.show_zones == zonesBefore &&
            tile->getItem(0)->getServerId() == 1650,
        "Shift+Z with Doodad must cycle variant in-place without toggling zones or rotating selection");

  // 3) Select mode (!hasBrush) with selected chair: X rotates CW, Z rotates CCW, Shift+Z toggles zones.
  modeCoord.setBaseTool(CanvasBaseTool::Select);
  check(!ctrl.hasBrush() && !session->getSelectionService().isEmpty(),
        "Precondition: Select mode with selected chair");
  hkCtrl.processKey(KeyCode::X, KeyMod::None, true, false);
  check(tile->getItem(0)->getServerId() == 1651,
        "X in Select mode must rotate selected chair clockwise");
  hkCtrl.processKey(KeyCode::Z, KeyMod::None, true, false);
  check(tile->getItem(0)->getServerId() == 1650,
        "Z in Select mode must rotate selected chair counter-clockwise");
  hkCtrl.processKey(KeyCode::Z, KeyMod::Shift, true, false);
  check(viewSettings.show_zones == !zonesBefore,
        "Shift+Z in Select mode must toggle show_zones");
  viewSettings.show_zones = zonesBefore;

  // 4) Selection clearing vs Bucket/Tab preservation via CanvasModeCoordinator:
  // 4a) Select -> activateBrush (Paint) clears selection.
  session->getSelectionService().addEntity(SelectionEntry::forGround(chairPos, 100u));
  modeCoord.activateBrush(g1, BrushActivationReason::UserPick);
  check(ctrl.getActiveTool() == CanvasBaseTool::Paint &&
            session->getSelectionService().isEmpty(),
        "Select -> activateBrush (Paint) must clear selection");

  // 4b) Select -> Space (resume Paint) clears selection.
  modeCoord.setBaseTool(CanvasBaseTool::Select);
  session->getSelectionService().addEntity(SelectionEntry::forGround(chairPos, 100u));
  check(modeCoord.toggleSelectionTool() &&
            ctrl.getActiveTool() == CanvasBaseTool::Paint &&
            session->getSelectionService().isEmpty(),
        "Select -> Space (resume Paint) must clear selection");

  // 4c) Select -> toggleBucketMode() preserves selection.
  modeCoord.setBaseTool(CanvasBaseTool::Select);
  session->getSelectionService().addEntity(SelectionEntry::forGround(chairPos, 100u));
  check(modeCoord.toggleBucketMode(true) && ctrl.isBucketMode() &&
            !session->getSelectionService().isEmpty(),
        "Select -> toggleBucketMode() must preserve selection mask");

  // 4d) Bucket -> activateBrush(otherBrush) preserves selection.
  modeCoord.activateBrush(g2, BrushActivationReason::UserPick);
  check(ctrl.isBucketMode() && ctrl.getCurrentBrush() == g2 &&
            !session->getSelectionService().isEmpty(),
        "Bucket -> activateBrush(other) must preserve selection mask");

  // 4e) Bucket -> Space (Select) -> Space (resume Bucket) preserves selection.
  check(modeCoord.toggleSelectionTool() &&
            ctrl.getActiveTool() == CanvasBaseTool::Select &&
            !session->getSelectionService().isEmpty(),
        "Space from Bucket must enter Select preserving mask");
  check(modeCoord.toggleSelectionTool() && ctrl.isBucketMode() &&
            !session->getSelectionService().isEmpty(),
        "Space resuming Bucket must preserve selection mask");

  // 4f) Select -> beginBucketHold() preserves selection.
  modeCoord.cancelBucketMode();
  modeCoord.setBaseTool(CanvasBaseTool::Select);
  session->getSelectionService().addEntity(SelectionEntry::forGround(chairPos, 100u));
  check(modeCoord.beginBucketHold() && ctrl.isBucketMode() &&
            !session->getSelectionService().isEmpty(),
        "Select -> beginBucketHold() must preserve selection mask");
  modeCoord.endBucketHold();
  check(ctrl.getActiveTool() == CanvasBaseTool::Select &&
            !session->getSelectionService().isEmpty(),
        "endBucketHold returning to Select must keep selection intact");

  // 4g) Select -> setBaseTool(Bucket) preserves selection.
  check(modeCoord.setBaseTool(CanvasBaseTool::Bucket) &&
            ctrl.isBucketMode() &&
            !session->getSelectionService().isEmpty(),
        "Select -> setBaseTool(Bucket) must preserve selection mask");

  // 4g-ii) Bucket mode with selected chair: Z/X rotates selection & Shift+Z toggles zones.
  session->getSelectionService().clear();
  session->getSelectionService().addEntity(SelectionEntry::forItem(chairPos, 0u, 1650u));
  const bool zonesBeforeBucket = viewSettings.show_zones;
  hkCtrl.processKey(KeyCode::X, KeyMod::None, true, false);
  check(tile->getItem(0)->getServerId() == 1651,
        "X in Bucket mode must rotate selected chair CW");
  hkCtrl.processKey(KeyCode::Z, KeyMod::None, true, false);
  check(tile->getItem(0)->getServerId() == 1650,
        "Z in Bucket mode must rotate selected chair CCW");
  hkCtrl.processKey(KeyCode::Z, KeyMod::Shift, true, false);
  check(viewSettings.show_zones == !zonesBeforeBucket,
        "Shift+Z in Bucket mode must toggle show_zones");
  viewSettings.show_zones = zonesBeforeBucket;

  // 4g-iii) Non-variable Paint brushes (RawBrush, WallBrush) with Magic Wand selection:
  //         Z/X must fall through to rotate selection (no brush variation to consume).
  auto wallPtr = std::make_unique<WallBrush>("rot_wall", 900, reg);
  auto *wallBrush = wallPtr.get();
  reg.addBrush(std::move(wallPtr));
  auto *rawBrush = reg.getOrCreateRAWBrush(1650);
  check(rawBrush != nullptr, "RAW brush 1650 must exist");

  for (IBrush *nonVarBrush : {static_cast<IBrush *>(rawBrush),
                              static_cast<IBrush *>(wallBrush)}) {
    modeCoord.activateBrush(nonVarBrush, BrushActivationReason::UserPick);
    session->getSelectionService().addEntity(SelectionEntry::forItem(chairPos, 0u, 1650u));
    hkCtrl.processKey(KeyCode::X, KeyMod::None, true, false);
    check(tile->getItem(0)->getServerId() == 1651,
          "X on non-variable Paint brush with selection must fall through to rotate CW");
    hkCtrl.processKey(KeyCode::Z, KeyMod::None, true, false);
    check(tile->getItem(0)->getServerId() == 1650,
          "Z on non-variable Paint brush with selection must fall through to rotate CCW");
  }

  // 4h) Tab switch restoreMapScopedBrushState (HouseBrush) preserves selection.
  modeCoord.setBaseTool(CanvasBaseTool::Select);
  session->getSelectionService().addEntity(SelectionEntry::forGround(chairPos, 100u));
  Domain::MapBrushSessionState savedState;
  savedState.house_id = 77;
  savedState.active_brush = Domain::ActiveMapScopedBrush::House;
  modeCoord.restoreMapScopedBrushState(savedState, map);
  check(ctrl.isCurrentBrush(ctrl.getHouseBrush()) &&
            !session->getSelectionService().isEmpty(),
        "restoreMapScopedBrushState must NOT clear tab selection on tab switch");
}

} // namespace BrushActivationRotationTests
