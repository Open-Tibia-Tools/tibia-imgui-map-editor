#pragma once

#include "Core/CanvasToolTypes.h"
#include "Domain/CopyBuffer.h"
#include "Domain/House.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Map/MapPanelInput.h"
#include "UI/Map/MapViewCamera.h"
#include <imgui.h>
#include <memory>
#include <stdexcept>
#include <vector>

namespace CanvasModeCoordinatorEdgeCases {

inline void check(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline void testResolveStateAndRightClickEdgeCases() {
  using namespace MapEditor;
  using namespace MapEditor::Core;
  using namespace MapEditor::Domain;
  TestHarness::CanvasTestHarness h;

  // 1) resolveState(CanvasFrameInput): base tool, gesture flags, priority stack, and suppression gates.
  {
    const auto selState = h.coord.resolveState(CanvasFrameInput{
        .isHovered = true,
        .isPanning = true,
        .isLassoActive = true,
        .isItemDragging = true,
        .isBoxSelecting = true,
    });
    check(selState.baseTool == CanvasBaseTool::Select &&
              selState.activeOverride == CanvasToolOverride::None &&
              selState.isPanning && selState.isLassoActive &&
              selState.isItemDragging && selState.isBoxSelecting,
          "resolveState must reflect Select base tool and pass through gesture flags");

    h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
    const auto wandOk = h.coord.resolveState(CanvasFrameInput{
        .isHovered = true,
        .magicWandInputActive = true,
    });
    check(wandOk.baseTool == CanvasBaseTool::Paint &&
              wandOk.activeOverride == CanvasToolOverride::MagicWand,
          "resolveState must report MagicWand override when hovered and unobstructed");

    for (const auto &blocked : {
             CanvasFrameInput{.isHovered = false, .magicWandInputActive = true},
             CanvasFrameInput{.isHovered = true,
                              .wantTextInput = true,
                              .magicWandInputActive = true},
             CanvasFrameInput{.isHovered = true,
                              .appFocusLost = true,
                              .magicWandInputActive = true},
             CanvasFrameInput{.isHovered = true,
                              .magicWandInputActive = false},
             CanvasFrameInput{.isHovered = true,
                              .magicWandInputActive = true,
                              .hasActiveGesture = true},
         }) {
      const auto st = h.coord.resolveState(blocked);
      check(st.activeOverride == CanvasToolOverride::None,
            "resolveState must suppress MagicWand when unhovered, typing, unfocused, inactive, or gesturing");
    }

    h.coord.activateBrush(h.ctrl.getTownTempleBrush(),
                          BrushActivationReason::TownTemplePick);
    const auto ttState = h.coord.resolveState(CanvasFrameInput{
        .isHovered = true,
        .magicWandInputActive = true,
    });
    check(ttState.activeOverride == CanvasToolOverride::TownTemplePick,
          "TownTemplePick must outrank MagicWand in resolveState");

    std::vector<Domain::CopyBuffer::CopiedTile> pasteTiles;
    auto copied = std::make_unique<Domain::Tile>(Position{0, 0, 0});
    copied->emplaceGround(100, h.cd.getItemTypeByServerId(100));
    pasteTiles.emplace_back(Position{0, 0, 0}, std::move(copied));
    h.session()->startPaste(pasteTiles, false);
    const auto pasteState = h.coord.resolveState(CanvasFrameInput{
        .isHovered = true,
        .magicWandInputActive = true,
    });
    check(pasteState.activeOverride == CanvasToolOverride::Paste,
          "Paste must outrank TownTemplePick and MagicWand in resolveState");
    h.session()->cancelPaste();
    (void)h.coord.cancelTownTempleMode();
  }

  // 2) activateBrush(nullptr, ...): enters Select, clears Magic Wand toggle, returns false.
  {
    h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
    h.sel().addEntity(
        Domain::Selection::SelectionEntry::forGround({3, 3, 7}, 100u));
    h.coord.toggleMagicWand();
    check(h.coord.isMagicWandToggled() && h.ctrl.isPaintMode(),
          "Precondition for activateBrush(nullptr)");
    check(!h.coord.activateBrush(nullptr, BrushActivationReason::UserPick) &&
              h.ctrl.isSelectMode() && !h.coord.isMagicWandToggled() &&
              !h.sel().isEmpty(),
          "activateBrush(nullptr) must return false, enter Select, clear Magic Wand toggle, and keep selection");
  }

  // 3) handleCanvasRightClick with magicWandToggled_ (empty vs non-empty selection).
  {
    h.sel().clear();
    h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
    h.coord.toggleMagicWand();
    const auto rEmpty = h.coord.handleCanvasRightClick(false, false);
    check(rEmpty == RightClickTransition::CancelledOverride &&
              !h.coord.isMagicWandToggled() && h.ctrl.isPaintMode(),
          "RMB with magicWandToggled_ and empty selection must cancel Magic Wand only");

    h.coord.toggleMagicWand();
    const auto rInside = h.coord.handleCanvasRightClick(true, true);
    check(rInside == RightClickTransition::OpenMenuPreservingBrush &&
              h.coord.isMagicWandToggled() && h.ctrl.isPaintMode(),
          "RMB inside selection with magicWandToggled_ in Paint must open menu preserving brush");

    const auto rOutside = h.coord.handleCanvasRightClick(true, false);
    check(rOutside == RightClickTransition::OpenMenuInSelectMode &&
              h.coord.isMagicWandToggled() && h.ctrl.isSelectMode(),
          "RMB outside selection with magicWandToggled_ in Paint must enter Select for context menu");

    check(h.coord.setBaseTool(CanvasBaseTool::Bucket), "Enter Bucket");
    h.coord.toggleMagicWand();
    const auto rBucket = h.coord.handleCanvasRightClick(true, false);
    check(rBucket == RightClickTransition::OpenMenuPreservingBrush &&
              h.coord.isMagicWandToggled() && h.ctrl.isBucketMode(),
          "RMB with selection and magicWandToggled_ in Bucket must preserve Bucket");
    h.coord.cancelMagicWandToggle();
    h.coord.cancelBucketMode();
  }
}

inline void testTabSwitchAndCtrlMagicWandEdgeCases() {
  using namespace MapEditor;
  using namespace MapEditor::Core;
  using namespace MapEditor::Domain;
  TestHarness::CanvasTestHarness h;

  // 4) toggleSelectionTool() during TownTemplePick cancels TownTemple, enters Select, clears Magic Wand.
  {
    h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
    h.coord.toggleMagicWand();
    bool pickCancelled = false;
    h.ctrl.getTownTempleBrush()->beginPickMode(
        [](const Position &) {}, [&]() { pickCancelled = true; });
    h.coord.activateBrush(h.ctrl.getTownTempleBrush(),
                          BrushActivationReason::TownTemplePick);
    check(h.coord.toggleSelectionTool() && pickCancelled &&
              !h.ctrl.isCurrentBrush(h.ctrl.getTownTempleBrush()) &&
              h.ctrl.isSelectMode() && !h.coord.isMagicWandToggled(),
          "toggleSelectionTool() during TownTemplePick must cancel pick, enter Select, and clear Magic Wand");
  }

  // 5) onTabSwitched() clears BucketHold, TownTemplePick, and magicWandToggled_
  //    without clearing destination tab selection.
  {
    {
      auto destMap = std::make_unique<Domain::ChunkedMap>();
      destMap->createNew(16, 16, 1098);
      h.tabs.openMap(std::move(destMap));
    }
    auto *tabDest = h.tabs.getActiveSession();
    tabDest->getMap()->getOrCreateTile({2, 2, 7})->emplaceGround(100, nullptr);

    h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
    tabDest->getSelectionService().addEntity(
        Domain::Selection::SelectionEntry::forGround({2, 2, 7}, 100u));
    check(h.coord.beginBucketHold() && h.ctrl.isBucketHoldActive(),
          "Precondition: BucketHold active");
    h.coord.toggleMagicWand();
    check(h.coord.isMagicWandToggled() &&
              !tabDest->getSelectionService().isEmpty(),
          "Precondition: Magic Wand toggled and destination tab has selection");
    h.coord.onTabSwitched();
    check(!h.ctrl.isBucketHoldActive() && !h.coord.isMagicWandToggled() &&
              h.ctrl.isPaintMode() &&
              !tabDest->getSelectionService().isEmpty(),
          "onTabSwitched must end BucketHold, clear Magic Wand, and keep destination selection");

    bool townPickCancelled = false;
    h.ctrl.getTownTempleBrush()->beginPickMode(
        [](const Position &) {}, [&]() { townPickCancelled = true; });
    h.coord.toggleMagicWand();
    h.coord.activateBrush(h.ctrl.getTownTempleBrush(),
                          BrushActivationReason::TownTemplePick);
    h.coord.onTabSwitched();
    check(townPickCancelled &&
              !h.ctrl.isCurrentBrush(h.ctrl.getTownTempleBrush()) &&
              !h.coord.isMagicWandToggled() &&
              !tabDest->getSelectionService().isEmpty(),
          "onTabSwitched must cancel TownTemplePick, clear Magic Wand, and keep destination selection");
  }

  // 6) Ctrl+MagicWand empty-space click with existing selection MUST keep Paint mode active;
  //    subsequent Ctrl+MagicWand click matching an occupied tile transitions to Select.
  {
    TestHarness::CanvasTestHarness mh;
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
    mh.selSettings.tool_shortcuts_press_to_hold = false;
    mh.selSettings.magic_wand_mode = static_cast<int>(MagicWandMode::Neighbour);

    UI::MapViewCamera cam;
    cam.setViewport({0.0f, 0.0f}, {640.0f, 480.0f});
    cam.setCameraPosition(0.0f, 0.0f);
    cam.setZoom(1.0f);
    cam.setCurrentFloor(7);

    UI::MapPanelInput panelInput;
    panelInput.setBrushController(&mh.ctrl);
    panelInput.setModeCoordinator(&mh.coord);

    mh.coord.activateBrush(mh.grass, BrushActivationReason::UserPick);
    mh.sel().addEntity(
        Domain::Selection::SelectionEntry::forGround({3, 3, 7}, 100u));
    mh.coord.toggleMagicWand();
    check(mh.ctrl.isPaintMode() && mh.coord.isMagicWandToggled() &&
              mh.sel().isGroundSelected({3, 3, 7}),
          "Precondition: Paint mode + Magic Wand + existing selection");

    auto sendClick = [&](Position tilePos, bool ctrlDown, bool mouseDown) {
      const glm::vec2 screen = cam.tileToScreen(tilePos) + glm::vec2(16.0f, 16.0f);
      ImGuiIO &io = ImGui::GetIO();
      io.DeltaTime = 1.0f / 60.0f;
      io.AddMousePosEvent(screen.x, screen.y);
      io.AddKeyEvent(ImGuiMod_Ctrl, ctrlDown);
      io.AddMouseButtonEvent(ImGuiMouseButton_Left, mouseDown);
      ImGui::NewFrame();
      panelInput.handleInput(cam, mh.session(), &mh.input, &mh.selSettings,
                             true, true, 0);
      ImGui::EndFrame();
    };

    // Click empty tile (10, 10, 7) with Ctrl held: 0 matches -> MUST remain in Paint mode!
    sendClick({10, 10, 7}, true, true);
    check(mh.ctrl.isPaintMode() && mh.ctrl.getActivePaintBrush() == mh.grass &&
              mh.sel().isGroundSelected({3, 3, 7}) && mh.sel().size() == 1,
          "Ctrl+MagicWand click on empty space with existing selection must stay in Paint mode");
    sendClick({10, 10, 7}, true, false);
    sendClick({10, 10, 7}, true, false); // clear swallow_left_release_

    // Click occupied sand tile (6, 6, 7) with Ctrl held: >0 matches -> transitions to Select!
    sendClick({6, 6, 7}, true, true);
    check(mh.ctrl.isSelectMode() && mh.ctrl.getSelectedBrush() == mh.grass &&
              mh.sel().isGroundSelected({3, 3, 7}) &&
              mh.sel().isGroundSelected({6, 6, 7}),
          "Ctrl+MagicWand click matching an occupied tile must add to selection and transition to Select");
    sendClick({6, 6, 7}, false, false);
  }
}

inline void testRestoreForgetAndMapPanelRightClickCancellation() {
  using namespace MapEditor;
  using namespace MapEditor::Core;
  using namespace MapEditor::Domain;

  // 1) forgetSelectedBrush() clears selected brush, active brush, and Magic Wand toggle.
  {
    TestHarness::CanvasTestHarness h;
    h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
    h.coord.toggleMagicWand();
    check(h.ctrl.isPaintMode() && h.ctrl.getSelectedBrush() == h.grass &&
              h.coord.isMagicWandToggled(),
          "Precondition: grass active with Magic Wand toggle");
    h.coord.forgetSelectedBrush();
    check(h.ctrl.isSelectMode() && !h.ctrl.hasBrush() &&
              h.ctrl.getSelectedBrush() == nullptr &&
              !h.coord.isMagicWandToggled(),
          "forgetSelectedBrush() must clear brush, enter Select, and clear Magic Wand");
  }

  // 2) resetMapScopedBrushState() & restoreMapScopedBrushState() round-trip map-scoped state.
  {
    TestHarness::CanvasTestHarness h;
    auto house = std::make_unique<Domain::House>(5);
    house->name = "Guildhall";
    h.map()->addHouse(std::move(house));
    h.map()->addWaypoint("Depot", Position{3, 3, 7});

    h.ctrl.getHouseBrush()->setHouseId(5);
    h.ctrl.getWaypointBrush()->setWaypointName("Depot");
    Domain::MapBrushSessionState saved;
    h.ctrl.saveMapScopedBrushState(saved);
    check(saved.house_id == 5 && saved.waypoint_name == "Depot",
          "saveMapScopedBrushState must capture house_id and waypoint_name");

    h.coord.resetMapScopedBrushState();
    check(h.ctrl.getHouseBrush()->getHouseId() == 0 &&
              h.ctrl.getWaypointBrush()->getWaypointName().empty(),
          "resetMapScopedBrushState() must clear map-scoped brush state");

    h.coord.restoreMapScopedBrushState(saved, h.map());
    check(h.ctrl.getHouseBrush()->getHouseId() == 5 &&
              h.ctrl.getWaypointBrush()->getWaypointName() == "Depot",
          "restoreMapScopedBrushState() must restore saved map-scoped brush state");
  }

  // 3) Right-click through UI::MapPanelInput cancels Paste and TownTemplePick via coordinator.
  {
    TestHarness::CanvasTestHarness mh;
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
    UI::MapViewCamera cam;
    cam.setViewport({0.0f, 0.0f}, {640.0f, 480.0f});
    cam.setCameraPosition(0.0f, 0.0f);
    cam.setZoom(1.0f);
    cam.setCurrentFloor(7);

    UI::MapPanelInput panelInput;
    panelInput.setBrushController(&mh.ctrl);
    panelInput.setModeCoordinator(&mh.coord);

    auto sendRightClick = [&](Position tilePos) {
      const glm::vec2 screen =
          cam.tileToScreen(tilePos) + glm::vec2(16.0f, 16.0f);
      ImGuiIO &io = ImGui::GetIO();
      io.DeltaTime = 1.0f / 60.0f;
      io.AddMousePosEvent(screen.x, screen.y);
      io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
      ImGui::NewFrame();
      panelInput.handleInput(cam, mh.session(), &mh.input, &mh.selSettings,
                             true, true, 0);
      ImGui::EndFrame();
      io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
      ImGui::NewFrame();
      panelInput.handleInput(cam, mh.session(), &mh.input, &mh.selSettings,
                             true, true, 0);
      ImGui::EndFrame();
    };

    // 3a) Paste mode RMB cancels Paste without opening context menu.
    std::vector<Domain::CopyBuffer::CopiedTile> pasteTiles;
    auto copied = std::make_unique<Domain::Tile>(Position{0, 0, 0});
    copied->emplaceGround(100, mh.cd.getItemTypeByServerId(100));
    pasteTiles.emplace_back(Position{0, 0, 0}, std::move(copied));
    mh.session()->startPaste(pasteTiles, false);
    check(mh.session()->isPasting() && mh.coord.isMagicWandSuspended(),
          "Precondition: Paste mode active and suspends Magic Wand");
    sendRightClick({3, 3, 7});
    check(!mh.session()->isPasting() && !mh.input.shouldShowContextMenu(),
          "MapPanelInput RMB during Paste must cancel Paste without opening context menu");

    // 3b) TownTemplePick RMB cancels TownTemplePick without opening context menu.
    mh.coord.activateBrush(mh.grass, BrushActivationReason::UserPick);
    bool pickCancelled = false;
    mh.ctrl.getTownTempleBrush()->beginPickMode(
        [](const Position &) {}, [&]() { pickCancelled = true; });
    mh.coord.activateBrush(mh.ctrl.getTownTempleBrush(),
                           BrushActivationReason::TownTemplePick);
    check(mh.ctrl.isCurrentBrush(mh.ctrl.getTownTempleBrush()) &&
              mh.coord.isMagicWandSuspended(),
          "Precondition: TownTemplePick active and suspends Magic Wand");
    sendRightClick({3, 3, 7});
    check(pickCancelled &&
              !mh.ctrl.isCurrentBrush(mh.ctrl.getTownTempleBrush()) &&
              !mh.input.shouldShowContextMenu(),
          "MapPanelInput RMB during TownTemplePick must cancel pick without opening context menu");
  }
}

inline void runAll() {
  testResolveStateAndRightClickEdgeCases();
  testTabSwitchAndCtrlMagicWandEdgeCases();
  testRestoreForgetAndMapPanelRightClickCancellation();
}

} // namespace CanvasModeCoordinatorEdgeCases
