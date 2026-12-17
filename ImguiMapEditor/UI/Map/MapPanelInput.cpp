#include "MapPanelInput.h"
#include "Application/EditorSession.h"
#include "Application/Selection/FloorScopeHelper.h"
#include "Application/Selection/LassoSelectionProcessor.hpp"
#include "Controllers/MapInputController.h"
#include "Core/Config.h"
#include "Domain/SelectionSettings.h"
#include "Brushes/BrushController.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace UI {

bool MapPanelInput::handleInput(
    MapViewCamera &camera, AppLogic::EditorSession *session,
    AppLogic::MapInputController *input_controller,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    bool is_focused) {
  // Handle paste mode intercept
  if (session && session->isPasting()) {
    handlePasteMode(camera, session);
    handleMousePan(camera, is_focused);
    handleMouseZoom(camera);
    return true;
  }

  handleMousePan(camera, is_focused);
  handleMouseZoom(camera);
  handleFloorChange(camera, is_focused);

  if (is_hovered) {
    handleTileSelection(camera, session, input_controller, selection_settings,
                        is_hovered, is_focused);
  }

  return false;
}

void MapPanelInput::handlePasteMode(MapViewCamera &camera,
                                    AppLogic::EditorSession *session) {
  ImGuiIO &io = ImGui::GetIO();

  // Confirm paste on left click
  // Replace mode is set by Ctrl+Shift+V OR holding Shift during click
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
    Domain::Position target_pos = camera.screenToTile(mouse_pos);
    bool replace_mode = session->isPasteReplaceMode() || io.KeyShift;
    session->confirmPaste(target_pos, replace_mode);
    return;
  }

  // Cancel paste on Escape or right click
  if (ImGui::IsKeyPressed(ImGuiKey_Escape) ||
      ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    session->cancelPaste();
  }
}

void MapPanelInput::handleMousePan(MapViewCamera &camera, bool is_focused) {
  ImGuiIO &io = ImGui::GetIO();

  // Middle mouse button for panning
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
    is_panning_ = true;
    pan_start_ = glm::vec2(io.MousePos.x, io.MousePos.y);
  }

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

  // Arrow keys for panning
  if (is_focused) {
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

void MapPanelInput::handleMouseZoom(MapViewCamera &camera) {
  ImGuiIO &io = ImGui::GetIO();

  const bool isAltDown = io.KeyAlt || ImGui::IsKeyDown(ImGuiKey_LeftAlt) || ImGui::IsKeyDown(ImGuiKey_RightAlt);
  const bool isShiftDown = io.KeyShift || ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift);

  if (brush_controller_ && brush_controller_->hasBrush() && (isAltDown || isShiftDown) &&
      io.MouseWheel != 0.0f) {
    brush_controller_->adjustBrushSize(io.MouseWheel > 0.0f ? -1 : 1);
    return;
  }

  if (io.MouseWheel != 0 && !io.KeyCtrl) {
    glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
    camera.adjustZoom(io.MouseWheel, mouse_pos);
  }
}

void MapPanelInput::handleFloorChange(MapViewCamera &camera, bool is_focused) {
  ImGuiIO &io = ImGui::GetIO();

  // Ctrl + Scroll for floor change (inverted: scroll down = floor up, scroll up
  // = floor down)
  if (io.MouseWheel != 0 && io.KeyCtrl) {
    if (io.MouseWheel > 0) {
      camera.floorDown();
    } else {
      camera.floorUp();
    }
  }

  // Page Up/Down for floor change
  if (is_focused) {
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp))
      camera.floorUp();
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown))
      camera.floorDown();
  }
}

bool MapPanelInput::shouldShowBoxOverlay() const {
  if (!is_drag_selecting_ || !started_with_shift_)
    return false;

  // Get current mouse position
  ImGuiIO &io = ImGui::GetIO();
  float dx = io.MousePos.x - drag_start_screen_.x;
  float dy = io.MousePos.y - drag_start_screen_.y;
  float dist_sq = dx * dx + dy * dy;

  // STRICT: Requires BOTH time AND distance
  double elapsed = ImGui::GetTime() - drag_start_time_;
  bool time_met = elapsed > Config::Input::DRAG_DELAY_SECONDS;
  bool distance_met = dist_sq > Config::Input::DRAG_THRESHOLD_SQ;

  return time_met && distance_met;
}

