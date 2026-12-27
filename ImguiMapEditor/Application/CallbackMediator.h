#pragma once

#include <filesystem>
#include <functional>
#include <memory>

// Required for template implementation in wireCloseMapLogic
#include "Application/MapOperationHandler.h"
#include "Application/AppStateManager.h"
#include "UI/Dialogs/UnsavedChangesModal.h"

// Forward declarations for pointers and references only
namespace MapEditor {
class AppStateManager;
class ClientVersionManager;
struct DialogContainer;
class ReplaceMediator;

namespace Platform {
class GlfwWindow;
class PlatformCallbackRouter;
} // namespace Platform

namespace AppLogic {
class MapTabManager;
class MapOperationHandler;
class HotkeyController;
class EditorSession;
} // namespace AppLogic

namespace Controllers {
class MapInputController;
class SearchController;
} // namespace Controllers

namespace Core {
class ICanvasModeService;
} // namespace Core

namespace Brushes {
class BrushController;
class BrushSystem;
}

namespace Services {
struct AppSettings;
class ClipboardService;
class ConfigService;
class ClientVersionRegistry;
class RecentLocationsService;
class ClientDataService;
class SettingsRegistry;
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
} // namespace Services

namespace Rendering {
class RenderingManager;
}

namespace Domain {
struct Position;
class ChunkedMap;
struct SelectionSettings;
} // namespace Domain

namespace UI {
class MapPanel;
class MinimapWindow;
class IngameBoxWindow;
class BrowseTileWindow;
class PaletteWindowManager;
class UnsavedChangesModal;
class ExportMinimapDialog;
class ImportMapDialog;
class ImportMonstersDialog;
class PreferencesDialog;
class MapPropertiesDialog;
class SetOutfitDialog;
class ConfirmationDialog;
class SpawnValidatorDialog;
class BulkSpawnValueDialog;

namespace Dialogs {
class FindItemDialog;
} // namespace Dialogs

namespace Panels {
class SearchResultsPanel;
} // namespace Panels

namespace Ribbon {
class FilePanel;
}
} // namespace UI

namespace Presentation {
class MainWindow;
class MenuBar;
class BulkSpawnDialogController;
class MapPropertiesController;
class SearchClearConfirmController;
class WorkspaceController;
} // namespace Presentation
} // namespace MapEditor

namespace MapEditor {

/**
 * Mediator that wires all inter-component callbacks.
 * Extracts the wireCallbacks() logic from Application.
 */
class CallbackMediator {
public:
  /**
   * Context containing all component references needed for callback wiring.
   * Uses raw pointers for non-owning references.
   */
  struct Context {
    // Platform
    Platform::GlfwWindow *window = nullptr;
    Platform::PlatformCallbackRouter *callback_router = nullptr;

    // Core managers
    AppStateManager *state_manager = nullptr;
    ClientVersionManager *version_manager = nullptr;
    AppLogic::MapTabManager *tab_manager = nullptr;

    // Services
    Services::AppSettings *app_settings = nullptr;
    Services::ClipboardService *clipboard = nullptr;
    Services::ConfigService *config = nullptr;
    Services::SettingsRegistry *settings_registry = nullptr;
    Services::ClientVersionRegistry *versions = nullptr;
    Services::RecentLocationsService *recent = nullptr;
    Services::ViewSettings *view_settings = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    Domain::SelectionSettings *selection_settings = nullptr;
    Brushes::BrushSystem *brush_system = nullptr;

    // Rendering
    Rendering::RenderingManager *rendering_manager = nullptr;

    // UI Components
    UI::MapPanel *map_panel = nullptr;
    UI::MinimapWindow *minimap = nullptr;
    UI::IngameBoxWindow *ingame_box = nullptr;
    UI::BrowseTileWindow *browse_tile = nullptr;
    UI::PaletteWindowManager *palette_window_manager = nullptr;
    Presentation::MainWindow *main_window = nullptr;
    Presentation::MenuBar *menu_bar = nullptr;
    UI::Ribbon::FilePanel *file_panel = nullptr;

    // Controllers
    AppLogic::HotkeyController *hotkey = nullptr;
    Controllers::MapInputController *input_controller = nullptr;
    Controllers::SearchController *search_controller = nullptr;
    AppLogic::MapOperationHandler *map_operations = nullptr;
    Brushes::BrushController *brush_controller = nullptr;
    Core::ICanvasModeService *mode_coordinator = nullptr;
    Presentation::WorkspaceController *workspace_controller = nullptr;

