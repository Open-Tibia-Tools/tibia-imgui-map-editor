#include "MapPanelInput.h"

#include "Brushes/BrushController.h"
#include "Core/Config.h"
#include "Core/ICanvasModeService.h"
#include "Core/IEditorSessionView.h"
#include "Core/IMapInputHandler.h"
#include "Core/KeyCodes.h"
#include "Domain/SelectionSettings.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Core/ImGuiKeyMap.h"
#include <imgui.h>
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor {
namespace UI {

namespace {

int readModifierMask(const ImGuiIO &io, bool suppress_alt = false) noexcept {
  constexpr Core::KeyMod kInputMods =
      Core::KeyMod::Control | Core::KeyMod::Shift | Core::KeyMod::Alt;
  Core::KeyMod mods = readImGuiMods(io) & kInputMods;
  if (suppress_alt) {
    mods &= ~Core::KeyMod::Alt;
  }
  return static_cast<int>(Core::toMask(mods));
}

bool isAltKeyDown(const ImGuiIO &io) noexcept {
  return Core::hasMod(readImGuiMods(io), Core::KeyMod::Alt) ||
         ImGui::IsKeyDown(ImGuiKey_LeftAlt) ||
         ImGui::IsKeyDown(ImGuiKey_RightAlt);
}

bool isCtrlKeyDown(const ImGuiIO &io) noexcept {
  return Core::hasMod(readImGuiMods(io), Core::KeyMod::Control);
}

size_t dispatchMagicWandClick(const MapViewCamera &camera,
                              const glm::vec2 &mouse_pos, int mods,
                              Core::IMapInputHandler *input_controller,
                              Core::IEditorSessionView *session,
                              int64_t anim_time_ms) {
  if (!input_controller || !session) {
    return 0;
  }
  const Domain::Position tile_pos = camera.screenToTile(mouse_pos);
  const glm::vec2 pixel_offset =
      (mouse_pos - camera.tileToScreen(tile_pos)) / camera.getZoom();
  return input_controller->onMagicWandClick(camera, tile_pos, pixel_offset,
                                            mods, session, anim_time_ms);
}

} // namespace

void MapPanelInput::syncAltScrollResizeState(const ImGuiIO &io) noexcept {
  const bool in_paint_mode =
      brush_controller_ && brush_controller_->isPaintMode();
  if (!isAltKeyDown(io) || !in_paint_mode) {
    alt_scroll_resize_active_ = false;
  }
}

bool MapPanelInput::shouldSuppressAltModifier(
    const ImGuiIO &io) const noexcept {
  const Core::KeyMod mods = readImGuiMods(io);
  return alt_scroll_resize_active_ && Core::hasMod(mods, Core::KeyMod::Alt) &&
         !Core::hasMod(mods, Core::KeyMod::Control);
}

uint32_t MapPanelInput::readBrushModifiers(const ImGuiIO &io) noexcept {
  uint32_t mods = 0;
  if (io.KeyCtrl) mods |= Brushes::Modifiers::Ctrl;
  if (io.KeyShift) mods |= Brushes::Modifiers::Shift;
  if (io.KeyAlt) mods |= Brushes::Modifiers::Alt;
  return mods;
}

uint32_t
MapPanelInput::readEffectiveBrushModifiers(const ImGuiIO &io) const noexcept {
  uint32_t mods = readBrushModifiers(io);
  if (shouldSuppressAltModifier(io)) {
    mods &= ~Brushes::Modifiers::Alt;
  }
  return mods;
}

int MapPanelInput::readEffectiveInputModifierMask(
    const ImGuiIO &io) const noexcept {
  return readModifierMask(io, shouldSuppressAltModifier(io));
}

void MapPanelInput::syncToolShortcuts(
    const Core::ISessionPasteView *paste_view,
    const Domain::SelectionSettings *selection_settings,
    const ToolShortcutFrameState &frame_state) {
  tool_shortcuts_.sync(ToolShortcutSyncContext{
      .paste_view = paste_view,
      .selection_settings = selection_settings,
      .brush_controller = brush_controller_,
      .mode_coordinator = mode_coordinator_,
      .is_hovered = frame_state.is_hovered,
      .is_focused = frame_state.is_focused,
      .any_popup_open = frame_state.any_popup_open,
      .is_panning = is_panning_,
      .is_drag_selecting = selection_gestures_.isDragSelecting(),
      .is_lasso_active = selection_gestures_.isLassoActive(),
  });
}

bool MapPanelInput::isMagicWandInputActive(
    const Domain::SelectionSettings *selection_settings) const noexcept {
  return tool_shortcuts_.isMagicWandInputActive(selection_settings,
                                                mode_coordinator_);
}

void MapPanelInput::reset(Core::IMapInputHandler *input_controller,
                          Core::ISessionUiState *ui_state) {
  if (input_controller) {
    input_controller->resetInputState(ui_state);
  }
  is_panning_ = false;
  alt_scroll_resize_active_ = false;
  selection_gestures_.reset();
  show_context_menu_ = false;
  suppress_right_click_ = false;
  tool_shortcuts_.reset(mode_coordinator_);
}

bool MapPanelInput::handleInput(
    MapViewCamera &camera, Core::IEditorSessionView *session,
    Core::IMapInputHandler *input_controller,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    bool is_focused, int64_t anim_time_ms) {
  syncAltScrollResizeState(ImGui::GetIO());

  // FE-3 Teleport Eyedropper intercept: LMB picks tile, RMB cancels, while
  // camera pan/zoom and floor switching stay responsive.
  if (input_controller && input_controller->isTeleportPicking()) {
    handleTeleportPickMode(camera, input_controller, is_hovered, is_focused);
    return true;
  }

  // Handle paste mode intercept
  if (session && session->isPasting()) {
    handlePasteMode(camera, session, is_hovered);
    handleMousePan(camera, is_hovered, is_focused);
    handleMouseZoom(camera, is_hovered);
    return true;
  }

  // Handle persistent Bucket Fill / Material Swap mode
  if (brush_controller_ && brush_controller_->isBucketMode()) {
    handleBucketMode(camera, session, input_controller, selection_settings,
                     is_hovered, anim_time_ms);
    handleMousePan(camera, is_hovered, is_focused);
    handleMouseZoom(camera, is_hovered);
    handleFloorChange(camera, is_hovered, is_focused);
    return true;
  }

  // Freeze pan, zoom, and floor changes while Alt-held Lasso is active
  if (selection_gestures_.isLassoActive()) {
    handleTileSelection(camera, session, input_controller, selection_settings,
                        is_hovered, is_focused, anim_time_ms);
    return true;
  }

  handleMousePan(camera, is_hovered, is_focused);
  handleMouseZoom(camera, is_hovered);
  handleFloorChange(camera, is_hovered, is_focused);

  if (is_hovered || is_focused || selection_gestures_.isDragSelecting() ||
      selection_gestures_.isSwallowingLeftRelease()) {
    handleTileSelection(camera, session, input_controller, selection_settings,
                        is_hovered, is_focused, anim_time_ms);
  }

  return false;
}

void MapPanelInput::handleTeleportPickMode(
    MapViewCamera &camera, Core::IMapInputHandler *input_controller,
    bool is_hovered, bool is_focused) {
  handleMousePan(camera, is_hovered, is_focused);
  handleMouseZoom(camera, is_hovered);
  handleFloorChange(camera, is_hovered, is_focused);
  if (is_hovered && !suppress_right_click_ &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    input_controller->cancelTeleportPicking();
    return;
  }
  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    const ImGuiIO &io = ImGui::GetIO();
    const Domain::Position tile_pos =
        camera.screenToTile(glm::vec2(io.MousePos.x, io.MousePos.y));
    (void)input_controller->handleTeleportPickClick(tile_pos);
    selection_gestures_.swallowNextLeftRelease();
  }
}

void MapPanelInput::handlePasteMode(MapViewCamera &camera,
                                    Core::ISessionPasteView *paste_view,
                                    bool is_hovered) {
  if (!paste_view) {
    return;
  }
  const ImGuiIO &io = ImGui::GetIO();

  // Cancel paste on right click over canvas via CanvasModeCoordinator
  // (Escape is also owned by CanvasModeCoordinator).
  if (is_hovered && !suppress_right_click_ &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    if (mode_coordinator_) {
      (void)mode_coordinator_->cancelPasteIfActive();
    }
    return;
  }

  // Confirm paste on left click over canvas only
  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    const glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
    const Domain::Position target_pos = camera.screenToTile(mouse_pos);
    const bool replace_mode = paste_view->isPasteReplaceMode() || io.KeyShift;
    paste_view->confirmPaste(target_pos, replace_mode);
  }
}

