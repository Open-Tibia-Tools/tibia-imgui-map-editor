#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/Coordination/MapBrushFeedbackCoordinator.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Core/BrushModeKey.h"
#include "Core/CanvasToolTypes.h"
#include "Core/KeyCodes.h"
#include "Domain/CopyBuffer.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/CanvasModeCoordinatorEdgeCases.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Map/MapPanelInput.h"
#include "Tests/TestEntry.h"
#include "Tests/WallUxTestHelpers.h"
#include <imgui.h>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <vector>

static_assert(!std::is_default_constructible_v<MapEditor::Core::BrushModeKey>);
static_assert(!std::is_copy_constructible_v<MapEditor::Core::BrushModeKey>);
static_assert(!std::is_copy_assignable_v<MapEditor::Core::BrushModeKey>);
static_assert(!std::is_move_constructible_v<MapEditor::Core::BrushModeKey>);
static_assert(!std::is_move_assignable_v<MapEditor::Core::BrushModeKey>);

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Core;
using namespace MapEditor::Domain;
using MapEditor::Domain::Selection::SelectionEntry;
using TestHarness::CanvasTestHarness;

void check(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testActivationAndOptionATransitionTable() {
  CanvasTestHarness h;

  // Select -> UserPick clears selection, enters Paint, installs preview.
  h.sel().addEntity(SelectionEntry::forGround({3, 3, 7}, 100u));
  check(h.coord.activateBrush(h.grass, BrushActivationReason::UserPick),
        "UserPick must succeed");
  check(h.ctrl.isPaintMode() && h.ctrl.getActivePaintBrush() == h.grass &&
            h.ctrl.getSelectedBrush() == h.grass && h.sel().isEmpty() &&
            h.session()->getPreviewService().hasPreview(),
        "Select -> UserPick must enter Paint, clear selection, and enable preview");

  // Paint -> Eyedropper clears selection (e.g., Magic Wand selection) and switches brush.
  h.sel().addEntity(SelectionEntry::forGround({3, 3, 7}, 100u));
  check(h.coord.selectBrushFromTile(*h.map()->getTile({6, 6, 7}),
                                    BrushPickMode::Smart, nullptr,
                                    BrushActivationReason::Eyedropper),
        "Eyedropper smart pick must succeed");
  check(h.ctrl.isPaintMode() && h.ctrl.getActivePaintBrush() == h.sand &&
            h.sel().isEmpty(),
        "Paint -> Eyedropper must switch brush and clear selection");

  // Paint -> Bucket preserves selection mask and clears brush preview.
  h.sel().addEntity(SelectionEntry::forGround({3, 3, 7}, 100u));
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
  h.sel().addEntity(SelectionEntry::forGround({3, 3, 7}, 100u));
  check(h.coord.setBaseTool(CanvasBaseTool::Bucket) && !h.sel().isEmpty(),
        "Enter Bucket with mask");
  check(h.coord.setBaseTool(CanvasBaseTool::Paint) && h.ctrl.isPaintMode() &&
            h.sel().isEmpty(),
        "Option A: Bucket -> setBaseTool(Paint) must clear selection mask");

  // Option A (ST-03): Bucket -> Ctrl+D toggle-off (cancelBucketMode) clears selection mask.
  h.sel().addEntity(SelectionEntry::forGround({3, 3, 7}, 100u));
  check(h.coord.toggleBucketMode(true) && h.ctrl.isBucketMode() &&
            !h.sel().isEmpty(),
        "Ctrl+D enter Bucket must preserve mask");
  check(!h.coord.toggleBucketMode(true) && h.ctrl.isPaintMode() &&
            h.sel().isEmpty(),
        "Option A: Ctrl+D toggle-off Bucket -> Paint must clear selection mask");

  // Bucket -> Space -> Space preserves selection mask!
  h.sel().addEntity(SelectionEntry::forGround({3, 3, 7}, 100u));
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
  h.sel().addEntity(SelectionEntry::forGround({6, 6, 7}, 101u));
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
  h.sel().addEntity(SelectionEntry::forGround({3, 3, 7}, 100u));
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
  {
    auto mapB = std::make_unique<Domain::ChunkedMap>();
    mapB->createNew(16, 16, 1098);
    h.tabs.openMap(std::move(mapB));
  }
  auto *tabB = h.tabs.getActiveSession();
  tabB->getMap()->getOrCreateTile({2, 2, 7})->emplaceGround(100, nullptr);
  tabB->getSelectionService().addEntity(SelectionEntry::forGround({2, 2, 7}, 100u));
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
  h.sel().addEntity(SelectionEntry::forGround({3, 3, 7}, 100u));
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
  h.sel().addEntity(SelectionEntry::forGround({3, 3, 7}, 100u));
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
  h.sel().addEntity(SelectionEntry::forGround({6, 6, 7}, 101u));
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

  // 6) End-to-end HotkeyController::processKey(KeyCode::Space) with ImGui NavVisible=true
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
    h.hotkeys.processKey(KeyCode::Space, KeyMod::None, true, false);
    check(!h.coord.isMagicWandToggled() && h.ctrl.isPaintMode() &&
              h.ctrl.getActivePaintBrush() == h.chair,
          "HotkeyController Space with NavVisible=true must exit toggled Magic Wand to Paint brush");
  }
}

