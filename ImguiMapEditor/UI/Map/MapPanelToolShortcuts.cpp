#include "MapPanelInput.h"
#include "Application/EditorSession.h"
#include "Brushes/BrushController.h"
#include "Domain/SelectionSettings.h"
#include "Presentation/NotificationHelper.h"
#include <imgui.h>

namespace MapEditor {
namespace UI {

void MapPanelInput::syncToolShortcuts(
    AppLogic::EditorSession *session,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    bool is_focused, bool any_popup_open) {
  const bool pressToHold =
      selection_settings && selection_settings->tool_shortcuts_press_to_hold;
  const ImGuiIO &io = ImGui::GetIO();
  const bool isPasting = session && session->isPasting();
  const bool isTownTemple =
      brush_controller_ && brush_controller_->getCurrentBrush() &&
      brush_controller_->getCurrentBrush()->getType() ==
          Brushes::BrushType::TownTemple;

  if (!pressToHold) {
    // Toggle mode (default): release any active spring-loaded Ctrl+D hold.
    bucket_hold_suppressed_until_release_ = false;
    bucket_hold_no_brush_notified_ = false;
    was_bucket_hold_active_ = false;
    if (brush_controller_ && brush_controller_->isBucketHoldActive()) {
      brush_controller_->endBucketHold();
    }

    if (isPasting || isTownTemple || lasso_mode_ != LassoMode::Inactive) {
      magic_wand_toggled_ = false;
      return;
    }

    const bool hasExtraMods =
        io.KeyCtrl || io.KeyShift || io.KeyAlt || io.KeySuper;
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false) && !any_popup_open &&
        !io.WantTextInput && !io.AppFocusLost && !hasExtraMods &&
        !is_drag_selecting_ && (is_hovered || is_focused)) {
      magic_wand_toggled_ = !magic_wand_toggled_;
    }
    return;
  }

  // Press & Hold mode: clear any sticky Magic Wand toggle and sync Ctrl+D hold.
  magic_wand_toggled_ = false;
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
      brush_controller_->endBucketHold();
    }
    return;
  }

  const bool hardBlocked =
      any_popup_open || io.WantTextInput || io.AppFocusLost || isPasting;
  if (hardBlocked) {
    if (brush_controller_->isBucketHoldActive()) {
      brush_controller_->endBucketHold();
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
      !brush_controller_->isBucketModeActive()) {
    const bool hasBlockingGesture =
        is_panning_ || is_drag_selecting_ || lasso_mode_ != LassoMode::Inactive;
    if (!hasBlockingGesture && (is_hovered || is_focused)) {
      if (brush_controller_->beginBucketHold()) {
        was_bucket_hold_active_ = true;
      } else if (!brush_controller_->hasBrush() &&
                 !brush_controller_->canRestoreLastBrush() &&
                 !bucket_hold_no_brush_notified_) {
        Presentation::showInfo("Select a brush first to use Bucket Fill.");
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
  return magic_wand_toggled_;
}

bool MapPanelInput::cancelMagicWandToggle() noexcept {
  if (!magic_wand_toggled_) {
    return false;
  }
  magic_wand_toggled_ = false;
  return true;
}

} // namespace UI
} // namespace MapEditor
