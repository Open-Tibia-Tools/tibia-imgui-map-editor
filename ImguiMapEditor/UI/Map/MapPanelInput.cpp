#define GLFW_INCLUDE_NONE
#include "MapPanelInput.h"
#include "Application/EditorSession.h"
#include "Application/Selection/FloorScopeHelper.h"
#include "Application/Selection/LassoSelectionProcessor.h"
#include "Brushes/BrushController.h"
#include "Controllers/MapInputController.h"
#include "Core/Config.h"
#include "Domain/SelectionSettings.h"
#include "Presentation/NotificationHelper.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace UI {

void MapPanelInput::clearDragState() noexcept {
  is_drag_selecting_ = false;
  started_with_shift_ = false;
  drag_started_with_brush_ = false;
  box_drag_active_ = false;
  drag_notified_ = false;
  can_initiate_item_drag_ = false;
  handled_click_on_down_ = false;
  mods_at_down_ = 0;
}

void MapPanelInput::reset(AppLogic::MapInputController *input_controller,
                          AppLogic::EditorSession *session) {
  if (input_controller) {
    input_controller->resetInputState(session);
  }
  is_panning_ = false;
  clearDragState();
  lasso_mode_ = LassoMode::Inactive;
  lasso_points_.clear();
  lasso_freehand_ = false;
  lasso_left_down_ = false;
  swallow_left_release_ = false;
  show_context_menu_ = false;
}

bool MapPanelInput::handleInput(
    MapViewCamera &camera, AppLogic::EditorSession *session,
    AppLogic::MapInputController *input_controller,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    bool is_focused, int64_t anim_time_ms) {
  // Handle paste mode intercept
  if (session && session->isPasting()) {
    handlePasteMode(camera, session, is_hovered);
    handleMousePan(camera, is_hovered, is_focused);
    handleMouseZoom(camera, is_hovered);
    return true;
  }

  // Handle Ctrl+D wall material swap preview intercept
  if (brush_controller_ && brush_controller_->isWallSwapPreviewActive()) {
    handleWallSwapMode(camera, is_hovered);
    handleMousePan(camera, is_hovered, is_focused);
    handleMouseZoom(camera, is_hovered);
    handleFloorChange(camera, is_hovered, is_focused);
    return true;
  }

  // Freeze pan, zoom, and floor changes while Alt-held Lasso is active
  if (lasso_mode_ != LassoMode::Inactive) {
    handleTileSelection(camera, session, input_controller, selection_settings,
                        is_hovered, is_focused, anim_time_ms);
    return true;
  }

  handleMousePan(camera, is_hovered, is_focused);
  handleMouseZoom(camera, is_hovered);
  handleFloorChange(camera, is_hovered, is_focused);

  if (is_hovered || is_focused || is_drag_selecting_ ||
      swallow_left_release_) {
    handleTileSelection(camera, session, input_controller, selection_settings,
                        is_hovered, is_focused, anim_time_ms);
  }

  return false;
}

void MapPanelInput::handlePasteMode(MapViewCamera &camera,
                                    AppLogic::EditorSession *session,
                                    bool is_hovered) {
  if (!session) {
    return;
  }
  ImGuiIO &io = ImGui::GetIO();

  // Cancel paste on Escape (when not typing in a text input) or right click on canvas
  if ((ImGui::IsKeyPressed(ImGuiKey_Escape) && !io.WantTextInput) ||
      (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
    session->cancelPaste();
    return;
  }

  // Confirm paste on left click over canvas only
  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
    Domain::Position target_pos = camera.screenToTile(mouse_pos);
    bool replace_mode = session->isPasteReplaceMode() || io.KeyShift;
    session->confirmPaste(target_pos, replace_mode);
  }
}

void MapPanelInput::handleWallSwapMode(const MapViewCamera &camera,
                                       bool is_hovered) {
  if (!brush_controller_) {
    return;
  }
  const ImGuiIO &io = ImGui::GetIO();
  if ((ImGui::IsKeyPressed(ImGuiKey_Escape) && !io.WantTextInput) ||
      (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
    brush_controller_->cancelWallSwapPreview();
    return;
  }
  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    const glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
    const Domain::Position target_pos = camera.screenToTile(mouse_pos);
    bool capped = false;
    if (brush_controller_->confirmWallSwapPreview(target_pos, &capped) && capped) {
      Presentation::showWarning("Wall swap stopped at the safety limit (4,096 tiles / 256-tile radius).");
    }
    swallow_left_release_ = true;
  }
}