void testBucketHoldAndMagicWandParity() {
  CanvasTestHarness h;
  auto evalToggleState = [&]() {
    return h.coord.resolveState(CanvasFrameInput{
        .isHovered = true, .magicWandInputActive = h.coord.isMagicWandToggled()});
  };

  // 1) Paint + magicWandToggled_: beginBucketHold cancels toggle so Bucket is active; end restores Paint.
  h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
  h.coord.toggleMagicWand();
  check(evalToggleState().isMagicWandActive() && !evalToggleState().isBucketActive(),
        "Precondition: toggled Magic Wand overrides Paint");
  check(h.coord.beginBucketHold() && h.ctrl.isBucketHoldActive() &&
            h.ctrl.isBucketMode() && !h.coord.isMagicWandToggled() &&
            evalToggleState().isBucketActive() && !evalToggleState().isMagicWandActive(),
        "beginBucketHold from Paint must cancel magicWandToggled_ and activate Bucket");
  h.coord.endBucketHold();
  check(!h.ctrl.isBucketHoldActive() && h.ctrl.isPaintMode() &&
            !h.coord.isMagicWandToggled() &&
            evalToggleState().baseTool == CanvasBaseTool::Paint &&
            evalToggleState().activeOverride == CanvasToolOverride::None,
        "endBucketHold must restore Paint cleanly without stale Magic Wand toggle");

  // 2) Select + mask + magicWandToggled_: beginBucketHold cancels toggle and keeps mask; end restores Select.
  h.coord.setBaseTool(CanvasBaseTool::Select);
  h.sel().addEntity(SelectionEntry::forGround({3, 3, 7}, 100u));
  h.coord.toggleMagicWand();
  check(h.coord.beginBucketHold() && h.ctrl.isBucketHoldActive() &&
            !h.coord.isMagicWandToggled() && !h.sel().isEmpty() &&
            evalToggleState().isBucketActive(),
        "beginBucketHold from Select must cancel magicWandToggled_ and preserve selection");
  h.coord.endBucketHold();
  check(!h.ctrl.isBucketHoldActive() && h.ctrl.isSelectMode() &&
            h.ctrl.getSelectedBrush() == h.grass && !h.sel().isEmpty() &&
            !h.coord.isMagicWandToggled(),
        "endBucketHold returning to Select must keep brush and mask");

  // 3) Persistent Bucket + magicWandToggled_: beginBucketHold is a non-hijacking no-op preserving toggle.
  check(h.coord.setBaseTool(CanvasBaseTool::Bucket), "Enter persistent Bucket");
  h.coord.toggleMagicWand();
  check(h.coord.beginBucketHold() && !h.ctrl.isBucketHoldActive() &&
            h.ctrl.isBucketMode() && h.coord.isMagicWandToggled(),
        "beginBucketHold during persistent Bucket must not hijack or drop Magic Wand toggle");
  h.coord.endBucketHold();
  check(h.ctrl.isBucketMode() && h.coord.isMagicWandToggled(),
        "endBucketHold must preserve persistent Bucket and Magic Wand toggle");

  // 4) Rejected beginBucketHold (TownTemplePick or no brush) must preserve magicWandToggled_.
  h.coord.activateBrush(h.ctrl.getTownTempleBrush(), BrushActivationReason::TownTemplePick);
  check(!h.coord.beginBucketHold() && h.coord.isMagicWandToggled(),
        "Rejected beginBucketHold during TownTemplePick must preserve magicWandToggled_");
  (void)h.coord.cancelTownTempleMode();
  h.coord.forgetSelectedBrush();
  h.coord.toggleMagicWand();
  check(!h.coord.beginBucketHold() && h.coord.isMagicWandToggled(),
        "Rejected beginBucketHold with no brush must preserve magicWandToggled_");

  // 5) Press & Hold Ctrl+D + Tab via MapPanelInput::syncToolShortcuts.
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
  UI::MapPanelInput panelInput;
  panelInput.setBrushController(&h.ctrl);
  panelInput.setModeCoordinator(&h.coord);
  h.coord.activateBrush(h.grass, BrushActivationReason::UserPick);
  h.coord.toggleMagicWand();
  h.selSettings.tool_shortcuts_press_to_hold = true;
  auto stepKeys = [&](bool ctrl, bool dKey, bool tab) {
    ImGuiIO &io = ImGui::GetIO();
    io.DeltaTime = 1.0f / 60.0f;
    io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
    io.AddKeyEvent(ImGuiKey_D, dKey);
    io.AddKeyEvent(ImGuiKey_Tab, tab);
    ImGui::NewFrame();
    panelInput.syncToolShortcuts(
        h.session(), &h.selSettings,
        {.is_hovered = true, .is_focused = true, .any_popup_open = false});
    const auto st = h.coord.resolveState(CanvasFrameInput{
        .isHovered = true,
        .magicWandInputActive = panelInput.isMagicWandInputActive(&h.selSettings)});
    ImGui::EndFrame();
    return st;
  };
  const auto holdSt = stepKeys(true, true, false);
  check(h.ctrl.isBucketHoldActive() && !h.coord.isMagicWandToggled() && holdSt.isBucketActive(),
        "Press-and-hold Ctrl+D must clear sticky Magic Wand toggle and activate Bucket");
  const auto holdTabSt = stepKeys(true, true, true);
  check(h.ctrl.isBucketHoldActive() && holdTabSt.isMagicWandActive() && !holdTabSt.isBucketActive(),
        "Holding Tab during Ctrl+D Bucket hold must allow Magic Wand mask override");
  const auto releaseTabSt = stepKeys(true, true, false);
  check(h.ctrl.isBucketHoldActive() && releaseTabSt.isBucketActive(),
        "Releasing Tab while holding Ctrl+D must return to active Bucket hold");
  const auto releaseAllSt = stepKeys(false, false, false);
  check(!h.ctrl.isBucketHoldActive() && h.ctrl.isPaintMode() &&
            releaseAllSt.baseTool == CanvasBaseTool::Paint,
        "Releasing Ctrl+D must end Bucket hold and restore Paint");
}

