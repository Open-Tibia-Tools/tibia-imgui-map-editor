#pragma once

#include "Domain/Position.h"
#include "MapViewCamera.h"
#include "Services/Selection/FloorScopeHelper.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace MapEditor {
namespace Brushes {
class BrushController;
}
namespace Core {
class IEditorSessionView;
class IMapInputHandler;
}
namespace Domain {
struct SelectionSettings;
}

namespace UI {

// Lasso selection mode state machine
enum class LassoMode {
  Inactive, // No lasso active
  Drawing,  // Click-to-add-vertex mode
  Dragging  // Freeform curve drawing
};

struct SelectionGestureContext {
  Core::IEditorSessionView *session = nullptr;
  Core::IMapInputHandler *input_controller = nullptr;
  const Brushes::BrushController *brush_controller = nullptr;
  const Domain::SelectionSettings *selection_settings = nullptr;
  bool is_hovered = false;
  bool is_focused = false;
  bool suppress_right_click = false;
  bool suppress_alt_modifier = false;
  int64_t anim_time_ms = 0;
};

/**
 * Owns transient canvas pointer selection gestures: click/double-click,
 * Shift-drag box selection, item move drag, brush stroke tracking, and
 * Alt-held polygon/freehand lasso selection.
 */
class MapSelectionGestureHandler {
public:
  MapSelectionGestureHandler() = default;

  void reset() noexcept;
  void clearDragState() noexcept;

  [[nodiscard]] bool hasActiveGesture() const noexcept {
    return is_drag_selecting_ || lasso_mode_ != LassoMode::Inactive ||
           swallow_left_release_;
  }

  void swallowNextLeftRelease() noexcept { swallow_left_release_ = true; }
  [[nodiscard]] bool isSwallowingLeftRelease() const noexcept {
    return swallow_left_release_;
  }
  [[nodiscard]] bool consumeSwallowedLeftRelease() noexcept;

  void setCurrentMousePos(const glm::vec2 &mouse_pos) noexcept {
    current_mouse_pos_ = mouse_pos;
  }

  void beginLasso(const MapViewCamera &camera, const glm::vec2 &mouse_pos);
  void handleLassoInput(const MapViewCamera &camera,
                        const SelectionGestureContext &ctx,
                        const glm::vec2 &mouse_pos);
  void handleNormalSelectionInput(const MapViewCamera &camera,
                                  const SelectionGestureContext &ctx,
                                  const glm::vec2 &mouse_pos,
                                  const Domain::Position &tile_pos, int mods);

  // Drag / box selection state accessors
  [[nodiscard]] bool isDragSelecting() const noexcept {
    return is_drag_selecting_;
  }
  [[nodiscard]] bool dragStartedWithBrush() const noexcept {
    return drag_started_with_brush_;
  }
  [[nodiscard]] bool shouldShowBoxOverlay() const;
  [[nodiscard]] bool shouldShowDragPreview() const noexcept;
  [[nodiscard]] Services::Selection::SelectionOperationMode
  getActiveBoxMode() const;
  [[nodiscard]] Services::Selection::SelectionOperationMode
  getActiveLassoMode() const;
  [[nodiscard]] glm::vec2 getDragStartScreen() const noexcept {
    return drag_start_screen_;
  }
  [[nodiscard]] Domain::Position getDragStartTile() const noexcept {
    return drag_start_tile_;
  }

  // Lasso selection state accessors
  [[nodiscard]] bool isLassoActive() const noexcept {
    return lasso_mode_ != LassoMode::Inactive;
  }
  [[nodiscard]] bool isLassoFreehand() const noexcept {
    return lasso_freehand_;
  }
  [[nodiscard]] bool shouldShowLassoOverlay() const noexcept {
    return lasso_mode_ != LassoMode::Inactive && !lasso_points_.empty();
  }
  [[nodiscard]] const std::vector<glm::vec2> &getLassoPoints() const noexcept {
    return lasso_points_;
  }
  [[nodiscard]] glm::vec2 getCurrentMousePos() const noexcept {
    return current_mouse_pos_;
  }

private:
  // Euclidean pixel deadzones (no artificial time delay)
  static constexpr float kItemDragDeadzonePx = 5.0f;
  static constexpr float kItemDragDeadzoneSq =
      kItemDragDeadzonePx * kItemDragDeadzonePx;
  static constexpr float kBoxDragDeadzonePx = 3.0f;
  static constexpr float kBoxDragDeadzoneSq =
      kBoxDragDeadzonePx * kBoxDragDeadzonePx;
  static constexpr float kLassoSampleSpacingPx = 8.0f;
  static constexpr float kLassoSampleSpacingSq =
      kLassoSampleSpacingPx * kLassoSampleSpacingPx;

  void handleLassoClick(const glm::vec2 &mouse_pos);
  void handleLassoDrag(const glm::vec2 &mouse_pos);
  void cancelLasso(bool swallow_if_down = true) noexcept;
  void finalizeLassoSelection(
      Core::IEditorSessionView *session, const MapViewCamera &camera,
      const Domain::SelectionSettings *selection_settings);

  void handleSelectionMouseDown(const MapViewCamera &camera,
                                const SelectionGestureContext &ctx,
                                const glm::vec2 &mouse_pos,
                                const Domain::Position &tile_pos, int mods);
  void handleDragState(const MapViewCamera &camera,
                       const SelectionGestureContext &ctx,
                       const glm::vec2 &mouse_pos);
  void handleDragRelease(const MapViewCamera &camera,
                         const SelectionGestureContext &ctx,
                         const glm::vec2 &mouse_pos);

  // Drag / box selection state
  bool is_drag_selecting_ = false;
  bool started_with_shift_ = false;
  bool drag_started_with_brush_ = false;
  bool box_drag_active_ = false;
  bool drag_notified_ = false;
  bool can_initiate_item_drag_ = false;
  bool handled_click_on_down_ = false;
  glm::vec2 drag_start_screen_{0, 0};
  Domain::Position drag_start_tile_;
  int mods_at_down_ = 0;

  // Lasso selection state (REDUX-WX Alt-held gesture)
  LassoMode lasso_mode_ = LassoMode::Inactive;
  std::vector<glm::vec2> lasso_points_;
  bool lasso_freehand_ = false;
  bool lasso_left_down_ = false;
  bool swallow_left_release_ = false;
  glm::vec2 lasso_start_camera_pos_{0.0f, 0.0f};
  float lasso_start_zoom_ = 1.0f;
  int lasso_start_floor_ = 7;
  glm::vec2 current_mouse_pos_{0, 0};
};

} // namespace UI
} // namespace MapEditor