void MapPanelInput::handleBucketMode(
    MapViewCamera &camera, Core::IEditorSessionView *session,
    Core::IMapInputHandler *input_controller,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    int64_t anim_time_ms) {
  if (!brush_controller_) {
    return;
  }
  const ImGuiIO &io = ImGui::GetIO();
  const glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
  const int mods = readModifierMask(io);

  if (selection_gestures_.consumeSwallowedLeftRelease()) {
    return;
  }

  // Unified canvas right-click dispatch (Magic Wand toggle / Bucket / Context Menu).
  if (is_hovered && !suppress_right_click_ &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    handleRightClickInput(camera, session, input_controller, mouse_pos, mods,
                          anim_time_ms);
    return;
  }

  // Magic Wand override (toggled or held Tab) works seamlessly inside Bucket mode.
  const bool wand_suspended =
      mode_coordinator_ && mode_coordinator_->isMagicWandSuspended();
  if (is_hovered && !io.WantTextInput && !io.AppFocusLost && !wand_suspended &&
      isMagicWandInputActive(selection_settings)) {
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && input_controller &&
        session) {
      selection_gestures_.swallowNextLeftRelease();
      (void)dispatchMagicWandClick(camera, mouse_pos, mods, input_controller,
                                   session, anim_time_ms);
    }
    return;
  }

  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    const Domain::Position target_pos = camera.screenToTile(mouse_pos);
    const uint32_t live_mods =
        brush_controller_->resolveEffectiveBucketModifiers(
            readBrushModifiers(io));
    uint16_t hovered_item_id = 0;
    if (selection_settings && selection_settings->use_pixel_perfect &&
        input_controller && session && camera.getZoom() > 0.0f) {
      const glm::vec2 pixel_offset =
          (mouse_pos - camera.tileToScreen(target_pos)) / camera.getZoom();
      hovered_item_id = input_controller->pickPixelPerfectHoveredItemId(
          target_pos, pixel_offset, session, camera.getZoom(), anim_time_ms);
    }
    const auto fill_result = brush_controller_->confirmBucketAt(
        target_pos, live_mods, {}, hovered_item_id);
    if (fill_result.applied && fill_result.capped) {
      spdlog::warn("[MapPanelInput] {}",
                   fill_result.capWarning.empty()
                       ? std::string_view("Fill stopped at the safety limit.")
                       : std::string_view(fill_result.capWarning));
    }
    selection_gestures_.swallowNextLeftRelease();
  }
}