void MapPanelInput::handleMousePan(MapViewCamera &camera, bool is_hovered,
                                   bool is_focused) {
  ImGuiIO &io = ImGui::GetIO();

  // Middle mouse button starts pan only when canvas is hovered
  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
    is_panning_ = true;
    pan_start_ = glm::vec2(io.MousePos.x, io.MousePos.y);
  }

  // Continue/end panning even if mouse leaves viewport (fixes stuck pan)
  if (is_panning_) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
      glm::vec2 current(io.MousePos.x, io.MousePos.y);
      glm::vec2 delta = (pan_start_ - current) /
                        (Config::Rendering::TILE_SIZE * camera.getZoom());

      glm::vec2 cam_pos = camera.getCameraPosition();
      camera.setCameraPosition(cam_pos.x + delta.x, cam_pos.y + delta.y);

      pan_start_ = current;
    } else {
      is_panning_ = false;
    }
  }

  // Arrow keys for panning when focused and not typing in text inputs
  if (is_focused && !io.WantTextInput) {
    float move_speed = 5.0f;
    glm::vec2 cam_pos = camera.getCameraPosition();
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
      camera.setCameraPosition(cam_pos.x - move_speed, cam_pos.y);
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow))
      camera.setCameraPosition(cam_pos.x + move_speed, cam_pos.y);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
      camera.setCameraPosition(cam_pos.x, cam_pos.y - move_speed);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
      camera.setCameraPosition(cam_pos.x, cam_pos.y + move_speed);
  }
}

void MapPanelInput::handleMouseZoom(MapViewCamera &camera, bool is_hovered) {
  if (!is_hovered) {
    return;
  }

  ImGuiIO &io = ImGui::GetIO();
  const bool isAltDown = io.KeyAlt || ImGui::IsKeyDown(ImGuiKey_LeftAlt) ||
                         ImGui::IsKeyDown(ImGuiKey_RightAlt);
  const bool isShiftDown = io.KeyShift ||
                           ImGui::IsKeyDown(ImGuiKey_LeftShift) ||
                           ImGui::IsKeyDown(ImGuiKey_RightShift);

  if (brush_controller_ && brush_controller_->hasBrush() &&
      (isAltDown || isShiftDown) && io.MouseWheel != 0.0f) {
    brush_controller_->stepBrushSize(io.MouseWheel > 0.0f ? -1 : 1);
    return;
  }

  if (io.MouseWheel != 0.0f && !io.KeyCtrl) {
    glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
    camera.adjustZoom(io.MouseWheel, mouse_pos);
  }
}

void MapPanelInput::handleFloorChange(MapViewCamera &camera, bool is_hovered,
                                      bool is_focused) {
  ImGuiIO &io = ImGui::GetIO();

  // Ctrl + Scroll for floor change (canvas hovered only)
  if (is_hovered && io.MouseWheel != 0.0f && io.KeyCtrl) {
    if (io.MouseWheel > 0.0f) {
      camera.floorDown();
    } else {
      camera.floorUp();
    }
  }

  // Page Up/Down for floor change
  if (is_focused && !io.WantTextInput) {
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp))
      camera.floorUp();
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown))
      camera.floorDown();
  }
}

AppLogic::SelectionOperationMode MapPanelInput::getActiveBoxMode() const {
  const ImGuiIO &io = ImGui::GetIO();
  if (io.KeyAlt) {
    return AppLogic::SelectionOperationMode::Subtract;
  }
  if (io.KeyCtrl) {
    return AppLogic::SelectionOperationMode::Add;
  }
  return AppLogic::SelectionOperationMode::Replace;
}

AppLogic::SelectionOperationMode MapPanelInput::getActiveLassoMode() const {
  const ImGuiIO &io = ImGui::GetIO();
  if (io.KeyCtrl) {
    return AppLogic::SelectionOperationMode::Subtract;
  }
  if (io.KeyShift) {
    return AppLogic::SelectionOperationMode::Add;
  }
  return AppLogic::SelectionOperationMode::Replace;
}

bool MapPanelInput::shouldShowBoxOverlay() const {
  if (!is_drag_selecting_ || !started_with_shift_) {
    return false;
  }
  if (box_drag_active_) {
    return true;
  }
  const ImGuiIO &io = ImGui::GetIO();
  const float dx = io.MousePos.x - drag_start_screen_.x;
  const float dy = io.MousePos.y - drag_start_screen_.y;
  return (dx * dx + dy * dy) >= kBoxDragDeadzoneSq;
}

