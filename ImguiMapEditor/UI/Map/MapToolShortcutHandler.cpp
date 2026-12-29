#include "MapToolShortcutHandler.h"

#include "Brushes/BrushController.h"
#include "Core/ICanvasModeService.h"
#include "Core/ISessionPasteView.h"
#include "Domain/SelectionSettings.h"
#include <imgui.h>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace UI {

void MapToolShortcutHandler::clearHoldTracking() noexcept {
  bucket_hold_suppressed_until_release_ = false;
  bucket_hold_no_brush_notified_ = false;
  was_bucket_hold_active_ = false;
}

void MapToolShortcutHandler::reset(Core::ICanvasModeService *mode_coordinator) {
  clearHoldTracking();
  if (mode_coordinator) {
    mode_coordinator->cancelMagicWandToggle();
    mode_coordinator->endBucketHold();
  }
}

void MapToolShortcutHandler::sync(const ToolShortcutSyncContext &ctx) {
  const bool press_to_hold =
      ctx.selection_settings &&
      ctx.selection_settings->tool_shortcuts_press_to_hold;
  if (!press_to_hold) {
    syncToggleMode(ctx);
  } else {
    syncPressToHoldMode(ctx);
  }
}

void MapToolShortcutHandler::syncToggleMode(
    const ToolShortcutSyncContext &ctx) {
  // Toggle mode (default): release any active spring-loaded Ctrl+D hold.
  clearHoldTracking();
  if (ctx.brush_controller && ctx.brush_controller->isBucketHoldActive() &&
      ctx.mode_coordinator) {
    ctx.mode_coordinator->endBucketHold();
  }

  // Paste / TownTemple suspension is owned by CanvasModeCoordinator
  // (toggleMagicWand() / resolveState() / unwindEscapeLayer()).
  const ImGuiIO &io = ImGui::GetIO();
  const bool has_extra_mods =
      io.KeyCtrl || io.KeyShift || io.KeyAlt || io.KeySuper;
  if (ctx.mode_coordinator && !ctx.is_lasso_active &&
      ImGui::IsKeyPressed(ImGuiKey_Tab, false) && !ctx.any_popup_open &&
      !io.WantTextInput && !io.AppFocusLost && !has_extra_mods &&
      !ctx.is_drag_selecting && (ctx.is_hovered || ctx.is_focused)) {
    ctx.mode_coordinator->toggleMagicWand();
  }
}

void MapToolShortcutHandler::syncPressToHoldMode(
    const ToolShortcutSyncContext &ctx) {
  // Press & Hold mode: clear any sticky Magic Wand toggle and sync Ctrl+D hold.
  if (ctx.mode_coordinator) {
    ctx.mode_coordinator->cancelMagicWandToggle();
  }
  if (!ctx.brush_controller) {
    return;
  }

  const ImGuiIO &io = ImGui::GetIO();
  const bool is_pasting = ctx.paste_view && ctx.paste_view->isPasting();
  const bool ctrl_down = io.KeyCtrl || ImGui::IsKeyDown(ImGuiKey_LeftCtrl) ||
                         ImGui::IsKeyDown(ImGuiKey_RightCtrl);
  const bool blocked_mods = io.KeyAlt || io.KeySuper;
  const bool chord_down =
      ctrl_down && !blocked_mods && ImGui::IsKeyDown(ImGuiKey_D);
  if (!chord_down) {
    clearHoldTracking();
    if (ctx.brush_controller->isBucketHoldActive() && ctx.mode_coordinator) {
      ctx.mode_coordinator->endBucketHold();
    }
    return;
  }

  const bool hard_blocked = ctx.any_popup_open || io.WantTextInput ||
                            io.AppFocusLost || is_pasting;
  if (hard_blocked) {
    if (ctx.brush_controller->isBucketHoldActive()) {
      if (ctx.mode_coordinator) {
        ctx.mode_coordinator->endBucketHold();
      }
      bucket_hold_suppressed_until_release_ = true;
    } else if (was_bucket_hold_active_) {
      bucket_hold_suppressed_until_release_ = true;
    }
    was_bucket_hold_active_ = false;
    return;
  }

  if (was_bucket_hold_active_ && !ctx.brush_controller->isBucketHoldActive()) {
    bucket_hold_suppressed_until_release_ = true;
    was_bucket_hold_active_ = false;
    return;
  }

  if (!ctx.brush_controller->isBucketHoldActive() &&
      !bucket_hold_suppressed_until_release_ &&
      !ctx.brush_controller->isBucketMode()) {
    const bool has_blocking_gesture =
        ctx.is_panning || ctx.is_drag_selecting || ctx.is_lasso_active;
    if (!has_blocking_gesture && (ctx.is_hovered || ctx.is_focused)) {
      const bool started =
          ctx.mode_coordinator && ctx.mode_coordinator->beginBucketHold();
      if (started) {
        was_bucket_hold_active_ = true;
      } else if (ctx.brush_controller->getSelectedBrush() == nullptr &&
                 !bucket_hold_no_brush_notified_) {
        spdlog::info(
            "[MapToolShortcutHandler] Select a brush first to use Bucket Fill.");
        bucket_hold_no_brush_notified_ = true;
      }
    }
  } else if (ctx.brush_controller->isBucketHoldActive()) {
    was_bucket_hold_active_ = true;
  }
}

bool MapToolShortcutHandler::isMagicWandInputActive(
    const Domain::SelectionSettings *selection_settings,
    const Core::ICanvasModeService *mode_coordinator) const noexcept {
  if (selection_settings && selection_settings->tool_shortcuts_press_to_hold) {
    return ImGui::IsKeyDown(ImGuiKey_Tab);
  }
  return mode_coordinator && mode_coordinator->isMagicWandToggled();
}

} // namespace UI
} // namespace MapEditor