void MapPanelInput::handleMousePan(MapViewCamera &camera, bool is_hovered,
                                   bool is_focused) {
  const ImGuiIO &io = ImGui::GetIO();

  // Middle mouse button starts pan only when canvas is hovered
  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
    is_panning_ = true;
    pan_start_ = glm::vec2(io.MousePos.x, io.MousePos.y);
  }

  // Continue/end panning even if mouse leaves viewport (fixes stuck pan)
  if (is_panning_) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
      const glm::vec2 current(io.MousePos.x, io.MousePos.y);
      const glm::vec2 delta = (pan_start_ - current) /
                              (Config::Rendering::TILE_SIZE * camera.getZoom());

      const glm::vec2 cam_pos = camera.getCameraPosition();
      camera.setCameraPosition(cam_pos.x + delta.x, cam_pos.y + delta.y);

      pan_start_ = current;
    } else {
      is_panning_ = false;
    }
  }

  // Arrow keys for panning when focused and not typing in text inputs
  if (is_focused && !io.WantTextInput) {
    constexpr float kMoveSpeed = 5.0f;
    const glm::vec2 cam_pos = camera.getCameraPosition();
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
      camera.setCameraPosition(cam_pos.x - kMoveSpeed, cam_pos.y);
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow))
      camera.setCameraPosition(cam_pos.x + kMoveSpeed, cam_pos.y);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
      camera.setCameraPosition(cam_pos.x, cam_pos.y - kMoveSpeed);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
      camera.setCameraPosition(cam_pos.x, cam_pos.y + kMoveSpeed);
  }
}

void MapPanelInput::handleMouseZoom(MapViewCamera &camera, bool is_hovered) {
  if (!is_hovered) {
    return;
  }

  const ImGuiIO &io = ImGui::GetIO();
  const bool is_alt_down = isAltKeyDown(io);
  const bool is_shift_down = io.KeyShift ||
                             ImGui::IsKeyDown(ImGuiKey_LeftShift) ||
                             ImGui::IsKeyDown(ImGuiKey_RightShift);
  const bool is_ctrl_down = isCtrlKeyDown(io);

  if (brush_controller_ && brush_controller_->isPaintMode() &&
      (is_alt_down || is_shift_down) && io.MouseWheel != 0.0f) {
    if (is_alt_down && !is_shift_down && !is_ctrl_down &&
        !brush_controller_->isInStroke()) {
      alt_scroll_resize_active_ = true;
    }
    brush_controller_->stepBrushSize(io.MouseWheel > 0.0f ? -1 : 1);
    return;
  }

  if (io.MouseWheel != 0.0f && !is_ctrl_down) {
    const glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
    camera.adjustZoom(io.MouseWheel, mouse_pos);
  }
}

