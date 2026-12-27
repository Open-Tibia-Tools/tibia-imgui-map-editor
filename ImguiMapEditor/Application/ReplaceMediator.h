#pragma once

#include "Application/ReplaceModalCoordinator.h"
#include "Controllers/ReplaceController.h"
#include "Services/Selection/ISelectionObserver.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"

#include <cstdint>
#include <vector>

namespace MapEditor {

class ClientVersionManager;

namespace AppLogic {
class EditorSession;
class HotkeyController;
class MapTabManager;
} // namespace AppLogic

namespace Brushes {
class BrushSystem;
} // namespace Brushes

namespace Presentation {
class MainWindow;
class MenuBar;
class WorkspaceController;
} // namespace Presentation

namespace Services {
struct AppSettings;
class ClientDataService;
class SettingsRegistry;
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
} // namespace Services

namespace UI {
class ConfirmationDialog;
class MapPanel;
class UnsavedChangesModal;
namespace Dialogs {
class OklabTuningDialog;
class ReplaceDialog;
class RuleChanceDialog;
class RuleNameDialog;
} // namespace Dialogs
namespace Ribbon {
class EditPanel;
} // namespace Ribbon
} // namespace UI

/**
 * Coordinates wiring, lifecycle boundaries, dialog action dispatch,
 * selection observation, focus-gated canvas hotkey blocking, and live
 * preview overlay syncing for the Advanced Replace Tool subsystem.
 * Modal workflows delegate to ReplaceModalCoordinator.
 */
class ReplaceMediator {
public:
  struct Context {
    AppLogic::MapTabManager *tab_manager = nullptr;
    ClientVersionManager *version_manager = nullptr;
    Services::AppSettings *app_settings = nullptr;
    Services::SettingsRegistry *settings_registry = nullptr;
    Services::ViewSettings *view_settings = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    Brushes::BrushSystem *brush_system = nullptr;
    UI::MapPanel *map_panel = nullptr;
    Presentation::MainWindow *main_window = nullptr;
    Presentation::MenuBar *menu_bar = nullptr;
    UI::Ribbon::EditPanel *edit_panel = nullptr;
    AppLogic::HotkeyController *hotkey = nullptr;
    Presentation::WorkspaceController *workspace_controller = nullptr;
    Controllers::ReplaceController *replace_controller = nullptr;
    UI::Dialogs::ReplaceDialog *replace_dialog = nullptr;
    UI::Dialogs::OklabTuningDialog *oklab_tuning_dialog = nullptr;
    UI::Dialogs::RuleChanceDialog *rule_chance_dialog = nullptr;
    UI::Dialogs::RuleNameDialog *rule_name_dialog = nullptr;
    UI::ConfirmationDialog *replace_confirm = nullptr;
    UI::UnsavedChangesModal *replace_unsaved_rules = nullptr;
  };

  ReplaceMediator();
  ~ReplaceMediator();

  ReplaceMediator(const ReplaceMediator &) = delete;
  ReplaceMediator &operator=(const ReplaceMediator &) = delete;

  void wire(const Context &ctx);

  [[nodiscard]] bool isReplaceUiFocused() const noexcept;

  // Per-frame rendering hooks (called by RenderOrchestrator)
  void syncPreviewOverlay(AppLogic::EditorSession *session,
                          Services::ClientDataService *client_data);
  void renderEditorWindow(AppLogic::EditorSession *session,
                          Services::ClientDataService *client_data,
                          Services::SpriteManager *sprite_manager);
  void renderModals(AppLogic::EditorSession *session,
                    Services::ClientDataService *client_data,
                    Services::SpriteManager *sprite_manager);

  // Lifecycle hooks
  void onTabChanged(AppLogic::EditorSession *session);
  void onSessionBound(AppLogic::EditorSession *session);
  void onSessionDestroyed(Controllers::SessionID session_id);
  void onAllSessionsClosed();
  void onClientUnloaded();
  void onClientLoaded();

private:
  class SelectionChangeForwarder final
      : public Services::Selection::ISelectionObserver {
  public:
    explicit SelectionChangeForwarder(ReplaceMediator &owner) noexcept
        : owner_(owner) {}

    void onSelectionChanged(
        const std::vector<Domain::Selection::SelectionEntry> & /*added*/,
        const std::vector<Domain::Selection::SelectionEntry> & /*removed*/)
        override {
      owner_.handleObservedSelectionChanged();
    }
    void onSelectionCleared() override {
      owner_.handleObservedSelectionChanged();
    }

  private:
    ReplaceMediator &owner_;
  };

  [[nodiscard]] AppLogic::EditorSession *
  findSessionById(Controllers::SessionID sid) const noexcept;
  [[nodiscard]] AppLogic::EditorSession *prepareActiveSession();
  [[nodiscard]] Controllers::ReplaceSessionBinding
  resolveSessionBinding(Controllers::SessionID sid) const;
  [[nodiscard]] Domain::Replace::ViewportRegion buildViewportRegion() const;
  void openForActiveSession(bool selection_only);
  void openForActiveSelectedItems();
  void presentDialogForCurrentFocus();
  void closeReplaceWindows() const;
  void syncPreviewFromController() const;
  void resetUiForDetach(bool clear_brushes);
  void dispatchAction(Controllers::SessionID sid,
                      const UI::Dialogs::ReplaceDialogAction &action);
  void bindSelectionObserver(AppLogic::EditorSession *session);
  void handleObservedSelectionChanged();
  void syncCanvasHotkeyBlock() const noexcept;
  void syncOklabPrefsToAppSettings(
      const Domain::Replace::OklabTuningParams &params);
  void flushDeferredSettingsSave();

  Context ctx_{};
  ReplaceModalCoordinator modals_;
  SelectionChangeForwarder selection_forwarder_;
  Services::Selection::ScopedSelectionObserver selection_observer_;
  Controllers::SessionID observed_session_id_ = 0u;

  bool settings_save_pending_ = false;
  uint64_t last_focus_epoch_ = 0u;
};

} // namespace MapEditor
