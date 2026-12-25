#pragma once
#include "Domain/Position.h"
#include "MapViewCamera.h"
#include "Services/Selection/FloorScopeHelper.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

struct ImGuiIO; // Forward declaration

namespace MapEditor {
namespace Controllers {
class MapInputController;
} // namespace Controllers
namespace Brushes {
class BrushController;
}
namespace Core {
class ICanvasModeService;
class IEditorSessionView;
class INotificationSink;
class ISessionPasteView;
class ISessionUiState;
} // namespace Core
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

/**
 * Handles all user input for the map panel.
 * Delegates actions to EditorSession and MapInputController.
 *
 * Single responsibility: input processing and delegation.
 */
class MapPanelInput {
public:
  MapPanelInput() = default;

  /**
   * Process all input for current frame.
   * @return true if input was handled and should block further processing
   */
  bool handleInput(MapViewCamera &camera, Core::IEditorSessionView *session,
                   Controllers::MapInputController *input_controller,
                   const Domain::SelectionSettings *selection_settings,
                   bool is_hovered, bool is_focused, int64_t anim_time_ms = 0);

  /**
   * Synchronize Tab (Magic Wand) and Ctrl+D (Bucket) shortcut state every frame
   * according to SelectionSettings::tool_shortcuts_press_to_hold.
   */
  void syncToolShortcuts(const Core::ISessionPasteView *paste_view,
                         const Domain::SelectionSettings *selection_settings,
                         bool is_hovered, bool is_focused, bool any_popup_open);

  [[nodiscard]] bool isMagicWandInputActive(
      const Domain::SelectionSettings *selection_settings) const noexcept;

  /**
   * Reset all transient drag, box, lasso, pan, and context-menu state.
   * Also cancels any active drag/stroke on input_controller.
   */
  void reset(Controllers::MapInputController *input_controller = nullptr,
             Core::ISessionUiState *ui_state = nullptr);

  /**
   * Returns true while a mouse capture gesture (pan, drag, box, lasso) is active
   * and must continue receiving updates/releases even when mouse leaves canvas.
   */
  [[nodiscard]] bool hasActiveInteraction() const noexcept {
    return is_panning_ || is_drag_selecting_ ||
           lasso_mode_ != LassoMode::Inactive || swallow_left_release_;
  }
  [[nodiscard]] bool isPanning() const noexcept { return is_panning_; }

  // Drag selection state accessors
  bool isDragSelecting() const { return is_drag_selecting_; }
  [[nodiscard]] bool dragStartedWithBrush() const noexcept {
    return drag_started_with_brush_;
  }
  bool shouldShowBoxOverlay() const;
  bool shouldShowDragPreview() const;
  [[nodiscard]] Services::Selection::SelectionOperationMode
  getActiveBoxMode() const;
  [[nodiscard]] Services::Selection::SelectionOperationMode
  getActiveLassoMode() const;
  glm::vec2 getDragStartScreen() const { return drag_start_screen_; }
  Domain::Position getDragStartTile() const { return drag_start_tile_; }

  // Lasso selection state accessors
  bool isLassoActive() const { return lasso_mode_ != LassoMode::Inactive; }
  [[nodiscard]] bool isLassoFreehand() const noexcept {
    return lasso_freehand_;
  }
  bool shouldShowLassoOverlay() const;
  const std::vector<glm::vec2> &getLassoPoints() const { return lasso_points_; }
  glm::vec2 getCurrentMousePos() const { return current_mouse_pos_; }

  // Context menu state
  bool shouldShowContextMenu() const { return show_context_menu_; }
  void clearContextMenuFlag() { show_context_menu_ = false; }
  void setSuppressRightClick(bool suppress) noexcept {
    suppress_right_click_ = suppress;
    if (suppress) {
      show_context_menu_ = false;
    }
  }
  Domain::Position getContextMenuPosition() const { return context_menu_pos_; }

  void setBrushController(Brushes::BrushController *brush_controller) {
    brush_controller_ = brush_controller;
  }
  void setModeCoordinator(Core::ICanvasModeService *mode_coordinator) {
    mode_coordinator_ = mode_coordinator;
  }
  void setNotificationSink(Core::INotificationSink *sink) {
    notification_sink_ = sink;
  }

