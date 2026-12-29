#pragma once

#include "Domain/Search/FindItemFilter.h"
#include "Domain/Search/SearchTypes.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Panels/SearchResultsPanel.h"

namespace MapEditor {

class ClientVersionManager;
struct DialogContainer;

namespace AppLogic {
class EditorSession;
class HotkeyController;
class MapTabManager;
} // namespace AppLogic

namespace Brushes {
class BrushSystem;
} // namespace Brushes

namespace Controllers {
class SearchController;
} // namespace Controllers

namespace Core {
class ICanvasModeService;
class IEditorSessionView;
} // namespace Core

namespace Presentation {
class MenuBar;
class SearchClearConfirmController;
class WorkspaceController;
} // namespace Presentation

namespace Services {
struct AppSettings;
class ClientDataService;
class SettingsRegistry;
} // namespace Services

namespace UI {
class ConfirmationDialog;
class MapPanel;
class PaletteWindowManager;
} // namespace UI

/**
 * Coordinates wiring, lifecycle hooks, dialog/panel action dispatch, palette
 * brush selection, and safe live-entity property lookup for the Search & Find
 * subsystem. Keeps CallbackMediator and Application lean and focused.
 */
class SearchMediator {
public:
  struct Context {
    AppLogic::MapTabManager *tab_manager = nullptr;
    ClientVersionManager *version_manager = nullptr;
    Services::AppSettings *app_settings = nullptr;
    Services::SettingsRegistry *settings_registry = nullptr;
    Brushes::BrushSystem *brush_system = nullptr;
    Core::ICanvasModeService *mode_coordinator = nullptr;
    UI::MapPanel *map_panel = nullptr;
    UI::PaletteWindowManager *palette_window_manager = nullptr;
    DialogContainer *dialogs = nullptr;
    Presentation::MenuBar *menu_bar = nullptr;
    AppLogic::HotkeyController *hotkey = nullptr;
    Presentation::WorkspaceController *workspace_controller = nullptr;
    Controllers::SearchController *search_controller = nullptr;
    UI::Panels::SearchResultsPanel *search_results_panel = nullptr;
    UI::Dialogs::FindItemDialog *find_item_dialog = nullptr;
    UI::ConfirmationDialog *search_clear_confirm = nullptr;
    Presentation::SearchClearConfirmController *search_clear_controller =
        nullptr;
  };

  static void wire(const Context &ctx);

  static void onTabChanged(const Context &ctx,
                           const AppLogic::EditorSession *session);

  static void onSessionBound(const Context &ctx,
                             const Core::IEditorSessionView *session,
                             Services::ClientDataService *client_data);

  static void onClientUnloaded(const Context &ctx);

  static void
  openFindItemDialog(const Context &ctx, Domain::Search::SearchScope scope,
                     Domain::Search::FindItemDefaultAction default_action);

  static void handleFindItemResult(const Context &ctx,
                                   UI::Dialogs::FindItemDialogResult &&result);

  static void handleSearchResultsAction(
      const Context &ctx, const UI::Panels::SearchResultsPanelAction &action);

  static void selectItemInPalette(const Context &ctx,
                                  const Domain::Search::FindItemSelectionKey &key,
                                  bool is_npc = false);
};

} // namespace MapEditor
