#include "MapPanelInput.h"
#include "Brushes/BrushController.h"
#include "Core/ICanvasModeService.h"
#include "Core/ISessionPasteView.h"
#include "Core/INotificationSink.h"
#include "Domain/SelectionSettings.h"
#include <imgui.h>

namespace MapEditor {
namespace UI {

void MapPanelInput::syncToolShortcuts(
    const Core::ISessionPasteView *paste_view,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    bool is_focused, bool any_popup_open) {
  const bool pressToHold =
      selection_settings && selection_settings->tool_shortcuts_press_to_hold;
  const ImGuiIO &io = ImGui::GetIO();
  const bool isPasting = paste_view && paste_view->isPasting();

  auto endHold = [this]() {
    if (mode_coordinator_) {
      mode_coordinator_->endBucketHold();
    }
  };

  if (!pressToHold) {
    // Toggle mode (default): release any active spring-loaded Ctrl+D hold.
    bucket_hold_suppressed_until_release_ = false;
    bucket_hold_no_brush_notified_ = false;
    was_bucket_hold_active_ = false;
    if (brush_controller_ && brush_controller_->isBucketHoldActive()) {
      endHold();
    }

    // Paste / TownTemple suspension is owned by CanvasModeCoordinator
    // (toggleMagicWand() / resolveState() / unwindEscapeLayer()).
    const bool hasExtraMods =
        io.KeyCtrl || io.KeyShift || io.KeyAlt || io.KeySuper;
    if (mode_coordinator_ && lasso_mode_ == LassoMode::Inactive &&
        ImGui::IsKeyPressed(ImGuiKey_Tab, false) && !any_popup_open &&
        !io.WantTextInput && !io.AppFocusLost && !hasExtraMods &&
        !is_drag_selecting_ && (is_hovered || is_focused)) {
      mode_coordinator_->toggleMagicWand();
    }
    return;
  }

  // Press & Hold mode: clear any sticky Magic Wand toggle and sync Ctrl+D hold.
  if (mode_coordinator_) {
    mode_coordinator_->cancelMagicWandToggle();
  }
  if (!brush_controller_) {
    return;
  }

  const bool ctrlDown = io.KeyCtrl || ImGui::IsKeyDown(ImGuiKey_LeftCtrl) ||
                        ImGui::IsKeyDown(ImGuiKey_RightCtrl);
  const bool blockedMods = io.KeyAlt || io.KeySuper;
  const bool chordDown = ctrlDown && !blockedMods && ImGui::IsKeyDown(ImGuiKey_D);
  if (!chordDown) {
    bucket_hold_suppressed_until_release_ = false;
    bucket_hold_no_brush_notified_ = false;
    was_bucket_hold_active_ = false;
    if (brush_controller_->isBucketHoldActive()) {
      endHold();
    }
    return;
  }

  const bool hardBlocked =
      any_popup_open || io.WantTextInput || io.AppFocusLost || isPasting;
  if (hardBlocked) {
    if (brush_controller_->isBucketHoldActive()) {
      endHold();
      bucket_hold_suppressed_until_release_ = true;
    } else if (was_bucket_hold_active_) {
      bucket_hold_suppressed_until_release_ = true;
    }
    was_bucket_hold_active_ = false;
    return;
  }

  if (was_bucket_hold_active_ && !brush_controller_->isBucketHoldActive()) {
    bucket_hold_suppressed_until_release_ = true;
    was_bucket_hold_active_ = false;
    return;
  }

  if (!brush_controller_->isBucketHoldActive() &&
      !bucket_hold_suppressed_until_release_ &&
      !brush_controller_->isBucketMode()) {
    const bool hasBlockingGesture =
        is_panning_ || is_drag_selecting_ || lasso_mode_ != LassoMode::Inactive;
    if (!hasBlockingGesture && (is_hovered || is_focused)) {
      const bool started =
          mode_coordinator_ && mode_coordinator_->beginBucketHold();
      if (started) {
        was_bucket_hold_active_ = true;
      } else if (brush_controller_->getSelectedBrush() == nullptr &&
                 !bucket_hold_no_brush_notified_) {
        Core::notifyInfo(notification_sink_,
                         "Select a brush first to use Bucket Fill.");
        bucket_hold_no_brush_notified_ = true;
      }
    }
  } else if (brush_controller_->isBucketHoldActive()) {
    was_bucket_hold_active_ = true;
  }
}

bool MapPanelInput::isMagicWandInputActive(
    const Domain::SelectionSettings *selection_settings) const noexcept {
  if (selection_settings && selection_settings->tool_shortcuts_press_to_hold) {
    return ImGui::IsKeyDown(ImGuiKey_Tab);
  }
  return mode_coordinator_ && mode_coordinator_->isMagicWandToggled();
}

} // namespace UI
} // namespace MapEditor