bool MapPanelInput::shouldShowDragPreview() const {
  // Only for non-box-selection drags (item dragging)
  // Exclude lasso mode (any state) from drag preview
  if (!is_drag_selecting_ || started_with_shift_ ||
      lasso_mode_ != LassoMode::Inactive)
    return false;

  // Get current mouse position
  ImGuiIO &io = ImGui::GetIO();
  float dx = io.MousePos.x - drag_start_screen_.x;
  float dy = io.MousePos.y - drag_start_screen_.y;
  float dist_sq = dx * dx + dy * dy;

  // STRICT: Requires BOTH time AND distance
  double elapsed = ImGui::GetTime() - drag_start_time_;
  bool time_met = elapsed > Config::Input::DRAG_DELAY_SECONDS;
  bool distance_met = dist_sq > Config::Input::DRAG_THRESHOLD_SQ;

  return time_met && distance_met;
}

bool MapPanelInput::shouldShowLassoOverlay() const {
  // Show overlay whenever lasso is active (Drawing or Dragging mode)
  if (lasso_mode_ == LassoMode::Inactive)
    return false;

  // Need at least 1 point to show preview line
  return !lasso_points_.empty();
}

void MapPanelInput::handleTileSelection(
    MapViewCamera &camera, AppLogic::EditorSession *session,
    AppLogic::MapInputController *input_controller,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    bool is_focused) {
  ImGuiIO &io = ImGui::GetIO();
  glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);

  int mods = 0;
  if (io.KeyCtrl)
    mods |= GLFW_MOD_CONTROL;
  if (io.KeyShift)
    mods |= GLFW_MOD_SHIFT;
  if (io.KeyAlt)
    mods |= GLFW_MOD_ALT;

  // Right-click for context menu
  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    handleRightClickInput(camera, session, input_controller, mouse_pos, mods);
    return;
  }

  // Update current mouse position for preview line rendering
  current_mouse_pos_ = mouse_pos;

  // Check Lasso Inputs
  if (lasso_mode_ != LassoMode::Inactive) {
    handleLassoInput(camera, session, selection_settings, mouse_pos,
                     is_hovered);
    return; // Lasso mode consumes all input
  }

  // Handle Lasso Start with Alt Key
  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    if (io.KeyAlt && !io.KeyCtrl &&
        !(brush_controller_ && brush_controller_->hasBrush())) {
      lasso_mode_ = LassoMode::Drawing;
      lasso_points_.clear();
      lasso_points_.push_back(mouse_pos);
      lasso_drag_start_ = mouse_pos;
      last_lasso_click_time_ = ImGui::GetTime();
      lasso_is_ctrl_held_ = io.KeyCtrl;   // For additive mode
      lasso_is_shift_held_ = io.KeyShift; // For deselect mode (Ctrl+Alt+Shift)
      return;
    }
  }

  // Handle Normal Selection Input
  Domain::Position tile_pos = camera.screenToTile(mouse_pos);
  handleNormalSelectionInput(camera, session, input_controller,
                             selection_settings, is_hovered, is_focused,
                             mouse_pos, tile_pos, mods);
}

void MapPanelInput::handleRightClickInput(
    const MapViewCamera &camera, AppLogic::EditorSession *session,
    AppLogic::MapInputController *input_controller,
    const glm::vec2 &mouse_pos, int mods) {
  Domain::Position pos = camera.screenToTile(mouse_pos);
  const glm::vec2 click_tile_screen = camera.tileToScreen(pos);
  const glm::vec2 pixel_offset =
      (mouse_pos - click_tile_screen) / camera.getZoom();

  if (input_controller && session) {
    input_controller->onRightClick(pos, mods, pixel_offset, session);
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