void MapPanelInput::handleFloorChange(MapViewCamera &camera, bool is_hovered,
                                      bool /*is_focused*/) {
  const ImGuiIO &io = ImGui::GetIO();

  // Ctrl + Scroll for floor change (canvas hovered only).
  // PageUp/PageDown are handled exclusively by HotkeyController (FLOOR_UP/FLOOR_DOWN).
  if (is_hovered && io.MouseWheel != 0.0f && io.KeyCtrl) {
    if (io.MouseWheel > 0.0f) {
      camera.floorDown();
    } else {
      camera.floorUp();
    }
  }
}

void MapPanelInput::handleTileSelection(
    MapViewCamera &camera, Core::IEditorSessionView *session,
    Core::IMapInputHandler *input_controller,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    bool is_focused, int64_t anim_time_ms) {
  const ImGuiIO &io = ImGui::GetIO();
  const glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
  const int mods = readModifierMask(io);
  const bool suppress_alt = shouldSuppressAltModifier(io);
  const int effective_mods = readModifierMask(io, suppress_alt);

  selection_gestures_.setCurrentMousePos(mouse_pos);

  const SelectionGestureContext gesture_ctx{
      .session = session,
      .input_controller = input_controller,
      .brush_controller = brush_controller_,
      .selection_settings = selection_settings,
      .is_hovered = is_hovered,
      .is_focused = is_focused,
      .suppress_right_click = suppress_right_click_,
      .suppress_alt_modifier = suppress_alt,
      .anim_time_ms = anim_time_ms,
  };

  // Active lasso consumes all selection input until Alt release or cancel
  if (selection_gestures_.isLassoActive()) {
    selection_gestures_.handleLassoInput(camera, gesture_ctx, mouse_pos);
    return;
  }

  // Swallow leftover LMB release from Lasso commit/cancel or Magic Wand click
  if (selection_gestures_.consumeSwallowedLeftRelease()) {
    return;
  }

  // Unified canvas right-click dispatch (TownTemple / Magic Wand / Paint / Context Menu).
  if (is_hovered && !suppress_right_click_ &&
      !selection_gestures_.isDragSelecting() &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    handleRightClickInput(camera, session, input_controller, mouse_pos, mods,
                          anim_time_ms);
    return;
  }

  const Domain::Position tile_pos = camera.screenToTile(mouse_pos);

  // Active Magic Wand (toggled or held Tab) owns left-click unless suspended by
  // coordinator override (Paste / TownTemple pick). When selecting items from
  // Paint mode, transition base tool to Select (remembering selectedBrush_ for
  // Space) only if matches were found.
  const bool wand_suspended =
      mode_coordinator_ && mode_coordinator_->isMagicWandSuspended();
  if (is_hovered && !io.WantTextInput && !io.AppFocusLost &&
      !selection_gestures_.isDragSelecting() && !wand_suspended &&
      isMagicWandInputActive(selection_settings) &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    selection_gestures_.swallowNextLeftRelease();
    const size_t selected = dispatchMagicWandClick(
        camera, mouse_pos, mods, input_controller, session, anim_time_ms);
    if (selected > 0 && session && !session->getSelectionService().isEmpty() &&
        mode_coordinator_) {
      mode_coordinator_->onMagicWandSelectionApplied();
    }
    return;
  }

  const bool has_brush = brush_controller_ && brush_controller_->hasBrush();

  // Alt + Left Click starts REDUX-style Alt-held Lasso (Alt = Replace,
  // Alt+Shift = Add; Ctrl+Alt remains Smart Brush Pick; Shift-only starts Box).
  if (is_hovered && !has_brush && !selection_gestures_.isDragSelecting() &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Left) && io.KeyAlt &&
      !io.KeyCtrl) {
    selection_gestures_.beginLasso(camera, mouse_pos);
    return;
  }

  // Handle normal click, double-click, box selection, item drag, brush stroke
  selection_gestures_.handleNormalSelectionInput(
      camera, gesture_ctx, mouse_pos, tile_pos, effective_mods);
}

void MapPanelInput::handleRightClickInput(
    const MapViewCamera &camera, Core::IEditorSessionView *session,
    Core::IMapInputHandler *input_controller,
    const glm::vec2 &mouse_pos, int mods, int64_t anim_time_ms) {
  const Domain::Position pos = camera.screenToTile(mouse_pos);
  const glm::vec2 click_tile_screen = camera.tileToScreen(pos);
  const glm::vec2 pixel_offset =
      (mouse_pos - click_tile_screen) / camera.getZoom();

  if (input_controller && session) {
    input_controller->onRightClick(pos, mods, pixel_offset, session,
                                   camera.getZoom(), anim_time_ms);
    show_context_menu_ = input_controller->shouldShowContextMenu();
    context_menu_pos_ = input_controller->getContextMenuPosition();
    input_controller->clearContextMenuFlag();
  } else {
    show_context_menu_ = true;
    context_menu_pos_ = pos;
  }
}

} // namespace UI
} // namespace MapEditor
