#include "Application/Coordination/CanvasModeCoordinator.h"

#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/Core/IBrush.h"
#include "Services/Selection/SelectionService.h"
#include <utility>

namespace MapEditor::AppLogic {

namespace {

enum class SelectionPolicy : uint8_t {
  Preserve,
  Clear,
};

void applySelectionPolicy(
    const CanvasModeCoordinator::SessionModeCallbacks &callbacks,
    SelectionPolicy policy) {
  if (policy == SelectionPolicy::Clear && callbacks.clearSelection) {
    callbacks.clearSelection();
  }
}

} // namespace

CanvasModeCoordinator::SessionModeCallbacks
CanvasModeCoordinator::makeTabSessionCallbacks(MapTabManager &tab_manager) {
  return SessionModeCallbacks{
      .isPasting =
          [&tab_manager]() {
            const auto *session = tab_manager.getActiveSession();
            return session && session->isPasting();
          },
      .cancelPaste =
          [&tab_manager]() {
            if (auto *session = tab_manager.getActiveSession()) {
              session->cancelPaste();
            }
          },
      .hasSelection =
          [&tab_manager]() {
            const auto *session = tab_manager.getActiveSession();
            return session && !session->getSelectionService().isEmpty();
          },
      .clearSelection =
          [&tab_manager]() {
            if (auto *session = tab_manager.getActiveSession()) {
              session->clearSelection();
            }
          },
  };
}

CanvasModeCoordinator::CanvasModeCoordinator(
    Brushes::BrushController &brushController,
    SessionModeCallbacks sessionCallbacks) noexcept
    : brushController_(brushController),
      sessionCallbacks_(std::move(sessionCallbacks)) {}

bool CanvasModeCoordinator::isSessionPasting() const noexcept {
  return sessionCallbacks_.isPasting && sessionCallbacks_.isPasting();
}

bool CanvasModeCoordinator::hasSessionSelection() const noexcept {
  return sessionCallbacks_.hasSelection && sessionCallbacks_.hasSelection();
}

bool CanvasModeCoordinator::isMagicWandSuspended() const noexcept {
  return isSessionPasting() ||
         brushController_.isCurrentBrush(
             brushController_.getTownTempleBrush());
}

void CanvasModeCoordinator::applyPostActivationPolicy(
    const Brushes::IBrush *activeBrush, bool wasBucket,
    Core::BrushActivationReason reason) {
  if (wasBucket) {
    if (reason == Core::BrushActivationReason::ContextMenuPick &&
        (!activeBrush || !brushController_.canFillBrush(activeBrush))) {
      if (brushController_.setActiveTool(Core::CanvasBaseTool::Paint,
                                         makeModeMutationKey())) {
        applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Clear);
      }
    } else {
      applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Preserve);
    }
  } else {
    applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Clear);
  }
}

bool CanvasModeCoordinator::activateBrush(const Brushes::IBrush *brush,
                                          Core::BrushActivationReason reason) {
  if (!brush) {
    setBaseTool(Core::CanvasBaseTool::Select);
    return false;
  }
  Brushes::IBrush *mutableBrush = brushController_.resolveMutableBrush(brush);
  if (!mutableBrush) {
    return false;
  }
  return activateMutableBrush(mutableBrush, reason);
}

bool CanvasModeCoordinator::activateMutableBrush(
    Brushes::IBrush *brush, Core::BrushActivationReason reason) {
  if (!brush) {
    setBaseTool(Core::CanvasBaseTool::Select);
    return false;
  }

  if (reason == Core::BrushActivationReason::TownTemplePick) {
    brushController_.setBrush(brush, makeModeMutationKey());
    applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Preserve);
    return true;
  }

  const bool wasBucket = brushController_.isBucketMode();
  cancelMagicWandToggle();
  brushController_.setBrush(brush, makeModeMutationKey());
  applyPostActivationPolicy(brush, wasBucket, reason);
  return true;
}

bool CanvasModeCoordinator::finalizeTileSelection(
    bool wasBucket, Core::BrushActivationReason reason) {
  const auto *active = brushController_.getCurrentBrush();
  if (reason == Core::BrushActivationReason::TownTemplePick) {
    applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Preserve);
    return true;
  }

  cancelMagicWandToggle();
  applyPostActivationPolicy(active, wasBucket, reason);
  return true;
}

bool CanvasModeCoordinator::selectBrushFromTile(
    const Domain::Tile &tile, Brushes::BrushPickMode mode,
    const Domain::Item *preferredItem, Core::BrushActivationReason reason) {
  const bool wasBucket = brushController_.isBucketMode();
  if (!brushController_.selectBrushFromTile(tile, mode, preferredItem,
                                            makeModeMutationKey())) {
    return false;
  }
  return finalizeTileSelection(wasBucket, reason);
}

