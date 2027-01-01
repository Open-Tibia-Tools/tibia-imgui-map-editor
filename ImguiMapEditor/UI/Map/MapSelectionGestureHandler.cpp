#include "MapSelectionGestureHandler.h"

#include "Brushes/BrushController.h"
#include "Core/IEditorSessionView.h"
#include "Core/IMapInputHandler.h"
#include "Core/KeyCodes.h"
#include "Domain/SelectionSettings.h"
#include "Services/Selection/FloorScopeHelper.h"
#include "Services/Selection/LassoSelectionProcessor.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Core/ImGuiKeyMap.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace UI {

namespace {

int readInputModifierMask(const ImGuiIO &io,
                          bool suppress_alt = false) noexcept {
  constexpr Core::KeyMod kInputMods =
      Core::KeyMod::Control | Core::KeyMod::Shift | Core::KeyMod::Alt;
  Core::KeyMod mods = readImGuiMods(io) & kInputMods;
  if (suppress_alt) {
    mods &= ~Core::KeyMod::Alt;
  }
  return static_cast<int>(Core::toMask(mods));
}

bool isDistinctLassoPoint(const glm::vec2 &a, const glm::vec2 &b) noexcept {
  const float dx = a.x - b.x;
  const float dy = a.y - b.y;
  return (dx * dx + dy * dy) > 0.25f;
}

bool hasLassoArea(const std::vector<glm::vec2> &points) noexcept {
  if (points.size() < 3) {
    return false;
  }
  const int64_t ox = std::llround(points.front().x);
  const int64_t oy = std::llround(points.front().y);
  for (size_t i = 1; i + 1 < points.size(); ++i) {
    const int64_t ax = std::llround(points[i].x) - ox;
    const int64_t ay = std::llround(points[i].y) - oy;
    const int64_t bx = std::llround(points[i + 1].x) - ox;
    const int64_t by = std::llround(points[i + 1].y) - oy;
    if (ax * by - ay * bx != 0) {
      return true;
    }
  }
  return false;
}

} // namespace

void MapSelectionGestureHandler::reset() noexcept {
  clearDragState();
  lasso_mode_ = LassoMode::Inactive;
  lasso_points_.clear();
  lasso_freehand_ = false;
  lasso_left_down_ = false;
  swallow_left_release_ = false;
}

void MapSelectionGestureHandler::clearDragState() noexcept {
  is_drag_selecting_ = false;
  started_with_shift_ = false;
  drag_started_with_brush_ = false;
  box_drag_active_ = false;
  drag_notified_ = false;
  can_initiate_item_drag_ = false;
  handled_click_on_down_ = false;
  mods_at_down_ = 0;
}

bool MapSelectionGestureHandler::consumeSwallowedLeftRelease() noexcept {
  if (!swallow_left_release_) {
    return false;
  }
  if (ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
      ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
    return true;
  }
  swallow_left_release_ = false;
  return false;
}

