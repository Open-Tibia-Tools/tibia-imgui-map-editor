#pragma once

#include "Domain/Position.h"
#include "MapSelectionGestureHandler.h"
#include "MapToolShortcutHandler.h"
#include "MapViewCamera.h"
#include "Services/Selection/FloorScopeHelper.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

struct ImGuiIO; // Forward declaration

namespace MapEditor {
namespace Brushes {
class BrushController;
}
namespace Core {
class ICanvasModeService;
class IEditorSessionView;
class IMapInputHandler;
class ISessionPasteView;
class ISessionUiState;
} // namespace Core
namespace Domain {
struct SelectionSettings;
}

namespace UI {

struct ToolShortcutFrameState {
  bool is_hovered = false;
  bool is_focused = false;
  bool any_popup_open = false;
};

/**
 * Handles top-level user input routing for the map panel (camera navigation,
 * mode intercepts, context-menu trigger) and delegates selection gestures and
 * tool shortcuts to dedicated collaborators.
 */
class MapPanelInput {
public:
  MapPanelInput() = default;

  /**
   * Process all input for current frame.
   * @return true if input was handled and should block further processing
   */
  bool handleInput(MapViewCamera &camera, Core::IEditorSessionView *session,
                   Core::IMapInputHandler *input_controller,
                   const Domain::SelectionSettings *selection_settings,
                   bool is_hovered, bool is_focused, int64_t anim_time_ms = 0);

  /**
   * Synchronize Tab (Magic Wand) and Ctrl+D (Bucket) shortcut state every frame
   * according to SelectionSettings::tool_shortcuts_press_to_hold.
   */
  void syncToolShortcuts(const Core::ISessionPasteView *paste_view,
                         const Domain::SelectionSettings *selection_settings,
                         const ToolShortcutFrameState &frame_state);

  [[nodiscard]] bool isMagicWandInputActive(
      const Domain::SelectionSettings *selection_settings) const noexcept;

  /**
   * Reset all transient drag, box, lasso, pan, and context-menu state.
   * Also cancels any active drag/stroke on input_controller.
   */
  void reset(Core::IMapInputHandler *input_controller = nullptr,
             Core::ISessionUiState *ui_state = nullptr);

  /**
   * Returns true while a mouse capture gesture (pan, drag, box, lasso) is active
   * and must continue receiving updates/releases even when mouse leaves canvas.
   */
  [[nodiscard]] bool hasActiveInteraction() const noexcept {
    return is_panning_ || selection_gestures_.hasActiveGesture();
  }
  [[nodiscard]] bool isPanning() const noexcept { return is_panning_; }

  // Drag selection state accessors
  bool isDragSelecting() const { return selection_gestures_.isDragSelecting(); }
  [[nodiscard]] bool dragStartedWithBrush() const noexcept {
    return selection_gestures_.dragStartedWithBrush();
  }
  bool shouldShowBoxOverlay() const {
    return selection_gestures_.shouldShowBoxOverlay();
  }
  bool shouldShowDragPreview() const {
    return selection_gestures_.shouldShowDragPreview();
  }
  [[nodiscard]] Services::Selection::SelectionOperationMode
  getActiveBoxMode() const {
    return selection_gestures_.getActiveBoxMode();
  }
  [[nodiscard]] Services::Selection::SelectionOperationMode
  getActiveLassoMode() const {
    return selection_gestures_.getActiveLassoMode();
  }
  glm::vec2 getDragStartScreen() const {
    return selection_gestures_.getDragStartScreen();
  }
  Domain::Position getDragStartTile() const {
    return selection_gestures_.getDragStartTile();
  }

  // Lasso selection state accessors
  bool isLassoActive() const { return selection_gestures_.isLassoActive(); }
  [[nodiscard]] bool isLassoFreehand() const noexcept {
    return selection_gestures_.isLassoFreehand();
  }
  bool shouldShowLassoOverlay() const {
    return selection_gestures_.shouldShowLassoOverlay();
  }
  const std::vector<glm::vec2> &getLassoPoints() const {
    return selection_gestures_.getLassoPoints();
  }
  glm::vec2 getCurrentMousePos() const {
    return selection_gestures_.getCurrentMousePos();
  }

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

  void syncAltScrollResizeState(const ImGuiIO &io) noexcept;

  [[nodiscard]] static uint32_t readBrushModifiers(const ImGuiIO &io) noexcept;
  [[nodiscard]] uint32_t
  readEffectiveBrushModifiers(const ImGuiIO &io) const noexcept;
  [[nodiscard]] int
  readEffectiveInputModifierMask(const ImGuiIO &io) const noexcept;

private:
  [[nodiscard]] bool
  shouldSuppressAltModifier(const ImGuiIO &io) const noexcept;
  void handleTeleportPickMode(MapViewCamera &camera,
                              Core::IMapInputHandler *input_controller,
                              bool is_hovered, bool is_focused);
  void handlePasteMode(MapViewCamera &camera,
                       Core::ISessionPasteView *paste_view, bool is_hovered);
  void handleBucketMode(MapViewCamera &camera, Core::IEditorSessionView *session,
                        Core::IMapInputHandler *input_controller,
                        const Domain::SelectionSettings *selection_settings,
                        bool is_hovered, int64_t anim_time_ms);

  void handleMousePan(MapViewCamera &camera, bool is_hovered, bool is_focused);
  void handleMouseZoom(MapViewCamera &camera, bool is_hovered);
  void handleFloorChange(MapViewCamera &camera, bool is_hovered,
                         bool is_focused);
  void handleTileSelection(MapViewCamera &camera,
                           Core::IEditorSessionView *session,
                           Core::IMapInputHandler *input_controller,
                           const Domain::SelectionSettings *selection_settings,
                           bool is_hovered, bool is_focused,
                           int64_t anim_time_ms);

  void handleRightClickInput(const MapViewCamera &camera,
                             Core::IEditorSessionView *session,
                             Core::IMapInputHandler *input_controller,
                             const glm::vec2 &mouse_pos, int mods,
                             int64_t anim_time_ms);

  // Panning state
  bool is_panning_ = false;
  glm::vec2 pan_start_{0, 0};

  // Suppresses brush Alt-click semantics while resizing via Alt+Scroll until
  // Alt is released or paint mode exits.
  bool alt_scroll_resize_active_ = false;

  // Context menu state
  bool show_context_menu_ = false;
  bool suppress_right_click_ = false;
  Domain::Position context_menu_pos_;

  // Dedicated input collaborators
  MapSelectionGestureHandler selection_gestures_;
  MapToolShortcutHandler tool_shortcuts_;

  // Brush size modifier & mode coordination (non-owning)
  Brushes::BrushController *brush_controller_ = nullptr;
  Core::ICanvasModeService *mode_coordinator_ = nullptr;
};

} // namespace UI
} // namespace MapEditor
