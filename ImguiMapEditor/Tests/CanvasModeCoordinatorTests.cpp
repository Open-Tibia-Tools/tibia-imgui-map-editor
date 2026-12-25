#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Core/CanvasToolTypes.h"
#include "Domain/CopyBuffer.h"
#include "Domain/House.h"
#include "Domain/ItemType.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/SelectionSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Map/MapPanelInput.h"
#include "UI/Map/MapViewCamera.h"
#include <imgui.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Core;
using namespace MapEditor::Domain;
using TestHarness::CanvasTestHarness;

void check(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testActivationAndOptionATransitionTable() {
  CanvasTestHarness h;

  // Select -> UserPick clears selection, enters Paint, installs preview.
  h.sel().selectGround(h.map(), {3, 3, 7});
  check(h.coord.activateBrush(h.grass, BrushActivationReason::UserPick),
        "UserPick must succeed");
  check(h.ctrl.isPaintMode() && h.ctrl.getActivePaintBrush() == h.grass &&
            h.ctrl.getSelectedBrush() == h.grass && h.sel().isEmpty() &&
            h.session()->getPreviewService().hasPreview(),
        "Select -> UserPick must enter Paint, clear selection, and enable preview");

  // Paint -> Eyedropper clears selection (e.g., Magic Wand selection) and switches brush.
  h.sel().selectGround(h.map(), {3, 3, 7});
  check(h.coord.selectBrushFromTile(*h.map()->getTile({6, 6, 7}),
                                    BrushPickMode::Smart, nullptr,
                                    BrushActivationReason::Eyedropper),
        "Eyedropper smart pick must succeed");
  check(h.ctrl.isPaintMode() && h.ctrl.getActivePaintBrush() == h.sand &&
            h.sel().isEmpty(),
        "Paint -> Eyedropper must switch brush and clear selection");

  // Paint -> Bucket preserves selection mask and clears brush preview.
  h.sel().selectGround(h.map(), {3, 3, 7});
  check(h.coord.setBaseTool(CanvasBaseTool::Bucket),
        "setBaseTool(Bucket) must succeed");
  check(h.ctrl.isBucketMode() && h.ctrl.getActiveBucketBrush() == h.sand &&
            !h.sel().isEmpty() && !h.session()->getPreviewService().hasPreview(),
        "Bucket must preserve selection mask and clear brush preview");

  // Bucket -> UserPick / Eyedropper preserves Bucket & mask.
  check(h.coord.activateBrush(h.grass, BrushActivationReason::UserPick),
        "Bucket -> UserPick must succeed");
  check(h.ctrl.isBucketMode() && h.ctrl.getActiveBucketBrush() == h.grass &&
            !h.sel().isEmpty(),
        "Bucket -> UserPick must keep Bucket and selection mask");
  check(h.coord.selectBrushFromTile(*h.map()->getTile({6, 6, 7}),
                                    BrushPickMode::Smart, nullptr,
                                    BrushActivationReason::Eyedropper),
        "Bucket -> Eyedropper must succeed");
  check(h.ctrl.isBucketMode() && h.ctrl.getActiveBucketBrush() == h.sand &&
            !h.sel().isEmpty(),
        "Bucket -> Eyedropper must keep Bucket and selection mask");

  // Bucket -> ContextMenuPick: fillable brush stays in Bucket (preserves mask);
  // non-fillable brush (Waypoint) switches to Paint and clears selection!
  check(h.coord.activateBrush(h.grass, BrushActivationReason::ContextMenuPick) &&
            h.ctrl.isBucketMode() && !h.sel().isEmpty(),
        "Bucket -> ContextMenuPick(fillable) must stay in Bucket and preserve mask");
  auto *wpBrush = h.ctrl.getWaypointBrush();
  check(!h.ctrl.canFillBrush(wpBrush),
        "Precondition: WaypointBrush is not fillable by Bucket");
  check(h.coord.activateBrush(wpBrush, BrushActivationReason::ContextMenuPick) &&
            h.ctrl.isPaintMode() && h.ctrl.getActivePaintBrush() == wpBrush &&
            h.sel().isEmpty(),
        "Bucket -> ContextMenuPick(non-fillable Waypoint) must enter Paint and clear mask");

  // Option A (ST-03): Bucket -> Paint via Ribbon [Paint] clears selection mask.
  h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
  h.sel().selectGround(h.map(), {3, 3, 7});
  check(h.coord.setBaseTool(CanvasBaseTool::Bucket) && !h.sel().isEmpty(),
        "Enter Bucket with mask");
  check(h.coord.setBaseTool(CanvasBaseTool::Paint) && h.ctrl.isPaintMode() &&
            h.sel().isEmpty(),
        "Option A: Bucket -> setBaseTool(Paint) must clear selection mask");

  // Option A (ST-03): Bucket -> Ctrl+D toggle-off (cancelBucketMode) clears selection mask.
  h.sel().selectGround(h.map(), {3, 3, 7});
  check(h.coord.toggleBucketMode(true) && h.ctrl.isBucketMode() &&
            !h.sel().isEmpty(),
        "Ctrl+D enter Bucket must preserve mask");
  check(!h.coord.toggleBucketMode(true) && h.ctrl.isPaintMode() &&
            h.sel().isEmpty(),
        "Option A: Ctrl+D toggle-off Bucket -> Paint must clear selection mask");

  // Bucket -> Space -> Space preserves selection mask!
  h.sel().selectGround(h.map(), {3, 3, 7});
  check(h.coord.toggleBucketMode(true) && h.ctrl.isBucketMode(),
        "Re-enter Bucket with mask");
  check(h.coord.toggleSelectionTool() && h.ctrl.isSelectMode() &&
            h.ctrl.getSelectedBrush() == h.grass && !h.sel().isEmpty(),
        "Bucket -> Space must enter Select keeping selectedBrush_ and mask");
  check(h.coord.toggleSelectionTool() && h.ctrl.isBucketMode() &&
            !h.sel().isEmpty(),
        "Select -> Space resuming Bucket must preserve selection mask");
}

void testRmeReduxRightClickWorkflow() {
  CanvasTestHarness h;

  // User picks a brush and paints.
  h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
  check(h.ctrl.isPaintMode() && h.ctrl.getSelectedBrush() == h.grass,
        "Precondition: painting with grass");

  // RMB on unselected chair tile: switches to Select (keeping selectedBrush_),
  // selects clicked chair, opens context menu.
  h.input.onRightClick({3, 3, 7}, 0, {1.0f, 1.0f}, h.session(), 1.0f, 0);
  check(h.input.shouldShowContextMenu() && h.ctrl.isSelectMode() &&
            h.ctrl.getSelectedBrush() == h.grass && !h.sel().isEmpty(),
        "Paint -> RMB on unselected tile must enter Select, remember brush, and open menu");
  h.input.clearContextMenuFlag();

  // Pressing Space returns to Paint with remembered grass brush and clears selection.
  check(h.coord.toggleSelectionTool() && h.ctrl.isPaintMode() &&
            h.ctrl.getActivePaintBrush() == h.grass && h.sel().isEmpty(),
        "Space after RMB-dismiss returns to Paint with remembered brush and clears selection");

  // Paint + selection on tile: RMB on already-selected tile preserves brush and selection.
  h.sel().selectGround(h.map(), {6, 6, 7});
  h.input.onRightClick({6, 6, 7}, 0, {1.0f, 1.0f}, h.session(), 1.0f, 0);
  check(h.input.shouldShowContextMenu() && h.ctrl.isPaintMode() &&
            h.sel().hasSelectionAt({6, 6, 7}),
        "Paint -> RMB on selected tile must preserve brush and selection");
  h.input.clearContextMenuFlag();

  // Bucket with non-empty selection: RMB anywhere preserves Bucket & selection.
  h.coord.setBaseTool(CanvasBaseTool::Bucket);
  h.input.onRightClick({3, 3, 7}, 0, {1.0f, 1.0f}, h.session(), 1.0f, 0);
  check(h.input.shouldShowContextMenu() && h.ctrl.isBucketMode() &&
            h.sel().hasSelectionAt({6, 6, 7}),
        "Bucket -> RMB with mask must preserve Bucket and mask");
  h.input.clearContextMenuFlag();

  // Bucket with empty selection: RMB cancels Bucket back to Paint without opening menu.
  h.sel().clear();
  h.input.onRightClick({3, 3, 7}, 0, {1.0f, 1.0f}, h.session(), 1.0f, 0);
  check(!h.input.shouldShowContextMenu() && h.ctrl.isPaintMode(),
        "Bucket -> RMB with empty selection must exit Bucket to Paint without menu");
}

void testLayeredEscapeCascadeAndTabSwitchAndRegistryClear() {
  CanvasTestHarness h;

  h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
  h.coord.toggleBucketMode(true);
  h.sel().selectGround(h.map(), {3, 3, 7});
  h.coord.toggleMagicWand();
  check(h.coord.isMagicWandToggled(), "Precondition: toggleMagicWand must turn ON");
  h.coord.activateBrush(h.ctrl.getTownTempleBrush(),
                        BrushActivationReason::TownTemplePick);
  std::vector<Domain::CopyBuffer::CopiedTile> pasteTiles;
  auto copiedTile = std::make_unique<Domain::Tile>(Domain::Position{0, 0, 0});
  copiedTile->emplaceGround(100, h.cd.getItemTypeByServerId(100));
  pasteTiles.emplace_back(Domain::Position{0, 0, 0}, std::move(copiedTile));
  h.session()->startPaste(pasteTiles, false);
  check(h.session()->isPasting(), "Precondition: startPaste must enter Paste mode");

  check(h.coord.hasCancelableOverride(),
        "hasCancelableOverride must be true when overrides are stacked");

  // 0) Active gesture blocks unwindEscapeLayer (caller cancels drag/lasso/box).
  check(!h.coord.unwindEscapeLayer(true) && h.session()->isPasting(),
        "Active gesture must prevent Escape cascade from cancelling Paste");

  // 1) Paste -> cancelled first.
  check(h.coord.unwindEscapeLayer(false) && !h.session()->isPasting() &&
            h.ctrl.isCurrentBrush(h.ctrl.getTownTempleBrush()),
        "1st Esc must cancel Paste only");

  // 2) TownTemplePick -> cancelled second, restores Bucket & grass!
  check(h.coord.unwindEscapeLayer(false) &&
            !h.ctrl.isCurrentBrush(h.ctrl.getTownTempleBrush()) &&
            h.ctrl.isBucketMode() && h.coord.isMagicWandToggled(),
        "2nd Esc must cancel TownTemplePick and restore previous Bucket mode");

  // 3) MagicWandToggle -> cancelled third.
  check(h.coord.unwindEscapeLayer(false) && !h.coord.isMagicWandToggled() &&
            !h.sel().isEmpty() && h.ctrl.isBucketMode(),
        "3rd Esc must cancel MagicWandToggle only");

  // 4) Selection -> cleared fourth.
  check(h.coord.unwindEscapeLayer(false) && h.sel().isEmpty() &&
            h.ctrl.isBucketMode(),
        "4th Esc must clear Selection only");

  // 5) Bucket -> exited fifth.
  check(h.coord.unwindEscapeLayer(false) && h.ctrl.isPaintMode() &&
            !h.coord.hasCancelableOverride(),
        "5th Esc must exit Bucket to Paint");

  // 6) Nothing left -> returns false.
  check(!h.coord.unwindEscapeLayer(false),
        "6th Esc with no overrides must return false");

  // Tab switch clears magicWandToggled_ and TownTemple without clearing destination selection.
  h.tabs.createNewMap(16, 16, 1098);
  auto *tabB = h.tabs.getActiveSession();
  tabB->getMap()->getOrCreateTile({2, 2, 7})->emplaceGround(100, nullptr);
  tabB->getSelectionService().selectGround(tabB->getMap(), {2, 2, 7});
  h.coord.toggleMagicWand();
  check(h.coord.isMagicWandToggled(), "Precondition: Magic Wand toggled ON");
  h.coord.onTabSwitched();
  check(!h.coord.isMagicWandToggled() &&
            !tabB->getSelectionService().isEmpty(),
        "onTabSwitched must clear magicWandToggled_ and preserve destination tab selection");

  // Registry clear() invalidates stale selectedBrush_ and reverts activeTool_ to Select.
  h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
  check(h.ctrl.isPaintMode() && h.ctrl.getSelectedBrush() == h.grass,
        "Precondition: grass active before reg.clear()");
  h.reg.clear();
  check(h.ctrl.isSelectMode() && h.ctrl.getSelectedBrush() == nullptr &&
            h.ctrl.getEffectiveBrushForFill() == nullptr,
        "BrushRegistry::clear() must invalidate stale selectedBrush_ and revert to Select");

  // Failed Bucket transitions (no brush selected or TownTemple active) must NOT drop Magic Wand toggle.
  h.coord.toggleMagicWand();
  check(h.coord.isMagicWandToggled(), "Magic Wand toggle ON before rejected Bucket");
  check(!h.coord.setBaseTool(CanvasBaseTool::Bucket) &&
            h.coord.isMagicWandToggled(),
        "Rejected setBaseTool(Bucket) without brush must preserve Magic Wand toggle");
  check(!h.coord.toggleBucketMode(true) && h.coord.isMagicWandToggled(),
        "Rejected toggleBucketMode() without brush must preserve Magic Wand toggle");
  h.coord.activateBrush(h.ctrl.getTownTempleBrush(),
                        BrushActivationReason::TownTemplePick);
  check(!h.coord.setBaseTool(CanvasBaseTool::Bucket) &&
            !h.coord.toggleBucketMode(true) && h.coord.isMagicWandToggled(),
        "Rejected Bucket transitions during TownTemplePick must preserve Magic Wand toggle");
}

void testMagicWandSpaceAndPaintToSelectTransitions() {
  CanvasTestHarness h;

  // 1) Paint (brush active) -> Tab Magic Wand -> Space returns straight to Paint brush.
  h.coord.activateBrush(h.chair, BrushActivationReason::UserPick);
  h.coord.toggleMagicWand();
  check(h.coord.isMagicWandToggled() && h.ctrl.isPaintMode(),
        "Precondition: Magic Wand toggled on top of Paint");
  check(h.coord.toggleSelectionTool() && !h.coord.isMagicWandToggled() &&
            h.ctrl.isPaintMode() && h.ctrl.getActivePaintBrush() == h.chair,
        "Space in toggled Magic Wand from Paint must exit Magic Wand back to active brush");

  // 2) Paint (brush active) -> Magic Wand selects an item -> base tool transitions to Select
  //    (remembering selectedBrush_ for Space), so releasing/exiting Tab leaves user in Select
  //    ready to drag the item without a brush stuck under the cursor!
  h.coord.toggleMagicWand();
  h.sel().selectGround(h.map(), {3, 3, 7});
  h.coord.onMagicWandSelectionApplied();
  check(h.ctrl.isSelectMode() && h.ctrl.getSelectedBrush() == h.chair &&
            !h.sel().isEmpty(),
        "Magic Wand selection in Paint must switch base tool to Select while keeping selection and remembered brush");

  // Space from Magic Wand after selection exits Magic Wand AND restores remembered brush (clearing selection).
  check(h.coord.toggleSelectionTool() && !h.coord.isMagicWandToggled() &&
            h.ctrl.isPaintMode() && h.ctrl.getActivePaintBrush() == h.chair &&
            h.sel().isEmpty(),
        "Space after Magic Wand selection must exit Magic Wand and return to remembered Paint brush");

  // 3) Same workflow when exiting Magic Wand via Tab release / Tab toggle-off instead of Space:
  h.coord.toggleMagicWand();
  h.sel().selectGround(h.map(), {3, 3, 7});
  h.coord.onMagicWandSelectionApplied();
  h.coord.toggleMagicWand(); // exits Magic Wand
  check(!h.coord.isMagicWandToggled() && h.ctrl.isSelectMode() &&
            !h.ctrl.hasBrush() && !h.sel().isEmpty(),
        "Exiting Magic Wand after selecting an item must leave user in Select mode with no active brush");
  // Next Space brings the remembered brush right back.
  check(h.coord.toggleSelectionTool() && h.ctrl.isPaintMode() &&
            h.ctrl.getActivePaintBrush() == h.chair && h.sel().isEmpty(),
        "Space after dragging Magic Wand selection must restore remembered brush");

  // 4) Bucket mode + Magic Wand mask selection MUST preserve Bucket mode!
  h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
  check(h.coord.setBaseTool(CanvasBaseTool::Bucket), "Enter Bucket mode");
  h.coord.toggleMagicWand();
  h.sel().selectGround(h.map(), {6, 6, 7});
  h.coord.onMagicWandSelectionApplied();
  check(h.ctrl.isBucketMode() && !h.sel().isEmpty(),
        "Magic Wand selection in Bucket mode must preserve Bucket mode for clipping mask");
  // Space from Magic Wand on top of Bucket exits Magic Wand and enters Select keeping mask.
  check(h.coord.toggleSelectionTool() && !h.coord.isMagicWandToggled() &&
            h.ctrl.isSelectMode() && !h.sel().isEmpty(),
        "Space from Magic Wand on Bucket must exit both Magic Wand and Bucket to Select keeping mask");

  // 5) Selecting a new brush (UserPick) or clicking Ribbon Select/Paint exits Magic Wand toggle.
  h.coord.toggleMagicWand();
  check(h.coord.isMagicWandToggled(), "Magic Wand toggle ON before UserPick");
  h.coord.activateBrush(h.sand, BrushActivationReason::UserPick);
  check(!h.coord.isMagicWandToggled() && h.ctrl.isPaintMode() &&
            h.ctrl.getActivePaintBrush() == h.sand,
        "UserPick brush activation must exit toggled Magic Wand");
  h.coord.toggleMagicWand();
  check(h.coord.isMagicWandToggled(), "Magic Wand toggle ON before Select");
  h.coord.setBaseTool(CanvasBaseTool::Select);
  check(!h.coord.isMagicWandToggled() && h.ctrl.isSelectMode(),
        "setBaseTool(Select) must exit toggled Magic Wand");

  // 6) End-to-end HotkeyController::processKey(GLFW_KEY_SPACE) with ImGui NavVisible=true
  //    must still exit toggled Magic Wand back to the active Paint brush.
  {
    TestHarness::ScopedHeadlessImGui imgui;
    ImGuiIO &io = ImGui::GetIO();
    io.WantTextInput = false;
    io.WantCaptureKeyboard = false;
    io.NavVisible = true;

    h.coord.activateBrush(h.chair, BrushActivationReason::UserPick);
    h.coord.toggleMagicWand();
    check(h.coord.isMagicWandToggled(), "Magic Wand toggled ON for NavVisible Space test");
    h.hotkeys.processKey(GLFW_KEY_SPACE, 0, true, false);
    check(!h.coord.isMagicWandToggled() && h.ctrl.isPaintMode() &&
              h.ctrl.getActivePaintBrush() == h.chair,
          "HotkeyController Space with NavVisible=true must exit toggled Magic Wand to Paint brush");
  }
}

void testResolveStateAndCoordinatorEdgeCases() {
  CanvasTestHarness h;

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
    h.sel().selectGround(h.map(), {3, 3, 7});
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
    h.tabs.createNewMap(16, 16, 1098);
    auto *tabDest = h.tabs.getActiveSession();
    tabDest->getMap()->getOrCreateTile({2, 2, 7})->emplaceGround(100, nullptr);

    h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
    tabDest->getSelectionService().selectGround(tabDest->getMap(), {2, 2, 7});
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
    CanvasTestHarness mh;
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
    mh.sel().selectGround(mh.map(), {3, 3, 7});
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

void testRestoreForgetAndMapPanelRightClickCancellation() {
  // 1) forgetSelectedBrush() clears selected brush, active brush, and Magic Wand toggle.
  {
    CanvasTestHarness h;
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
    CanvasTestHarness h;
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
    CanvasTestHarness mh;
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

} // namespace

int main() {
  try {
    testActivationAndOptionATransitionTable();
    testRmeReduxRightClickWorkflow();
    testLayeredEscapeCascadeAndTabSwitchAndRegistryClear();
    testMagicWandSpaceAndPaintToSelectTransitions();
    testResolveStateAndCoordinatorEdgeCases();
    testRestoreForgetAndMapPanelRightClickCancellation();
    std::cout << "CanvasModeCoordinatorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "CanvasModeCoordinatorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