Services::Selection::SelectionOperationMode
MapSelectionGestureHandler::getActiveBoxMode() const {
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
MapSelectionGestureHandler::getActiveLassoMode() const {
  const ImGuiIO &io = ImGui::GetIO();
  if (io.KeyCtrl) {
    return Services::Selection::SelectionOperationMode::Subtract;
  }
  if (io.KeyShift) {
    return Services::Selection::SelectionOperationMode::Add;
  }
  return Services::Selection::SelectionOperationMode::Replace;
}

bool MapSelectionGestureHandler::shouldShowBoxOverlay() const {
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

bool MapSelectionGestureHandler::shouldShowDragPreview() const noexcept {
  if (!is_drag_selecting_ || started_with_shift_ || !can_initiate_item_drag_ ||
      lasso_mode_ != LassoMode::Inactive) {
    return false;
  }
  return drag_notified_;
}

void MapSelectionGestureHandler::beginLasso(const MapViewCamera &camera,
                                            const glm::vec2 &mouse_pos) {
  lasso_mode_ = LassoMode::Drawing;
  lasso_freehand_ = false;
  lasso_left_down_ = true;
  lasso_points_.clear();
  lasso_points_.push_back(mouse_pos);
  lasso_start_camera_pos_ = camera.getCameraPosition();
  lasso_start_zoom_ = camera.getZoom();
  lasso_start_floor_ = camera.getCurrentFloor();
}

void MapSelectionGestureHandler::cancelLasso(bool swallow_if_down) noexcept {
  if (swallow_if_down && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    swallow_left_release_ = true;
  }
  lasso_mode_ = LassoMode::Inactive;
  lasso_freehand_ = false;
  lasso_left_down_ = false;
  lasso_points_.clear();
}

void MapSelectionGestureHandler::handleLassoInput(
    const MapViewCamera &camera, const SelectionGestureContext &ctx,
    const glm::vec2 &mouse_pos) {
  const ImGuiIO &io = ImGui::GetIO();

  // Cancel on Escape, right click, focus loss, or camera/zoom/floor change.
  const bool view_changed =
      (camera.getCameraPosition() != lasso_start_camera_pos_) ||
      (camera.getZoom() != lasso_start_zoom_) ||
      (camera.getCurrentFloor() != lasso_start_floor_);
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
      (!ctx.suppress_right_click &&
       ImGui::IsMouseClicked(ImGuiMouseButton_Right)) ||
      !ctx.is_focused || io.AppFocusLost || view_changed) {
    cancelLasso(true);
    return;
  }

  // Finalize on Alt key-up (REDUX-WX parity).
  if (!io.KeyAlt) {
    if (lasso_points_.size() < 4096 &&
        (lasso_points_.empty() ||
         isDistinctLassoPoint(lasso_points_.back(), mouse_pos))) {
      lasso_points_.push_back(mouse_pos);
    }
    if (lasso_points_.size() >= 3 && hasLassoArea(lasso_points_)) {
      finalizeLassoSelection(ctx.session, camera, ctx.selection_settings);
    }
    cancelLasso(true);
    return;
  }

  // Additional left click while Alt is held adds a vertex (no double-click finish).
  if (ctx.is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    handleLassoClick(mouse_pos);
  }

  // Freehand drag sampling at REDUX-WX spacing (8 px).
  if (lasso_left_down_ && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    handleLassoDrag(mouse_pos);
  } else if (lasso_left_down_ &&
             (ImGui::IsMouseReleased(ImGuiMouseButton_Left) ||
              !ImGui::IsMouseDown(ImGuiMouseButton_Left))) {
    lasso_left_down_ = false;
    lasso_mode_ = LassoMode::Drawing;
  }
}

void MapSelectionGestureHandler::handleLassoClick(const glm::vec2 &mouse_pos) {
  if (lasso_points_.size() < 4096 &&
      (lasso_points_.empty() ||
       isDistinctLassoPoint(lasso_points_.back(), mouse_pos))) {
    lasso_points_.push_back(mouse_pos);
  }
  lasso_left_down_ = true;
}

void MapSelectionGestureHandler::handleLassoDrag(const glm::vec2 &mouse_pos) {
  if (lasso_points_.empty() || lasso_points_.size() >= 4096) {
    return;
  }
  const float last_dx = mouse_pos.x - lasso_points_.back().x;
  const float last_dy = mouse_pos.y - lasso_points_.back().y;
  if (last_dx * last_dx + last_dy * last_dy >= kLassoSampleSpacingSq) {
    lasso_mode_ = LassoMode::Dragging;
    lasso_freehand_ = true;
    lasso_points_.push_back(mouse_pos);
  }
}

void MapSelectionGestureHandler::handleNormalSelectionInput(
    const MapViewCamera &camera, const SelectionGestureContext &ctx,
    const glm::vec2 &mouse_pos, const Domain::Position &tile_pos, int mods) {
  const ImGuiIO &io = ImGui::GetIO();

  // Escape or Right-Click cancels active transient drag/box/stroke gestures
  // (Shift-drag geometric shapes, SpawnRect, WallPushPull, box selection).
  // TownTemple / Selection / Bucket unwind is owned by HotkeyController::DESELECT.
  const bool cancelViaEsc =
      !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  const bool cancelViaRmb =
      !ctx.suppress_right_click &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right);
  if (is_drag_selecting_ && (cancelViaEsc || cancelViaRmb)) {
    if (drag_notified_ && ctx.input_controller) {
      ctx.input_controller->cancelActiveDrag(ctx.session);
    }
    clearDragState();
    swallow_left_release_ = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    return;
  }

  // Double click opens properties in selection mode only; with an active brush,
  // allow rapid clicks to fall through to normal brush placement.
  const bool has_active_brush =
      ctx.brush_controller && ctx.brush_controller->hasBrush();
  if (ctx.is_hovered && !is_drag_selecting_ && !has_active_brush &&
      ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
    if (ctx.input_controller && ctx.session) {
      const glm::vec2 click_tile_screen = camera.tileToScreen(tile_pos);
      const glm::vec2 click_pixel_offset =
          (mouse_pos - click_tile_screen) / camera.getZoom();
      ctx.input_controller->onDoubleClick(tile_pos, click_pixel_offset,
                                          ctx.session, camera.getZoom(),
                                          ctx.anim_time_ms);
    }
    return;
  }

  // Start tracking on left click
  if (ctx.is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    handleSelectionMouseDown(camera, ctx, mouse_pos, tile_pos, mods);
  }

  // Drag detection and release (processed even when mouse moves outside viewport)
  handleDragState(camera, ctx, mouse_pos);
}

