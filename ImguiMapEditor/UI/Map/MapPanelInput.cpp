#include "MapPanelInput.h"

#include "Brushes/BrushController.h"
#include "Controllers/MapInputController.h"
#include "Core/Config.h"
#include "Core/ICanvasModeService.h"
#include "Core/IEditorSessionView.h"
#include "Core/KeyCodes.h"
#include "Domain/SelectionSettings.h"
#include "Services/Selection/FloorScopeHelper.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Core/ImGuiKeyMap.h"
#include <imgui.h>
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor {
namespace UI {

namespace {

int readModifierMask(const ImGuiIO &io) noexcept {
  constexpr Core::KeyMod kInputMods =
      Core::KeyMod::Control | Core::KeyMod::Shift | Core::KeyMod::Alt;
  return static_cast<int>(Core::toMask(readImGuiMods(io) & kInputMods));
}

size_t dispatchMagicWandClick(const MapViewCamera &camera,
                              const glm::vec2 &mouse_pos, int mods,
                              Controllers::MapInputController *input_controller,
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

uint32_t MapPanelInput::readBrushModifiers(const ImGuiIO &io) noexcept {
  uint32_t mods = 0;
  if (io.KeyCtrl) mods |= Brushes::Modifiers::Ctrl;
  if (io.KeyShift) mods |= Brushes::Modifiers::Shift;
  if (io.KeyAlt) mods |= Brushes::Modifiers::Alt;
  return mods;
}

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

void MapPanelInput::reset(Controllers::MapInputController *input_controller,
                          Core::ISessionUiState *ui_state) {
  if (input_controller) {
    input_controller->resetInputState(ui_state);
  }
  is_panning_ = false;
  clearDragState();
  lasso_mode_ = LassoMode::Inactive;
  lasso_points_.clear();
  lasso_freehand_ = false;
  lasso_left_down_ = false;
  swallow_left_release_ = false;
  show_context_menu_ = false;
  suppress_right_click_ = false;
  bucket_hold_suppressed_until_release_ = false;
  bucket_hold_no_brush_notified_ = false;
  was_bucket_hold_active_ = false;
  if (mode_coordinator_) {
    mode_coordinator_->cancelMagicWandToggle();
    mode_coordinator_->endBucketHold();
  }
}

bool MapPanelInput::handleInput(
    MapViewCamera &camera, Core::IEditorSessionView *session,
    Controllers::MapInputController *input_controller,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    bool is_focused, int64_t anim_time_ms) {
  // FE-3 Teleport Eyedropper intercept: LMB picks tile, RMB cancels, while
  // camera pan/zoom and floor switching stay responsive.
  if (input_controller && input_controller->isTeleportPicking()) {
    handleMousePan(camera, is_hovered, is_focused);
    handleMouseZoom(camera, is_hovered);
    handleFloorChange(camera, is_hovered, is_focused);
    if (is_hovered && !suppress_right_click_ &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      input_controller->cancelTeleportPicking();
      return true;
    }
    if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      const ImGuiIO &io = ImGui::GetIO();
      const Domain::Position tile_pos =
          camera.screenToTile(glm::vec2(io.MousePos.x, io.MousePos.y));
      (void)input_controller->handleTeleportPickClick(tile_pos);
      swallow_left_release_ = true;
      return true;
    }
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
                                    Core::ISessionPasteView *paste_view,
                                    bool is_hovered) {
  if (!paste_view) {
    return;
  }
  ImGuiIO &io = ImGui::GetIO();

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
    glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
    Domain::Position target_pos = camera.screenToTile(mouse_pos);
    bool replace_mode = paste_view->isPasteReplaceMode() || io.KeyShift;
    paste_view->confirmPaste(target_pos, replace_mode);
  }
}

void MapPanelInput::handleBucketMode(
    MapViewCamera &camera, Core::IEditorSessionView *session,
    Controllers::MapInputController *input_controller,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    int64_t anim_time_ms) {
  if (!brush_controller_) {
    return;
  }
  const ImGuiIO &io = ImGui::GetIO();
  const glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
  const int mods = readModifierMask(io);

  if (swallow_left_release_) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
        ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
      return;
    }
    swallow_left_release_ = false;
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
      swallow_left_release_ = true;
      (void)dispatchMagicWandClick(camera, mouse_pos, mods, input_controller,
                                   session, anim_time_ms);
    }
    return;
  }

  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    const Domain::Position target_pos = camera.screenToTile(mouse_pos);
    const uint32_t liveMods =
        brush_controller_->resolveEffectiveBucketModifiers(
            readBrushModifiers(io));
    uint16_t hoveredItemId = 0;
    if (selection_settings && selection_settings->use_pixel_perfect &&
        input_controller && session && camera.getZoom() > 0.0f) {
      const glm::vec2 pixel_offset =
          (mouse_pos - camera.tileToScreen(target_pos)) / camera.getZoom();
      hoveredItemId = input_controller->pickPixelPerfectHoveredItemId(
          target_pos, pixel_offset, session, camera.getZoom(), anim_time_ms);
    }
    const auto fillResult = brush_controller_->confirmBucketAt(
        target_pos, liveMods, {}, hoveredItemId);
    if (fillResult.applied && fillResult.capped) {
      spdlog::warn("[MapPanelInput] {}",
                   fillResult.capWarning.empty()
                       ? std::string_view("Fill stopped at the safety limit.")
                       : std::string_view(fillResult.capWarning));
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

  if (brush_controller_ && brush_controller_->isPaintMode() &&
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
                                      bool /*is_focused*/) {
  ImGuiIO &io = ImGui::GetIO();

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

Services::Selection::SelectionOperationMode
MapPanelInput::getActiveBoxMode() const {
  const ImGuiIO &io = ImGui::GetIO();
  if (io.KeyAlt) {
    return Services::Selection::SelectionOperationMode::Subtract;
  }
  if (io.KeyCtrl) {
    return Services::Selection::SelectionOperationMode::Add;
  }
  return Services::Selection::SelectionOperationMode::Replace;
}

Services::Selection::SelectionOperationMode
MapPanelInput::getActiveLassoMode() const {
  const ImGuiIO &io = ImGui::GetIO();
  if (io.KeyCtrl) {
    return Services::Selection::SelectionOperationMode::Subtract;
  }
  if (io.KeyShift) {
    return Services::Selection::SelectionOperationMode::Add;
  }
  return Services::Selection::SelectionOperationMode::Replace;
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
    MapViewCamera &camera, Core::IEditorSessionView *session,
    Controllers::MapInputController *input_controller,
    const Domain::SelectionSettings *selection_settings, bool is_hovered,
    bool is_focused, int64_t anim_time_ms) {
  ImGuiIO &io = ImGui::GetIO();
  glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);

  const int mods = readModifierMask(io);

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

  // Unified canvas right-click dispatch (TownTemple / Magic Wand / Paint / Context Menu).
  if (is_hovered && !suppress_right_click_ && !is_drag_selecting_ &&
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
      !is_drag_selecting_ && !wand_suspended &&
      isMagicWandInputActive(selection_settings) &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    swallow_left_release_ = true;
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
    const MapViewCamera &camera, Core::IEditorSessionView *session,
    Controllers::MapInputController *input_controller,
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