bool CanvasModeCoordinator::selectResolvedBrush(
    const Brushes::ResolvedBrushSelection &selection,
    Core::BrushActivationReason reason) {
  const bool wasBucket = brushController_.isBucketMode();
  if (!brushController_.selectResolvedBrush(selection, makeModeMutationKey())) {
    return false;
  }
  return finalizeTileSelection(wasBucket, reason);
}

bool CanvasModeCoordinator::setBaseTool(Core::CanvasBaseTool tool) {
  if (tool == Core::CanvasBaseTool::Select) {
    cancelMagicWandToggle();
    return brushController_.setActiveTool(Core::CanvasBaseTool::Select,
                                          makeModeMutationKey());
  }

  if (tool == Core::CanvasBaseTool::Paint) {
    if (!brushController_.setActiveTool(Core::CanvasBaseTool::Paint,
                                        makeModeMutationKey())) {
      return false;
    }
    cancelMagicWandToggle();
    // Entering Paint from either Select or Bucket clears selection.
    applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Clear);
    return true;
  }

  // Bucket preserves selection mask and cancels sticky Magic Wand toggle only
  // when transitioning into Bucket actually succeeds.
  const bool entered = brushController_.setActiveTool(
      Core::CanvasBaseTool::Bucket, makeModeMutationKey());
  if (entered) {
    cancelMagicWandToggle();
  }
  return entered;
}

bool CanvasModeCoordinator::toggleSelectionTool() {
  if (brushController_.isCurrentBrush(brushController_.getTownTempleBrush())) {
    brushController_.cancelTownTempleMode(makeModeMutationKey());
    brushController_.switchToSelectTool(makeModeMutationKey());
    cancelMagicWandToggle();
    return true;
  }

  if (magicWandToggled_) {
    cancelMagicWandToggle();
    if (brushController_.isBucketMode()) {
      brushController_.switchToSelectTool(makeModeMutationKey());
      return true;
    }
    if (brushController_.isSelectMode() &&
        brushController_.getSelectedBrush() != nullptr) {
      if (brushController_.setActiveTool(Core::CanvasBaseTool::Paint,
                                         makeModeMutationKey())) {
        applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Clear);
      }
      return true;
    }
    if (brushController_.isPaintMode()) {
      applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Clear);
    }
    return true;
  }

  if (!brushController_.isSelectMode()) {
    brushController_.switchToSelectTool(makeModeMutationKey());
    return true;
  }

  if (!brushController_.toggleSelectionTool(makeModeMutationKey())) {
    return false;
  }
  if (brushController_.isPaintMode()) {
    applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Clear);
  }
  return true;
}

bool CanvasModeCoordinator::toggleBucketMode(bool ignoreCtrlUntilReleased) {
  if (brushController_.isCurrentBrush(brushController_.getTownTempleBrush())) {
    return false;
  }
  if (brushController_.isBucketMode()) {
    cancelMagicWandToggle();
    cancelBucketMode();
    return false;
  }
  if (brushController_.getSelectedBrush() == nullptr) {
    return false;
  }
  const bool entered = brushController_.enterBucketMode(
      makeModeMutationKey(), ignoreCtrlUntilReleased);
  if (entered) {
    cancelMagicWandToggle();
  }
  return entered;
}

bool CanvasModeCoordinator::beginBucketHold() {
  const bool wasBucket = brushController_.isBucketMode();
  const bool started = brushController_.beginBucketHold(makeModeMutationKey());
  if (started && !wasBucket) {
    cancelMagicWandToggle();
  }
  return started;
}

void CanvasModeCoordinator::endBucketHold() {
  brushController_.endBucketHold(makeModeMutationKey());
}

void CanvasModeCoordinator::cancelBucketMode() {
  if (brushController_.isBucketHoldActive()) {
    endBucketHold();
    return;
  }
  if (!brushController_.isBucketMode()) {
    return;
  }
  brushController_.cancelBucketMode(makeModeMutationKey());
  if (brushController_.isPaintMode()) {
    // Toggling Bucket off back to Paint clears selection mask.
    applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Clear);
  }
}

bool CanvasModeCoordinator::cancelTownTempleMode() {
  return brushController_.cancelTownTempleMode(makeModeMutationKey());
}

void CanvasModeCoordinator::forgetSelectedBrush() {
  cancelMagicWandToggle();
  brushController_.forgetSelectedBrush(makeModeMutationKey());
}

void CanvasModeCoordinator::resetMapScopedBrushState() {
  brushController_.resetMapScopedBrushState(makeModeMutationKey());
}

void CanvasModeCoordinator::restoreMapScopedBrushState(
    const Domain::MapBrushSessionState &state, const Domain::ChunkedMap *map) {
  brushController_.restoreMapScopedBrushState(state, map,
                                              makeModeMutationKey());
}