void MapSelectionGestureHandler::handleSelectionMouseDown(
    const MapViewCamera &camera, const SelectionGestureContext &ctx,
    const glm::vec2 &mouse_pos, const Domain::Position &tile_pos, int mods) {
  clearDragState();
  is_drag_selecting_ = true;
  drag_start_screen_ = mouse_pos;
  drag_start_tile_ = tile_pos;
  mods_at_down_ = mods;

  const bool has_brush =
      ctx.brush_controller && ctx.brush_controller->hasBrush();
  drag_started_with_brush_ = has_brush;
  const bool smart_pick_chord =
      Core::hasMod(mods_at_down_, Core::KeyMod::Control) &&
      Core::hasMod(mods_at_down_, Core::KeyMod::Alt);
  started_with_shift_ =
      Core::hasMod(mods_at_down_, Core::KeyMod::Shift) && !has_brush;

  // Ctrl+Drag never initiates item move drag (I-8)
  can_initiate_item_drag_ = !has_brush && !started_with_shift_ &&
                            !Core::hasMod(mods_at_down_, Core::KeyMod::Control);

  if (!ctx.input_controller || !ctx.session) {
    return;
  }

  const glm::vec2 click_tile_screen = camera.tileToScreen(drag_start_tile_);
  const glm::vec2 click_pixel_offset =
      (drag_start_screen_ - click_tile_screen) / camera.getZoom();

  if (smart_pick_chord) {
    ctx.input_controller->onLeftClick(drag_start_tile_, mods_at_down_,
                                      click_pixel_offset, ctx.session,
                                      camera.getZoom(), ctx.anim_time_ms);
    handled_click_on_down_ = true;
    can_initiate_item_drag_ = false;
    return;
  }

  if (has_brush) {
    ctx.input_controller->onLeftDragStart(drag_start_tile_, mods_at_down_,
                                          ctx.session);
    drag_notified_ = true;
    return;
  }
  if (started_with_shift_) {
    return;
  }

  // Ctrl+Click toggles entity once on mouse-down; never drags items (I-1, I-8)
  if (Core::hasMod(mods_at_down_, Core::KeyMod::Control)) {
    ctx.input_controller->onLeftClick(drag_start_tile_, mods_at_down_,
                                      click_pixel_offset, ctx.session,
                                      camera.getZoom(), ctx.anim_time_ms);
    handled_click_on_down_ = true;
    return;
  }

  // Plain click: if target is not already selected, select immediately on down
  // (once!) so user can immediately drag it in one fluid gesture (RME parity).
  const bool is_selected = ctx.input_controller->isSomethingSelectedAt(
      drag_start_tile_, click_pixel_offset, ctx.session, camera.getZoom(),
      ctx.anim_time_ms);
  if (!is_selected) {
    ctx.input_controller->onLeftClick(drag_start_tile_, mods_at_down_,
                                      click_pixel_offset, ctx.session,
                                      camera.getZoom(), ctx.anim_time_ms);
    handled_click_on_down_ = true;
  }
}

