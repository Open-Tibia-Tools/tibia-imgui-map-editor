#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>

// Forward declarations
namespace MapEditor {
class AppStateManager;
class ClientVersionManager;
struct DialogContainer;
class ReplaceMediator;
class SearchMediator;
struct UIComponentContainer;
namespace Rendering {
class RenderingManager;
}
namespace AppLogic {
class MapTabManager;
class MapOperationHandler;
class EditorSession;
class SessionLifecycleManager;
} // namespace AppLogic
namespace Domain {
class ChunkedMap;
struct Position;
} // namespace Domain
namespace Brushes {
class BrushController;
class BrushSystem;
} // namespace Brushes
namespace Core {
class ICanvasModeService;
} // namespace Core
namespace UI {
class PaletteWindowManager;
} // namespace UI
namespace Services {
class ClientDataService;
class SettingsRegistry;
class SpriteManager;
struct ViewSettings;
} // namespace Services
} // namespace MapEditor

namespace MapEditor {

/**
 * Wires newly loaded map resources to managers and owns full workspace
 * activation (on map load) and workspace deactivation (returning to Startup).
 */
class SessionWiringService {
public:
  struct Context {
    ClientVersionManager *version_manager = nullptr;
    Rendering::RenderingManager *rendering_manager = nullptr;
    AppLogic::MapTabManager *tab_manager = nullptr;
    Services::ViewSettings *view_settings = nullptr;
    Services::SettingsRegistry *settings_registry = nullptr;
    AppStateManager *state_manager = nullptr;
    Brushes::BrushSystem *brush_system = nullptr;
    UIComponentContainer *ui = nullptr;
    DialogContainer *dialogs = nullptr;
    SearchMediator *search_mediator = nullptr;
    ReplaceMediator *replace_mediator = nullptr;
  };

  explicit SessionWiringService(Context ctx) : ctx_(ctx) {}

  /**
   * Wire resources from a newly loaded map.
   * Transfers ownership to appropriate managers.
   * Creates renderer via RenderingManager::createRenderer() factory.
   * @returns the active EditorSession after opening the map
   */
  AppLogic::EditorSession *
  wireResources(std::unique_ptr<Domain::ChunkedMap> map,
                std::unique_ptr<Services::ClientDataService> client_data,
                std::unique_ptr<Services::SpriteManager> sprite_manager,
                const std::filesystem::path &map_path,
                AppLogic::MapOperationHandler *map_operations);

  /**
   * Full workspace activation for a newly loaded or created map:
   * resets search/replace on new client, wires resources, records loaded client
   * snapshot, binds WorkspaceController & palettes, and enters Editor state.
   */
  void activateLoadedMap(
      std::unique_ptr<Domain::ChunkedMap> map,
      std::unique_ptr<Services::ClientDataService> client_data,
      std::unique_ptr<Services::SpriteManager> sprite_manager,
      const Domain::Position &camera_center);

  /**
   * Tears down editor workspace state when returning to Startup (last tab
   * closed or client version switch), cancelling active searches/dialogs,
   * releasing renderer & client resources, and refreshing Startup caches.
   */
  void deactivateWorkspace(uint32_t target_startup_client = 0);

  /**
   * Unbinds UI, destroys all open map sessions safely, tears down workspace
   * resources, and transitions back to Startup (optionally selecting a target
   * client profile).
   */
  void closeAllAndReturnToStartup(AppLogic::SessionLifecycleManager &lifecycle,
                                  uint32_t target_startup_client = 0);

  static void handleTabSessionSwitch(
      AppLogic::EditorSession *old_session,
      AppLogic::EditorSession *new_session,
      Brushes::BrushController *brush_controller,
      Core::ICanvasModeService &mode_service,
      UI::PaletteWindowManager *palette_window_manager,
      Rendering::RenderingManager *rendering_manager,
      const Services::ClientDataService *client_data);

private:
  Context ctx_;
};

} // namespace MapEditor