    // Search UI
    UI::Panels::SearchResultsPanel *search_results_panel = nullptr;
    UI::Dialogs::FindItemDialog *find_item_dialog = nullptr;
    UI::ConfirmationDialog *search_clear_confirm = nullptr;
    Presentation::SearchClearConfirmController *search_clear_controller =
        nullptr;

    // Replace Tool mediator
    ReplaceMediator *replace_mediator = nullptr;

    // Dialogs
    DialogContainer *dialogs = nullptr;
    UI::UnsavedChangesModal *unsaved_modal = nullptr;
    UI::ExportMinimapDialog *export_minimap = nullptr;
    UI::ImportMapDialog *import_map = nullptr;
    UI::ImportMonstersDialog *import_monsters = nullptr;
    UI::PreferencesDialog *preferences = nullptr;
    UI::MapPropertiesDialog *map_properties = nullptr;
    Presentation::MapPropertiesController *map_properties_controller = nullptr;
    UI::SetOutfitDialog *set_outfit = nullptr;
    UI::ConfirmationDialog *cleanup_confirm = nullptr;
    UI::SpawnValidatorDialog *spawn_validator = nullptr;
    UI::BulkSpawnValueDialog *bulk_spawn_dialog = nullptr;
    Presentation::BulkSpawnDialogController *bulk_spawn_controller = nullptr;

    // Callbacks back to Application (simple types only)
    std::function<void()> quit_callback;
    std::function<void()> change_version_callback;
    std::function<void()> open_client_config_callback;
    std::function<void(int)> request_close_tab;
    std::function<void()> trigger_invalid_items_cleanup;
    std::function<void()> trigger_house_items_cleanup;
    std::function<void()> trigger_invalid_zones_cleanup;
    std::function<void()> trigger_invalid_houses_cleanup;
    std::function<void()> trigger_borderize_map;
    std::function<void()> trigger_randomize_map;

    // MapOperationHandler callbacks (captures complex types via std::function)
    // NOTE: MapRenderer not included - caller uses
    // RenderingManager::createRenderer()
    std::function<void(std::unique_ptr<Domain::ChunkedMap>,
                       std::unique_ptr<Services::ClientDataService>,
                       std::unique_ptr<Services::SpriteManager>,
                       const Domain::Position &)>
        on_map_loaded;

    std::function<void(int, const std::string &)> on_notification;
  };

  /**
   * Wire all callbacks between components.
   */
  void wireAll(Context &ctx);
  static void closePropertiesDialogs(const Context &ctx);

private:
  void wirePlatformCallbacks(Context &ctx);
  void wireTabCallbacks(Context &ctx);
  void wireMapOperationCallbacks(Context &ctx);
  void wireMenuCallbacks(Context &ctx);
  void wireSecondaryClientCallbacks(Context &ctx);
  void wireRibbonCallbacks(Context &ctx);
  void wireCleanupCallbacks(Context &ctx);
  void wireInputCallbacks(Context &ctx);
  void wireMinimapCallbacks(Context &ctx);

  /**
   * Helper to wire close map logic (handles unsaved changes checks).
   * @param ctx Context containing required managers
   * @param set_callback_fn Function to set the callback on the target component (e.g. MenuBar::setCloseMapCallback)
   */
  template<typename F>
  void wireCloseMapLogic(Context &ctx, F set_callback_fn) {
      set_callback_fn([ctx]() {
          auto *session = ctx.tab_manager->getActiveSession();
          int index = ctx.tab_manager->getActiveTabIndex();

          auto perform_close = [ctx, index]() {
              if (index >= 0) {
                  CallbackMediator::closePropertiesDialogs(ctx);
                  if (ctx.request_close_tab) {
                      ctx.request_close_tab(index);
                  }
              }
          };

          if (session && session->isModified()) {
              ctx.unsaved_modal->setSaveCallback(
                  [ctx, perform_close]() {
                      ctx.map_operations->handleSaveMap();
                      auto *cur = ctx.tab_manager
                                      ? ctx.tab_manager->getActiveSession()
                                      : nullptr;
                      if (!cur || !cur->isModified()) {
                          perform_close();
                      }
                  });
              ctx.unsaved_modal->setDiscardCallback(perform_close);
              ctx.unsaved_modal->show(session->getDisplayName());
          } else {
              perform_close();
          }
      });
  }
};

} // namespace MapEditor
