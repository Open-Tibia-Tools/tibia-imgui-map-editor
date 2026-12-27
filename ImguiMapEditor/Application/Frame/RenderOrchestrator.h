#pragma once
#include "Domain/ClientVersionTypes.h"
#include "Domain/MapFormatProfile.h"
#include "Presentation/BackgroundRenderer.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Panels/SearchResultsPanel.h"
#include <cstdint>
#include <functional>
#include <memory>

// Forward declarations
namespace MapEditor {

namespace Platform {
class ImGuiBackend;
class GlfwWindow;
} // namespace Platform

namespace Domain {
class ChunkedMap;
class ClientVersion;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class ClipboardService;
class ConfigService;
class SettingsRegistry;
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
} // namespace Services

namespace Core {
class ICanvasModeService;
} // namespace Core

namespace Controllers {
class SearchController;
} // namespace Controllers

namespace AppLogic {
class MapTabManager;
class EditorSession;
class StartupController;
class MapOperationHandler;
} // namespace AppLogic

namespace Rendering {
struct AnimationTicks;
class MapRenderer;
class RenderingManager;
} // namespace Rendering

namespace UI {
class MapPanel;
class MinimapWindow;
class BrowseTileWindow;
class StartupDialog;
class PaletteWindowManager;
struct RecentFileEntry;

namespace Ribbon {
class RibbonController;
class FilePanel;
} // namespace Ribbon
} // namespace UI

namespace Presentation {
class MainWindow;
}

namespace Brushes {
class BrushController;
class BrushSystem;
} // namespace Brushes

namespace UI {
namespace Panels {
class BrushSettingsPanel;
} // namespace Panels
} // namespace UI

class AppStateManager;
class ClientVersionManager;
struct DialogContainer;

/**
 * Orchestrates the render loop, delegating UI rendering to components.
 * Extracted from Application to reduce coupling and improve testability.
 */
class RenderOrchestrator {
public:
  /**
   * Context containing all dependencies needed for rendering.
   * Non-owning pointers to Application's owned resources.
   */
  struct Context {
    // Platform
    Platform::ImGuiBackend *imgui_backend = nullptr;
    Platform::GlfwWindow *window = nullptr;

    // State
    AppStateManager *state_manager = nullptr;
    AppLogic::MapTabManager *tab_manager = nullptr;
    ClientVersionManager *version_manager = nullptr;

    // Services
    Services::AppSettings *app_settings = nullptr;
    Services::ClipboardService *clipboard = nullptr;
    Services::ConfigService *config = nullptr;
    Services::SettingsRegistry *settings_registry = nullptr;
    Services::ViewSettings *view_settings = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    Core::ICanvasModeService *mode_coordinator = nullptr;

    // Rendering
    Rendering::RenderingManager *rendering_manager = nullptr;

    // UI Components
    UI::MapPanel *map_panel = nullptr;
    UI::MinimapWindow *minimap = nullptr;
    UI::BrowseTileWindow *browse_tile = nullptr;
    UI::Ribbon::RibbonController *ribbon = nullptr;
    UI::Ribbon::FilePanel *file_panel = nullptr;
    Presentation::MainWindow *main_window = nullptr;
    UI::PaletteWindowManager *palette_window_manager = nullptr;
    UI::StartupDialog *startup_dialog = nullptr;
    AppLogic::StartupController *startup_controller = nullptr;

    // Dialogs
    DialogContainer *dialogs = nullptr;

    // Brush system (for preview rendering and map-wide borderize/randomize)
    Brushes::BrushSystem *brush_system = nullptr;
    Brushes::BrushController *brush_controller = nullptr;
    UI::Panels::BrushSettingsPanel *brush_settings_panel = nullptr;

    // Search components (Editor-only render gate)
    Controllers::SearchController *search_controller = nullptr;
    UI::Panels::SearchResultsPanel *search_results_panel = nullptr;
    std::function<void(UI::Dialogs::FindItemDialogResult &&)>
        on_find_item_result;
    std::function<void(const UI::Panels::SearchResultsPanelAction &)>
        on_search_results_action;

    // Replace Tool hooks (Editor-only render gate + modal pass)
    std::function<void(AppLogic::EditorSession *,
                       Services::ClientDataService *)>
        on_sync_replace_preview;
    std::function<void(AppLogic::EditorSession *, Services::ClientDataService *,
                       Services::SpriteManager *)>
        on_render_replace_window;
    std::function<void(AppLogic::EditorSession *, Services::ClientDataService *,
                       Services::SpriteManager *)>
        on_render_replace_modals;
    std::function<void()> on_replace_selected_tiles;

    // Map operations (for compatibility popup)
    AppLogic::MapOperationHandler *map_operations = nullptr;

    // Callbacks for actions that require Application state
    std::function<void()> on_perform_version_switch;
    std::function<void()> on_open_client_config;
    std::function<void(int)> on_request_close_tab;
    std::function<int()> get_active_tab_index;

    // Pending state (passed by reference from Application)
    bool *pending_close_all = nullptr;
  };

  /**
   * Execute one render frame.
   */
  void render(Context &ctx);

private:
  void beginFrame(Context &ctx);
  void syncActiveParityStatusPill(Context &ctx,
                                  AppLogic::EditorSession *session);
  void renderEditorState(Context &ctx, AppLogic::EditorSession *session,
                         int64_t ui_elapsed_ms,
                         const Rendering::AnimationTicks *anim_ticks);
  void renderDialogs(Context &ctx,
                     const Rendering::AnimationTicks *anim_ticks);
  void renderNotifications();
  void endFrame(Context &ctx);

  struct ParityStatusCache {
    uint64_t session_id = 0;
    uint64_t map_instance_id = 0;
    uint32_t map_revision = 0;
    uint64_t mutation_epoch = 0;
    uint64_t catalog_epoch = 0;
    Domain::MapFormatProfile format_profile{};
    uint32_t items_major = 0;
    uint32_t items_minor = 0;
    bool has_client_version = false;
    uint32_t client_version_index = 0;
    uint32_t client_version_number = 0;
    Domain::ItemDataSource client_data_source = Domain::ItemDataSource::OTB;
    uint32_t client_otb_major = 0;
    uint32_t client_otb_minor = 0;
    size_t last_error_count = 0;
    size_t last_warning_count = 0;
    bool valid = false;
  };

  ParityStatusCache parity_status_cache_{};

  // Startup background image renderer
  Presentation::BackgroundRenderer background_renderer_;
};

} // namespace MapEditor