bool CanvasModeCoordinator::cancelPasteIfActive() {
  if (!isSessionPasting()) {
    return false;
  }
  if (sessionCallbacks_.cancelPaste) {
    sessionCallbacks_.cancelPaste();
  }
  return true;
}

Core::RightClickTransition CanvasModeCoordinator::handleCanvasRightClick(
    bool hasNonEmptySelection, bool clickedInsideSelection) {
  if (cancelPasteIfActive()) {
    return Core::RightClickTransition::CancelledOverride;
  }
  if (brushController_.cancelTownTempleMode(makeModeMutationKey())) {
    return Core::RightClickTransition::CancelledOverride;
  }

  if (magicWandToggled_ && !hasNonEmptySelection) {
    cancelMagicWandToggle();
    return Core::RightClickTransition::CancelledOverride;
  }

  if (brushController_.isBucketMode()) {
    if (hasNonEmptySelection) {
      return Core::RightClickTransition::OpenMenuPreservingBrush;
    }
    cancelBucketMode();
    return Core::RightClickTransition::CancelledOverride;
  }

  if (brushController_.isPaintMode()) {
    if (hasNonEmptySelection && clickedInsideSelection) {
      return Core::RightClickTransition::OpenMenuPreservingBrush;
    }
    // RME Redux UX: right-clicking an unselected tile in Paint enters Select
    // (remembering selectedBrush_ for Space) and opens the context menu, so
    // dismissing the menu with LMB outside leaves the user in Select mode.
    brushController_.switchToSelectTool(makeModeMutationKey());
    return Core::RightClickTransition::OpenMenuInSelectMode;
  }

  return Core::RightClickTransition::OpenMenuInSelectMode;
}

void CanvasModeCoordinator::toggleMagicWand() noexcept {
  if (isMagicWandSuspended()) {
    return;
  }
  magicWandToggled_ = !magicWandToggled_;
}

bool CanvasModeCoordinator::cancelMagicWandToggle() noexcept {
  if (!magicWandToggled_) {
    return false;
  }
  magicWandToggled_ = false;
  return true;
}

void CanvasModeCoordinator::onMagicWandSelectionApplied() {
  // Selecting items with Magic Wand while in Paint mode switches the base tool
  // to Select (remembering selectedBrush_ for Space) so releasing/exiting Tab
  // immediately lets the user drag/edit the selection without a brush active.
  // Bucket mode intentionally stays active so Magic Wand serves as a fill mask.
  if (brushController_.isPaintMode()) {
    brushController_.setActiveTool(Core::CanvasBaseTool::Select,
                                   makeModeMutationKey());
  }
}

bool CanvasModeCoordinator::hasCancelableOverride() const noexcept {
  if (isSessionPasting()) {
    return true;
  }
  if (brushController_.isCurrentBrush(brushController_.getTownTempleBrush()) ||
      brushController_.isBucketMode()) {
    return true;
  }
  return magicWandToggled_;
}

bool CanvasModeCoordinator::unwindEscapeLayer(bool hasActiveGesture) {
  if (hasActiveGesture) {
    return false;
  }
  if (cancelPasteIfActive()) {
    return true;
  }
  if (brushController_.cancelTownTempleMode(makeModeMutationKey())) {
    return true;
  }
  if (cancelMagicWandToggle()) {
    return true;
  }
  if (hasSessionSelection()) {
    applySelectionPolicy(sessionCallbacks_, SelectionPolicy::Clear);
    return true;
  }
  if (brushController_.isBucketMode()) {
    cancelBucketMode();
    return true;
  }
  return false;
}

Core::ActiveCanvasToolState CanvasModeCoordinator::resolveState(
    const Core::CanvasFrameInput &input) const noexcept {
  Core::ActiveCanvasToolState state;
  state.baseTool = brushController_.getActiveTool();
  state.isPanning = input.isPanning;
  state.isLassoActive = input.isLassoActive;
  state.isItemDragging = input.isItemDragging;
  state.isBoxSelecting = input.isBoxSelecting;

  if (isSessionPasting()) {
    state.activeOverride = Core::CanvasToolOverride::Paste;
  } else if (brushController_.isCurrentBrush(
                 brushController_.getTownTempleBrush())) {
    state.activeOverride = Core::CanvasToolOverride::TownTemplePick;
  } else if (input.isHovered && !input.wantTextInput && !input.appFocusLost &&
             input.magicWandInputActive && !input.hasActiveGesture) {
    state.activeOverride = Core::CanvasToolOverride::MagicWand;
  } else {
    state.activeOverride = Core::CanvasToolOverride::None;
  }
  return state;
}

void CanvasModeCoordinator::onTabSwitched() {
  magicWandToggled_ = false;
  if (brushController_.isBucketHoldActive()) {
    brushController_.endBucketHold(makeModeMutationKey());
  }
  (void)brushController_.cancelTownTempleMode(makeModeMutationKey());
}

} // namespace MapEditor::AppLogic