void testWallAltScrollResizePreservesMultiTilePreviewAndParity() {
  CanvasTestHarness h;
  auto wallPtr =
      WallUxTests::makeFullWall("cm_alt_scroll_wall", 1000, h.reg, false);
  auto *wall = wallPtr.get();
  h.reg.addBrush(std::move(wallPtr));

  h.brushSettings.setStandardSize(1);
  check(h.coord.activateBrush(wall, BrushActivationReason::UserPick),
        "WallBrush UserPick must succeed");

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
  UI::MapViewCamera cam;
  cam.setViewport({0.0f, 0.0f}, {640.0f, 480.0f});
  cam.setCameraPosition(0.0f, 0.0f);
  cam.setZoom(1.0f);
  cam.setCurrentFloor(7);

  Controllers::MapInputController inputWithFeedback(
      h.selSettings, &h.cd,
      std::make_unique<AppLogic::MapBrushFeedbackCoordinator>());
  inputWithFeedback.setBrushController(&h.ctrl);
  inputWithFeedback.setModeCoordinator(&h.coord);

  UI::MapPanelInput panelInput;
  panelInput.setBrushController(&h.ctrl);
  panelInput.setModeCoordinator(&h.coord);

  const Position anchor{10, 10, 7};
  auto &previewService = h.session()->getPreviewService();

  auto stepFrame = [&](bool altDown, bool ctrlDown, bool shiftDown,
                       float wheelY, bool mouseDown = false,
                       bool isHovered = true) {
    const glm::vec2 screen = cam.tileToScreen(anchor) + glm::vec2(16.0f, 16.0f);
    ImGuiIO &io = ImGui::GetIO();
    io.DeltaTime = 1.0f / 60.0f;
    io.AddMousePosEvent(screen.x, screen.y);
    io.AddKeyEvent(ImGuiMod_Alt, altDown);
    io.AddKeyEvent(ImGuiMod_Ctrl, ctrlDown);
    io.AddKeyEvent(ImGuiMod_Shift, shiftDown);
    if (wheelY != 0.0f) {
      io.AddMouseWheelEvent(0.0f, wheelY);
    }
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, mouseDown);
    ImGui::NewFrame();
    panelInput.handleInput(cam, h.session(), &inputWithFeedback, &h.selSettings,
                           isHovered, true, 0);
    const uint32_t effBrushMods = panelInput.readEffectiveBrushModifiers(io);
    const int effInputMods = panelInput.readEffectiveInputModifierMask(io);
    previewService.updateModifiers(effBrushMods);
    previewService.updateCursor(anchor);
    previewService.prepare();
    ImGui::EndFrame();
    return std::pair{effBrushMods, effInputMods};
  };

  auto previewWallPositions = [&]() {
    std::set<Position> positions;
    for (const auto &tile : previewService.getPreviewTiles()) {
      if (!tile.items.empty()) {
        positions.emplace(anchor.x + tile.relativePosition.x,
                          anchor.y + tile.relativePosition.y,
                          static_cast<int16_t>(anchor.z +
                                               tile.relativePosition.z));
      }
    }
    return positions;
  };

  // 1) Plain Alt without scrolling still enters single-tile Wall Alt-click mode.
  const auto [plainAltBrush, plainAltInput] =
      stepFrame(true, false, false, 0.0f);
  check((plainAltBrush & Brushes::Modifiers::Alt) != 0u &&
            Core::hasMod(plainAltInput, KeyMod::Alt),
        "Holding Alt without scrolling must preserve Alt modifier");
  const auto singlePreview = previewWallPositions();
  check(singlePreview.size() == 1u && singlePreview.contains(anchor),
        "Plain Alt hold on WallBrush must collapse preview to anchor tile");

  // 2) Alt + Scroll up/down suppresses Alt and dynamically resizes wall ring.
  const auto [resizeUpBrush, resizeUpInput] =
      stepFrame(true, false, false, -1.0f);
  check(resizeUpBrush == 0u && resizeUpInput == 0,
        "Alt+Scroll resize must suppress Alt modifier for preview and strokes");
  const auto ringSize2 = previewWallPositions();
  check(h.brushSettings.getStandardSize() == 2 && ringSize2.size() == 16u &&
            !ringSize2.contains(anchor),
        "Alt+Scroll resize to size 2 must preview the full 16-tile wall ring");

  const auto [resizeDownBrush, resizeDownInput] =
      stepFrame(true, false, false, 1.0f);
  check(resizeDownBrush == 0u && resizeDownInput == 0,
        "Continued Alt+Scroll must keep Alt suppressed while Alt is held");
  const auto ringSize1 = previewWallPositions();
  check(h.brushSettings.getStandardSize() == 1 && ringSize1.size() == 8u &&
            !ringSize1.contains(anchor),
        "Alt+Scroll resize back to size 1 must preview the full 8-tile wall ring");

  // 3) Ctrl+Alt remains intact even while alt_scroll_resize_active_ is true.
  const auto [ctrlAltBrush, ctrlAltInput] = stepFrame(true, true, false, 0.0f);
  check((ctrlAltBrush & (Brushes::Modifiers::Ctrl | Brushes::Modifiers::Alt)) ==
                (Brushes::Modifiers::Ctrl | Brushes::Modifiers::Alt) &&
            Core::hasMod(ctrlAltInput, KeyMod::Control) &&
            Core::hasMod(ctrlAltInput, KeyMod::Alt),
        "Ctrl+Alt must preserve both modifiers during Alt+Scroll resize state");
  const auto [afterCtrlBrush, afterCtrlInput] =
      stepFrame(true, false, false, 0.0f);
  check(afterCtrlBrush == 0u && afterCtrlInput == 0,
        "Releasing Ctrl while keeping Alt held must keep Alt suppressed");

  // 4) Clicking LMB before releasing Alt commits the exact displayed ring.
  (void)stepFrame(true, false, false, 0.0f, true);
  (void)stepFrame(true, false, false, 0.0f, false);
  std::set<Position> committedWalls;
  for (int y = anchor.y - 3; y <= anchor.y + 3; ++y) {
    for (int x = anchor.x - 3; x <= anchor.x + 3; ++x) {
      const Position p{x, y, anchor.z};
      const Tile *t = h.map()->getTile(p);
      if (!t) continue;
      for (const auto &it : t->getItems()) {
        if (it && wall->ownsItem(it.get())) {
          committedWalls.insert(p);
          break;
        }
      }
    }
  }
  check(committedWalls == ringSize1,
        "WallBrush commit while Alt remains held after Alt+Scroll must match displayed ring preview");

  // 5) Releasing Alt (even off-canvas) clears the resize gesture state.
  (void)stepFrame(false, false, false, 0.0f, false, false);
  const auto [reAltBrush, reAltInput] = stepFrame(true, false, false, 0.0f);
  check((reAltBrush & Brushes::Modifiers::Alt) != 0u &&
            Core::hasMod(reAltInput, KeyMod::Alt) &&
            previewWallPositions().size() == 1u,
        "Releasing Alt must restore single-tile Wall Alt-click mode");

  // 6) reset() clears alt_scroll_resize_active_ while Alt stays held.
  (void)stepFrame(true, false, false, -1.0f);
  panelInput.reset();
  const auto [postResetBrush, postResetInput] =
      stepFrame(true, false, false, 0.0f);
  check((postResetBrush & Brushes::Modifiers::Alt) != 0u &&
            Core::hasMod(postResetInput, KeyMod::Alt),
        "MapPanelInput::reset() must clear Alt+Scroll resize suppression");

  // 7) Ctrl+Alt+Scroll must NOT arm Alt+Scroll suppression.
  (void)stepFrame(true, true, false, -1.0f);
  const auto [postCtrlScrollBrush, postCtrlScrollInput] =
      stepFrame(true, false, false, 0.0f);
  check((postCtrlScrollBrush & Brushes::Modifiers::Alt) != 0u &&
            Core::hasMod(postCtrlScrollInput, KeyMod::Alt),
        "Ctrl+Alt+Scroll must not arm Alt+Scroll resize suppression");

  // 8) Leaving Paint mode clears alt_scroll_resize_active_.
  (void)stepFrame(true, false, false, -1.0f);
  check(h.coord.setBaseTool(CanvasBaseTool::Select),
        "Switching to Select tool must succeed");
  (void)stepFrame(true, false, false, 0.0f);
  check(h.coord.activateBrush(wall, BrushActivationReason::UserPick),
        "Returning to WallBrush must succeed");
  const auto [postModeExitBrush, postModeExitInput] =
      stepFrame(true, false, false, 0.0f);
  check((postModeExitBrush & Brushes::Modifiers::Alt) != 0u &&
            Core::hasMod(postModeExitInput, KeyMod::Alt),
        "Exiting Paint mode must clear Alt+Scroll resize suppression");
}

} // namespace

TME_TEST_MAIN(CanvasModeCoordinatorTests) {
  try {
    testActivationAndOptionATransitionTable();
    testRmeReduxRightClickWorkflow();
    testLayeredEscapeCascadeAndTabSwitchAndRegistryClear();
    testMagicWandSpaceAndPaintToSelectTransitions();
    CanvasModeCoordinatorEdgeCases::runAll();
    testBucketHoldAndMagicWandParity();
    testWallAltScrollResizePreservesMultiTilePreviewAndParity();
    std::cout << "CanvasModeCoordinatorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "CanvasModeCoordinatorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
