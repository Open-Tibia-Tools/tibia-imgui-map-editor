#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include "MenuBar.h"
#include "Presentation/StatusBar.h"
#include "Rendering/Map/MapRenderer.h"
#include "Services/ViewSettings.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Map/MapContextMenu.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/IngameBoxWindow.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace MapEditor::Rendering {
class MapRenderer;
struct AnimationTicks;
class RenderingManager;
} // namespace MapEditor::Rendering

namespace MapEditor {
namespace Core {
class IEditorSessionView;
class ISessionTabProvider;
} // namespace Core
namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes
namespace Domain {
struct SelectionSettings;
} // namespace Domain
namespace Services {
class ClipboardService;
class TechnicalItemRegistry;
namespace UserFeedback {
class FeedbackService;
}
} // namespace Services
namespace Presentation {

/**
 * Main window UI orchestrator - Editor mode only.
 *
 * StartupDialog handles Startup state directly.
 * MainWindow is focused solely on the map editing interface and returns any
 * typed UI::MapContextAction triggered during the frame.
 */
class MainWindow {
public:
  MainWindow(Services::ViewSettings &view_settings, UI::MapPanel &map_panel,
             UI::IngameBoxWindow &ingame_box_window, MenuBar &menu_bar,
             Core::ISessionTabProvider *tab_manager = nullptr);

  ~MainWindow() = default;

  MainWindow(const MainWindow &) = delete;
  MainWindow &operator=(const MainWindow &) = delete;

  /**
   * Render the editor UI. Called only when in Editor state.
   * Returns any typed MapContextAction emitted by MapContextMenu this frame.
   */
  [[nodiscard]] UI::MapContextAction
  renderEditor(Domain::ChunkedMap *current_map,
               Rendering::RenderingManager *rendering_manager,
               const Rendering::AnimationTicks *anim_ticks = nullptr,
               std::string_view status_baseline = "Ready");

  void setClipboardService(const Services::ClipboardService *clipboard) {
    clipboard_ = clipboard;
  }

  void setBrushController(const Brushes::BrushController *brush_controller) {
    brush_controller_ = brush_controller;
  }

  void setSelectionSettings(const Domain::SelectionSettings *selection_settings) {
    selection_settings_ = selection_settings;
  }

  void setCloseTabCallback(std::function<void(int)> callback) {
    on_close_requested_ = std::move(callback);
  }

  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items) {
    context_menu_.setTechnicalItemRegistry(tech_items);
  }

  void setBrushRegistry(const Brushes::BrushRegistry *brush_registry) {
    context_menu_.setBrushRegistry(brush_registry);
  }

  void setFeedbackService(
      const Services::UserFeedback::FeedbackService *service) noexcept {
    feedback_service_ = service;
  }

  void setOpenFeedbackLogCallback(std::function<void()> callback) {
    on_open_feedback_log_ = std::move(callback);
  }

  void setTabMutationsFrozen(bool frozen) noexcept {
    tab_mutations_frozen_ = frozen;
  }

  void requestFocusActiveTab() noexcept { focus_active_tab_requested_ = true; }

  [[nodiscard]] std::optional<int> consumePendingActiveTab() noexcept {
    return std::exchange(pending_active_tab_index_, std::nullopt);
  }

  void setInputBlocked(bool blocked) noexcept { input_blocked_ = blocked; }

  void setLockedSessionId(std::optional<uint64_t> session_id) noexcept {
    locked_session_id_ = session_id;
  }

  void setVisualIndexingStatus(bool active, float progress) noexcept {
    visual_indexing_active_ = active;
    visual_indexing_progress_ = progress;
  }

private:
  void renderLightingToolbar();
  bool renderMapTab(int tab_index, Core::IEditorSessionView &session,
                    Rendering::RenderingManager *rendering_manager,
                    Rendering::MapRenderer *map_renderer,
                    const Rendering::AnimationTicks *anim_ticks,
                    uint32_t map_dock_id, bool select_active_this_frame,
                    UI::MapContextAction &out_context_action);
  void renderIngamePreview(Domain::ChunkedMap *current_map,
                           Rendering::MapRenderer *map_renderer,
                           const Rendering::AnimationTicks *anim_ticks);

  std::function<void(int)> on_close_requested_;
  std::function<void()> on_open_feedback_log_;

  Services::ViewSettings &view_settings_;
  UI::MapPanel &map_panel_;
  UI::IngameBoxWindow &ingame_box_window_;
  MenuBar &menu_bar_;
  Core::ISessionTabProvider *tab_manager_ = nullptr;
  const Services::ClipboardService *clipboard_ = nullptr;
  const Brushes::BrushController *brush_controller_ = nullptr;
  const Domain::SelectionSettings *selection_settings_ = nullptr;
  const Services::UserFeedback::FeedbackService *feedback_service_ = nullptr;
  bool tab_mutations_frozen_ = false;
  bool focus_active_tab_requested_ = false;
  bool input_blocked_ = false;
  bool visual_indexing_active_ = false;
  float visual_indexing_progress_ = 0.0f;
  std::optional<int> pending_active_tab_index_;
  std::optional<uint64_t> last_rendered_active_session_id_;
  std::optional<uint64_t> user_focused_session_id_;
  std::optional<uint64_t> locked_session_id_;

  UI::MapContextMenu context_menu_;
  StatusBar status_bar_;
};

} // namespace Presentation
} // namespace MapEditor