void MapSelectionGestureHandler::handleDragState(
    const MapViewCamera &camera, const SelectionGestureContext &ctx,
    const glm::vec2 &mouse_pos) {
  if (!is_drag_selecting_) {
    return;
  }

  const float dx = mouse_pos.x - drag_start_screen_.x;
  const float dy = mouse_pos.y - drag_start_screen_.y;
  const float dist_sq = dx * dx + dy * dy;

  const bool smart_pick_chord =
      Core::hasMod(mods_at_down_, Core::KeyMod::Control) &&
      Core::hasMod(mods_at_down_, Core::KeyMod::Alt);

  if (started_with_shift_) {
    // Latch box drag once 3px Euclidean deadzone is exceeded (no 0.1s delay)
    if (dist_sq >= kBoxDragDeadzoneSq) {
      box_drag_active_ = true;
    }
  } else if (ctx.input_controller && ctx.session && !smart_pick_chord) {
    const Domain::Position current_tile = camera.screenToTile(mouse_pos);
    if (drag_started_with_brush_) {
      const bool moved_enough =
          (dist_sq >= kBoxDragDeadzoneSq) || (current_tile != drag_start_tile_);
      if (!drag_notified_ && moved_enough) {
        ctx.input_controller->onLeftDragStart(drag_start_tile_, mods_at_down_,
                                              ctx.session);
        drag_notified_ = true;
      } else if (drag_notified_) {
        const int live_mods =
            readInputModifierMask(ImGui::GetIO(), ctx.suppress_alt_modifier);
        ctx.input_controller->onMouseMove(current_tile, ctx.session, live_mods);
      }
    } else if (can_initiate_item_drag_ &&
               !ctx.session->getSelectionService().isEmpty()) {
      // Pure 5px Euclidean deadzone for item drag (I-2), latched once started (I-4)
      if (!drag_notified_ && dist_sq >= kItemDragDeadzoneSq) {
        spdlog::debug("[DRAG] Calling onLeftDragStart at ({},{},{})",
                      drag_start_tile_.x, drag_start_tile_.y,
                      drag_start_tile_.z);
        ctx.input_controller->onLeftDragStart(drag_start_tile_, mods_at_down_,
                                              ctx.session);
        drag_notified_ = true;
      } else if (drag_notified_) {
        ctx.input_controller->onMouseMove(current_tile, ctx.session);
      }
    }
  }

  // Finish drag/click on mouse release (always processed even outside viewport)
  if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
    handleDragRelease(camera, ctx, mouse_pos);
  } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    // Defensive recovery if mouse-up was lost during OS focus switch (Alt+Tab)
    if (drag_notified_ && ctx.input_controller) {
      ctx.input_controller->cancelActiveDrag(ctx.session);
    }
    clearDragState();
  }
}