  [[nodiscard]] static uint32_t readBrushModifiers(const ImGuiIO &io) noexcept;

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

  void handlePasteMode(MapViewCamera &camera,
                       Core::ISessionPasteView *paste_view, bool is_hovered);
  void handleBucketMode(MapViewCamera &camera, Core::IEditorSessionView *session,
                        Controllers::MapInputController *input_controller,
                        const Domain::SelectionSettings *selection_settings,
                        bool is_hovered, int64_t anim_time_ms);

  void handleMousePan(MapViewCamera &camera, bool is_hovered, bool is_focused);
  void handleMouseZoom(MapViewCamera &camera, bool is_hovered);
  void handleFloorChange(MapViewCamera &camera, bool is_hovered,
                         bool is_focused);
  void handleTileSelection(MapViewCamera &camera,
                           Core::IEditorSessionView *session,
                           Controllers::MapInputController *input_controller,
                           const Domain::SelectionSettings *selection_settings,
                           bool is_hovered, bool is_focused,
                           int64_t anim_time_ms);

  void handleRightClickInput(const MapViewCamera &camera,
                             Core::IEditorSessionView *session,
                             Controllers::MapInputController *input_controller,
                             const glm::vec2 &mouse_pos, int mods,
                             int64_t anim_time_ms);

  void handleLassoInput(const MapViewCamera &camera,
                        Core::IEditorSessionView *session,
                        const Domain::SelectionSettings *selection_settings,
                        const glm::vec2 &mouse_pos, bool is_hovered,
                        bool is_focused);

  void handleLassoClick(const glm::vec2 &mouse_pos);
  void handleLassoDrag(const glm::vec2 &mouse_pos);
  void cancelLasso(bool swallow_if_down = true) noexcept;

  void handleNormalSelectionInput(
      const MapViewCamera &camera, Core::IEditorSessionView *session,
      Controllers::MapInputController *input_controller,
      const Domain::SelectionSettings *selection_settings, bool is_hovered,
      bool is_focused, const glm::vec2 &mouse_pos,
      const Domain::Position &tile_pos, int mods, int64_t anim_time_ms);

  void handleSelectionMouseDown(
      const MapViewCamera &camera, Core::IEditorSessionView *session,
      Controllers::MapInputController *input_controller,
      const glm::vec2 &mouse_pos, const Domain::Position &tile_pos, int mods,
      const ImGuiIO &io, int64_t anim_time_ms);

  void handleDragState(const MapViewCamera &camera,
                       Core::IEditorSessionView *session,
                       Controllers::MapInputController *input_controller,
                       const Domain::SelectionSettings *selection_settings,
                       const glm::vec2 &mouse_pos, int64_t anim_time_ms);

  void handleDragRelease(const MapViewCamera &camera,
                         Core::IEditorSessionView *session,
                         Controllers::MapInputController *input_controller,
                         const Domain::SelectionSettings *selection_settings,
                         const glm::vec2 &mouse_pos, int64_t anim_time_ms);

  void clearDragState() noexcept;

  void finalizeLassoSelection(
      Core::IEditorSessionView *session, const MapViewCamera &camera,
      const Domain::SelectionSettings *selection_settings);

  // Panning state
  bool is_panning_ = false;
  glm::vec2 pan_start_{0, 0};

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
  glm::vec2 lasso_drag_start_{0, 0};
  glm::vec2 lasso_start_camera_pos_{0.0f, 0.0f};
  float lasso_start_zoom_ = 1.0f;
  int lasso_start_floor_ = 7;
  glm::vec2 current_mouse_pos_{0, 0};

  // Context menu state
  bool show_context_menu_ = false;
  bool suppress_right_click_ = false;
  Domain::Position context_menu_pos_;

  // Brush size modifier & mode coordination (non-owning)
  Brushes::BrushController *brush_controller_ = nullptr;
  Core::ICanvasModeService *mode_coordinator_ = nullptr;
  Core::INotificationSink *notification_sink_ = nullptr;
  bool bucket_hold_suppressed_until_release_ = false;
  bool bucket_hold_no_brush_notified_ = false;
  bool was_bucket_hold_active_ = false;
};

} // namespace UI
} // namespace MapEditor
