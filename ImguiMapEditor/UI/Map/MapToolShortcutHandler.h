#pragma once

namespace MapEditor {
namespace Brushes {
class BrushController;
}
namespace Core {
class ICanvasModeService;
class ISessionPasteView;
} // namespace Core
namespace Domain {
struct SelectionSettings;
}

namespace UI {

struct ToolShortcutSyncContext {
  const Core::ISessionPasteView *paste_view = nullptr;
  const Domain::SelectionSettings *selection_settings = nullptr;
  Brushes::BrushController *brush_controller = nullptr;
  Core::ICanvasModeService *mode_coordinator = nullptr;
  bool is_hovered = false;
  bool is_focused = false;
  bool any_popup_open = false;
  bool is_panning = false;
  bool is_drag_selecting = false;
  bool is_lasso_active = false;
};

/**
 * Synchronizes canvas tool shortcuts (Tab Magic Wand toggle/hold and
 * Ctrl+D spring-loaded Bucket Fill hold) according to SelectionSettings.
 */
class MapToolShortcutHandler {
public:
  MapToolShortcutHandler() = default;

  void sync(const ToolShortcutSyncContext &ctx);

  [[nodiscard]] bool isMagicWandInputActive(
      const Domain::SelectionSettings *selection_settings,
      const Core::ICanvasModeService *mode_coordinator) const noexcept;

  void reset(Core::ICanvasModeService *mode_coordinator);

private:
  void clearHoldTracking() noexcept;
  void syncToggleMode(const ToolShortcutSyncContext &ctx);
  void syncPressToHoldMode(const ToolShortcutSyncContext &ctx);

  bool bucket_hold_suppressed_until_release_ = false;
  bool bucket_hold_no_brush_notified_ = false;
  bool was_bucket_hold_active_ = false;
};

} // namespace UI
} // namespace MapEditor
