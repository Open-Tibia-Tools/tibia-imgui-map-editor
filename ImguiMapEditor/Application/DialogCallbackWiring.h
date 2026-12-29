#pragma once

namespace MapEditor {

class ClientVersionManager;
struct DialogContainer;

namespace AppLogic {
class EditorSession;
class MapOperationHandler;
class MapTabManager;
} // namespace AppLogic

namespace Core {
class IEditorSessionView;
} // namespace Core

namespace Presentation {
class MapPropertiesController;
class WorkspaceController;
} // namespace Presentation

namespace Rendering {
class RenderingManager;
} // namespace Rendering

namespace Services {
struct AppSettings;
class ClientVersionRegistry;
class ConfigService;
} // namespace Services

namespace UI {
class ExportMinimapDialog;
class IngameBoxWindow;
class MapPanel;
class MapPropertiesDialog;
class PreferencesDialog;
class SetOutfitDialog;
} // namespace UI

/**
 * Dedicated Application-layer wiring collaborator for dialog controllers,
 * modal open helpers, and secondary-client preference callbacks.
 */
class DialogCallbackWiring {
public:
  struct Context {
    AppLogic::MapTabManager *tab_manager = nullptr;
    ClientVersionManager *version_manager = nullptr;
    Services::AppSettings *app_settings = nullptr;
    Services::ConfigService *config = nullptr;
    Services::ClientVersionRegistry *versions = nullptr;
    Rendering::RenderingManager *rendering_manager = nullptr;
    UI::MapPanel *map_panel = nullptr;
    UI::IngameBoxWindow *ingame_box = nullptr;
    AppLogic::MapOperationHandler *map_operations = nullptr;
    Presentation::WorkspaceController *workspace_controller = nullptr;
    DialogContainer *dialogs = nullptr;
    UI::ExportMinimapDialog *export_minimap = nullptr;
    UI::PreferencesDialog *preferences = nullptr;
    UI::MapPropertiesDialog *map_properties = nullptr;
    Presentation::MapPropertiesController *map_properties_controller = nullptr;
    UI::SetOutfitDialog *set_outfit = nullptr;
  };

  static void wire(const Context &ctx);
  static void openMapProperties(const Context &ctx);
  static void openExportMinimap(const Context &ctx);
  static void bindParityValidatorSession(const Context &ctx,
                                         Core::IEditorSessionView *session);
};

} // namespace MapEditor