void MapSelectionGestureHandler::handleDragRelease(
    const MapViewCamera &camera, const SelectionGestureContext &ctx,
    const glm::vec2 &mouse_pos) {
  const Domain::Position end_tile = camera.screenToTile(mouse_pos);
  const float dx = mouse_pos.x - drag_start_screen_.x;
  const float dy = mouse_pos.y - drag_start_screen_.y;
  const float dist_sq = dx * dx + dy * dy;

  const bool smart_pick_chord =
      Core::hasMod(mods_at_down_, Core::KeyMod::Control) &&
      Core::hasMod(mods_at_down_, Core::KeyMod::Alt);

  if (started_with_shift_ &&
      (box_drag_active_ || dist_sq >= kBoxDragDeadzoneSq)) {
    const Services::Selection::SelectionOperationMode mode = getActiveBoxMode();
    if (ctx.input_controller && ctx.session) {
      ctx.input_controller->applyBoxSelection(drag_start_tile_, end_tile, mode,
                                              ctx.session);
    } else if (ctx.session && ctx.session->getMap()) {
      const int32_t min_x = std::min(drag_start_tile_.x, end_tile.x);
      const int32_t max_x = std::max(drag_start_tile_.x, end_tile.x);
      const int32_t min_y = std::min(drag_start_tile_.y, end_tile.y);
      const int32_t max_y = std::max(drag_start_tile_.y, end_tile.y);
      Services::Selection::selectBoxRegion(
          ctx.session->getMap(), ctx.session->getSelectionService(), min_x,
          min_y, max_x, max_y, static_cast<int16_t>(camera.getCurrentFloor()),
          ctx.selection_settings, mode, ctx.session->getViewSettings(),
          ctx.session->getClientData());
    }
  } else if (drag_notified_) {
    // Unconditionally finish any started drag/stroke even if cursor returned
    // inside the deadzone radius (fixes I-4 stuck drag_notified_).
    if (ctx.input_controller && ctx.session) {
      spdlog::debug("[DRAG] Calling onLeftDragEnd at ({},{},{})", end_tile.x,
                    end_tile.y, end_tile.z);
      const int live_mods =
          readInputModifierMask(ImGui::GetIO(), ctx.suppress_alt_modifier);
      ctx.input_controller->onLeftDragEnd(end_tile, ctx.session, live_mods);
    }
  } else if (ctx.input_controller && ctx.session && !handled_click_on_down_) {
    if (drag_started_with_brush_ && !smart_pick_chord) {
      // Single-click brush stroke
      ctx.input_controller->onLeftDragStart(drag_start_tile_, mods_at_down_,
                                            ctx.session);
      ctx.input_controller->onLeftDragEnd(drag_start_tile_, ctx.session,
                                          mods_at_down_);
    } else {
      // Single click deferred from mouse-down (already-selected item or Shift+Click)
      const glm::vec2 click_tile_screen = camera.tileToScreen(drag_start_tile_);
      const glm::vec2 click_pixel_offset =
          (drag_start_screen_ - click_tile_screen) / camera.getZoom();
      ctx.input_controller->onLeftClick(drag_start_tile_, mods_at_down_,
                                        click_pixel_offset, ctx.session,
                                        camera.getZoom(), ctx.anim_time_ms);
    }
  }

  clearDragState();
}

void MapSelectionGestureHandler::finalizeLassoSelection(
    Core::IEditorSessionView *session, const MapViewCamera &camera,
    const Domain::SelectionSettings *selection_settings) {
  using Services::Selection::LassoSelectionProcessor;

  LassoSelectionProcessor::SelectionMode mode =
      LassoSelectionProcessor::SelectionMode::Replace;
  switch (getActiveLassoMode()) {
  case Services::Selection::SelectionOperationMode::Add:
    mode = LassoSelectionProcessor::SelectionMode::Add;
    break;
  case Services::Selection::SelectionOperationMode::Subtract:
    mode = LassoSelectionProcessor::SelectionMode::Subtract;
    break;
  case Services::Selection::SelectionOperationMode::Replace:
  default:
    mode = LassoSelectionProcessor::SelectionMode::Replace;
    break;
  }

  if (session) {
    LassoSelectionProcessor::process(session, camera, selection_settings,
                                     lasso_points_, mode);
  }

  lasso_mode_ = LassoMode::Inactive;
  lasso_freehand_ = false;
  lasso_left_down_ = false;
  lasso_points_.clear();
}

} // namespace UI
} // namespace MapEditor