bool MapPanelInput::shouldShowDragPreview() const {
  if (!is_drag_selecting_ || started_with_shift_ || !can_initiate_item_drag_ ||
      lasso_mode_ != LassoMode::Inactive) {
    return false;
  }
  return drag_notified_;
}

bool MapPanelInput::shouldShowLassoOverlay() const {
  return lasso_mode_ != LassoMode::Inactive && !lasso_points_.empty();
}

void MapPanelInput::handleTileSelection(
    MapViewCamera &camera, AppLogic::EditorSession *session,
    AppLogic::MapInputController *input_controller,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    bool is_focused, int64_t anim_time_ms) {
  ImGuiIO &io = ImGui::GetIO();
  glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);

  int mods = 0;
  if (io.KeyCtrl)
    mods |= GLFW_MOD_CONTROL;
  if (io.KeyShift)
    mods |= GLFW_MOD_SHIFT;
  if (io.KeyAlt)
    mods |= GLFW_MOD_ALT;

  current_mouse_pos_ = mouse_pos;

  // Active lasso consumes all selection input until Alt release or cancel
  if (lasso_mode_ != LassoMode::Inactive) {
    handleLassoInput(camera, session, selection_settings, mouse_pos, is_hovered,
                     is_focused);
    return;
  }

  // Swallow leftover LMB release from Lasso commit/cancel or Magic Wand click
  if (swallow_left_release_) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
        ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
      return;
    }
    swallow_left_release_ = false;
  }

  // Right-click for context menu (only when idle & hovered)
  if (is_hovered && !is_drag_selecting_ &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    handleRightClickInput(camera, session, input_controller, mouse_pos, mods,
                          anim_time_ms);
    return;
  }

  const Domain::Position tile_pos = camera.screenToTile(mouse_pos);

  // Held Tab owns left-click in every mode (REDUX-WX parity): clears any active
  // brush, swallows release, and runs Magic Wand selection.
  if (is_hovered && !io.WantTextInput && !io.AppFocusLost &&
      !is_drag_selecting_ && ImGui::IsKeyDown(ImGuiKey_Tab) &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    if (brush_controller_ && brush_controller_->hasBrush()) {
      brush_controller_->clearBrush();
    }
    swallow_left_release_ = true;
    if (input_controller && session) {
      const glm::vec2 tile_screen = camera.tileToScreen(tile_pos);
      const glm::vec2 pixel_offset =
          (mouse_pos - tile_screen) / camera.getZoom();
      input_controller->onMagicWandClick(camera, tile_pos, pixel_offset, mods,
                                         session, anim_time_ms);
    }
    return;
  }

  const bool has_brush =
      (brush_controller_ && brush_controller_->hasBrush()) ||
      (input_controller && input_controller->hasBrush());

  // Alt + Left Click starts REDUX-style Alt-held Lasso (Alt = Replace,
  // Alt+Shift = Add; Ctrl+Alt remains Smart Brush Pick; Shift-only starts Box).
  if (is_hovered && !has_brush && !is_drag_selecting_ &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Left) && io.KeyAlt &&
      !io.KeyCtrl) {
    lasso_mode_ = LassoMode::Drawing;
    lasso_freehand_ = false;
    lasso_left_down_ = true;
    lasso_points_.clear();
    lasso_points_.push_back(mouse_pos);
    lasso_drag_start_ = mouse_pos;
    lasso_start_camera_pos_ = camera.getCameraPosition();
    lasso_start_zoom_ = camera.getZoom();
    lasso_start_floor_ = camera.getCurrentFloor();
    return;
  }

  // Handle normal click, double-click, box selection, item drag, brush stroke
  handleNormalSelectionInput(camera, session, input_controller,
                             selection_settings, is_hovered, is_focused,
                             mouse_pos, tile_pos, mods, anim_time_ms);
}

void MapPanelInput::handleRightClickInput(
    const MapViewCamera &camera, AppLogic::EditorSession *session,
    AppLogic::MapInputController *input_controller,
    const glm::vec2 &mouse_pos, int mods, int64_t anim_time_ms) {
  Domain::Position pos = camera.screenToTile(mouse_pos);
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
