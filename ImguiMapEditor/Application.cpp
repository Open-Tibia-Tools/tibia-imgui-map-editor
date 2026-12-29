#include "Application.h"

#include <memory>
#include <spdlog/spdlog.h>
#include <utility>

// Application Components
#include "Application/MapOperationHandler.h"
#include "Application/PropertiesWiring.h"
#include "Application/SessionLifecycleManager.h"
#include "Application/SessionWiringService.h"
#include "Application/UIFactory.h"
#include "Brushes/BrushController.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Controllers/ReplaceController.h"
#include "Controllers/SearchController.h"
#include "Controllers/StartupController.h"
#include "Controllers/WorkspaceController.h"

// Domain & Rendering
#include "Domain/ChunkedMap.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include <SDL3/SDL.h>

// Services
#include "Services/ClientDataService.h"
#include "Services/LoggingNotificationSink.h"
#include "Services/StoragePaths.h"

// Presentation & UI Components (complete types needed for UIComponentContainer destruction)
#include "Presentation/MainWindow.h"
#include "Presentation/MenuBar.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include "UI/Map/MapPanel.h"
#include "UI/Panels/BrushSettingsPanel.h"
#include "UI/Panels/SearchResultsPanel.h"
#include "UI/Ribbon/RibbonController.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Windows/MinimapWindow.h"
namespace MapEditor {

Application::Application() = default;

Application::~Application() { shutdown(); }

bool Application::initialize() {
  spdlog::info("Initializing Tibia Map Editor...");

  if (!initializePlatform())
    return false;

  initializeLifecycleManagers();
  initializeUIComponents();
  wireCallbacks();

  // === Final Wiring ===
  dialogs_.preferences.setFileDialogService(&platform_manager_.getFileDialogService());
  dialogs_.export_minimap.setFileDialogService(&platform_manager_.getFileDialogService());
  dialogs_.import_map.setFileDialogService(&platform_manager_.getFileDialogService());
  dialogs_.import_monsters.setFileDialogService(&platform_manager_.getFileDialogService());
  dialogs_.client_config.setFileDialogService(&platform_manager_.getFileDialogService());
  dialogs_.preferences.setNotificationSink(notification_sink_.get());
  dialogs_.preferences.setHotkeyRegistry(&settings_registry_->getHotkeyRegistry());
  dialogs_.preferences.setBrushSettings(&brush_system_->getSettingsService());
  dialogs_.preferences.setVersionRegistry(&settings_registry_->getVersionRegistry());
  dialogs_.preferences.setAppSettings(&settings_registry_->getAppSettings());
  dialogs_.preferences.setViewSettings(&settings_registry_->getViewSettings());
  dialogs_.preferences.setSelectionSettings(&settings_registry_->getSelectionSettings());
  dialogs_.preferences.setThemePtr(&settings_registry_->getAppSettings().theme);
  dialogs_.preferences.setClientConfigCallback([this]() { openClientConfiguration(); });
  dialogs_.preferences.setApplySettingsCallback([this]() {
    const auto &app_settings = settings_registry_->getAppSettings();
    platform_manager_.getImGuiBackend().setTheme(app_settings.theme);
    UI::setActiveSlotStyle(app_settings.slotStyle);
    if (brush_system_) brush_system_->saveSettings();
    if (version_manager_.hasSecondaryClient()) {
      version_manager_.getSecondaryClient()->saveSettingsToConfig(
          settings_registry_->getConfig());
    }
    settings_registry_->save();
  });
  dialogs_.client_config_controller.init(
      &settings_registry_->getVersionRegistry(),
      [this]() {
        if (ui_.startup_controller) {
          ui_.startup_controller->refreshAfterClientConfigChange();
        }
      },
      [this](uint32_t target_client_index) {
        bool preflight_ok = false;
        if (createVersionCoordinator().initiateSwitchToClient(
                target_client_index, &preflight_ok)) {
          armPendingVersionSwitchModal();
        }
        if (preflight_ok) {
          dialogs_.client_config_controller.close();
        }
      });
  if (version_manager_.hasSecondaryClient()) {
    version_manager_.getSecondaryClient()->loadSettingsFromConfig(
        settings_registry_->getConfig());
  }
  if (brush_system_) {
    dialogs_.import_monsters_controller.setDefinitionImportServices(
        &brush_system_->getRegistry(), &brush_system_->getTilesetService(),
        [this]() {
          if (ui_.palette_window_manager) {
            ui_.palette_window_manager->refreshAfterCatalogMutation();
          }
        });
  }

  // === State Handlers ===
  state_manager_.setStartupUpdater([this]() { onUpdateStartup(); });
  state_manager_.setEditorUpdater([this]() { onUpdateEditor(); });

  spdlog::info("Initialization complete");
  return true;
}

bool Application::initializePlatform() {
  platform_manager_.initializePaths();
  settings_registry_ = std::make_unique<Services::SettingsRegistry>();

  static_assert(Services::AppSettings::DEFAULT_UI_FONT_SIZE == UI::Typography::DEFAULT_BASE_SIZE &&
                Services::AppSettings::MIN_UI_FONT_SIZE == UI::Typography::MIN_BASE_SIZE &&
                Services::AppSettings::MAX_UI_FONT_SIZE == UI::Typography::MAX_BASE_SIZE,
                "AppSettings UI font size bounds must match UI::Typography.");

  if (!settings_registry_->load()) return false;
  UI::Typography::setBaseSize(settings_registry_->getAppSettings().getUiFontSize());

  if (const auto shaders_dir = Services::StoragePaths::findBundledShadersDir();
      !shaders_dir.empty()) {
    shader_directory_ = shaders_dir;
    rendering_manager_.setShaderDirectory(shaders_dir);
  } else {
    spdlog::warn("Bundled shaders directory not found; using default shader directory");
  }

  if (!platform_manager_.initializeWindow(settings_registry_->getConfig())) return false;
  auto *sdl_window = static_cast<SDL_Window *>(platform_manager_.getWindow().getNativeHandle());
  if (!rendering_manager_.initializeGpu(sdl_window)) {
    platform_manager_.shutdownWindow();
    return false;
  }
  auto *gpu_device = rendering_manager_.getGpuDevice();
  if (!gpu_device || !platform_manager_.initializeImGui(*gpu_device, settings_registry_->getConfig())) {
    rendering_manager_.shutdownGpu();
    platform_manager_.shutdownWindow();
    return false;
  }

  // Apply theme, slot style, and typography AFTER ImGui context exists.
  const ThemeType theme = settings_registry_->getAppSettings().theme;
  ApplyTheme(theme);
  platform_manager_.getImGuiBackend().setTheme(theme);
  UI::Typography::setBaseSize(settings_registry_->getAppSettings().getUiFontSize());
  imgui_context_data_.slot_style = settings_registry_->getAppSettings().slotStyle;
  if (!UI::attachImGuiContextData(&imgui_context_data_)) {
    spdlog::warn("Failed to attach ImGuiContextData (foreign ImGuiIO::UserData active)");
  }

  return true;
}

void Application::initializeLifecycleManagers() {
  session_lifecycle_ = std::make_unique<AppLogic::SessionLifecycleManager>();
  rendering_manager_.setTechnicalItemRegistry(&settings_registry_->getTechnicalItems());

  session_wiring_ =
      std::make_unique<SessionWiringService>(SessionWiringService::Context{
          &version_manager_, &rendering_manager_, &tab_manager_,
          &settings_registry_->getViewSettings()});
}

void Application::initializeUIComponents() {
  brush_system_ = std::make_unique<Brushes::BrushSystem>();

  // Wire persistence: load custom brushes from AppData
  brush_system_->setConfigService(&settings_registry_->getConfig());

  mode_coordinator_ = std::make_unique<AppLogic::CanvasModeCoordinator>(
      brush_system_->getController(),
      AppLogic::CanvasModeCoordinator::SessionModeCallbacks{
          .isPasting =
              [this]() {
                const auto *s = tab_manager_.getActiveSession();
                return s && s->isPasting();
              },
          .cancelPaste =
              [this]() {
                if (auto *s = tab_manager_.getActiveSession()) {
                  s->cancelPaste();
                }
              },
          .hasSelection =
              [this]() {
                const auto *s = tab_manager_.getActiveSession();
                return s && !s->getSelectionService().isEmpty();
              },
          .clearSelection =
              [this]() {
                if (auto *s = tab_manager_.getActiveSession()) {
                  s->clearSelection();
                }
              },
      });

  notification_sink_ = std::make_unique<Services::LoggingNotificationSink>();

  UIFactoryContext ctx{
      .view_settings = settings_registry_->getViewSettings(),
      .selection_settings = settings_registry_->getSelectionSettings(),
      .hotkey_registry = settings_registry_->getHotkeyRegistry(),
      .app_settings = settings_registry_->getAppSettings(),
      .config = settings_registry_->getConfig(),
      .version_registry = settings_registry_->getVersionRegistry(),
      .recent_locations = settings_registry_->getRecentLocations(),
      .tab_manager = tab_manager_,
      .mode_coordinator = *mode_coordinator_,
      .notification_sink = *notification_sink_,
      .state_manager = state_manager_,
      .brush_system = *brush_system_,
      .brush_controller = brush_system_->getController(),
      .brush_registry = brush_system_->getRegistry(),
      .tileset_service = brush_system_->getTilesetService(),
      .technical_items = &settings_registry_->getTechnicalItems(),
      .shader_directory = shader_directory_,
      .rendering_manager = &rendering_manager_,
      .file_dialog_service = &platform_manager_.getFileDialogService(),
      .system_launcher = &platform_manager_.getSystemLauncher()};

  ui_ = UIFactory::create(ctx);
}

void Application::wireCallbacks() {
  // Wire preferences callback to open PreferencesDialog
  // Controller is now created in initializeUIComponents
  if (ui_.startup_controller) {
    ui_.startup_controller->setPreferencesCallback(
        [this]() { dialogs_.preferences.show(); });
    ui_.startup_controller->setClientConfigCallback(
        [this]() { openClientConfiguration(); });
  }

  // Build context and wire all callbacks via mediator
  CallbackMediator::Context ctx{
      // Core managers
      .state_manager = &state_manager_,
      .version_manager = &version_manager_,
      .tab_manager = &tab_manager_,
      // Services
      .app_settings = &settings_registry_->getAppSettings(),
      .clipboard = ui_.clipboard_service.get(),
      .config = &settings_registry_->getConfig(),
      .settings_registry = settings_registry_.get(),
      .versions = &settings_registry_->getVersionRegistry(),
      .recent = &settings_registry_->getRecentLocations(),
      .view_settings = &settings_registry_->getViewSettings(),
      .technical_items = &settings_registry_->getTechnicalItems(),
      .selection_settings = &settings_registry_->getSelectionSettings(),
      .brush_system = brush_system_.get(),
      // Rendering
      .rendering_manager = &rendering_manager_,
      // UI Components
      .map_panel = ui_.map_panel.get(),
      .minimap = ui_.minimap_window.get(),
      .ingame_box = ui_.ingame_box_window.get(),
      .browse_tile = ui_.browse_tile_window.get(),
      .palette_window_manager = ui_.palette_window_manager.get(),
      .main_window = ui_.main_window.get(),
      .menu_bar = ui_.menu_bar.get(),
      .file_panel = ui_.file_panel_ptr,
      // Controllers
      .hotkey = ui_.hotkey_controller.get(),
      .input_controller = ui_.input_controller.get(),
      .search_controller = ui_.search_controller.get(),
      .map_operations = ui_.map_operations.get(),
      .brush_controller = &brush_system_->getController(),
      .mode_coordinator = mode_coordinator_.get(),
      .workspace_controller = ui_.workspace_controller.get(),
      // Search UI
      .search_results_panel = ui_.search_results_panel.get(),
      .find_item_dialog = &dialogs_.find_item,
      .search_clear_confirm = &dialogs_.search_clear_confirm,
      .search_clear_controller = &dialogs_.search_clear_controller,
      // Replace Tool mediator
      .replace_mediator = &replace_mediator_,
      // Dialogs (via container)
      .dialogs = &dialogs_,
      .unsaved_modal = &dialogs_.unsaved_changes,
      .export_minimap = &dialogs_.export_minimap,
      .import_map = &dialogs_.import_map,
      .import_monsters = &dialogs_.import_monsters,
      .preferences = &dialogs_.preferences,
      .map_properties = &dialogs_.map_properties,
      .map_properties_controller = &dialogs_.map_properties_controller,
      .set_outfit = &dialogs_.set_outfit,
      .cleanup_confirm = &dialogs_.cleanup_confirm,
      .spawn_validator = &dialogs_.spawn_validator_dialog,
      .bulk_spawn_dialog = &dialogs_.bulk_spawn_value,
      .bulk_spawn_controller = &dialogs_.bulk_spawn_controller,
      // Callbacks back to Application
      .quit_callback = [this]() { quit(); },
      .change_version_callback =
          [this]() {
            if (createVersionCoordinator().initiateSwitch()) {
              armPendingVersionSwitchModal();
            }
          },
      .open_client_config_callback = [this]() { openClientConfiguration(); },
      .request_close_tab = [this](int index) { requestCloseTab(index); },
      .trigger_invalid_items_cleanup = [this]() { dialogs_.cleanup_controller.requestCleanup(Presentation::CleanupController::CleanupType::InvalidItems, &dialogs_.cleanup_confirm); },
      .trigger_house_items_cleanup = [this]() { dialogs_.cleanup_controller.requestCleanup(Presentation::CleanupController::CleanupType::HouseItems, &dialogs_.cleanup_confirm); },
      .trigger_invalid_zones_cleanup = [this]() { dialogs_.cleanup_controller.requestCleanup(Presentation::CleanupController::CleanupType::InvalidZones, &dialogs_.cleanup_confirm); },
      .trigger_invalid_houses_cleanup = [this]() { dialogs_.cleanup_controller.clearInvalidHouses(&dialogs_.cleanup_confirm); },
      .trigger_borderize_map = [this]() { dialogs_.cleanup_controller.requestCleanup(Presentation::CleanupController::CleanupType::BorderizeMap, &dialogs_.cleanup_confirm); },
      .trigger_randomize_map = [this]() { dialogs_.cleanup_controller.requestCleanup(Presentation::CleanupController::CleanupType::RandomizeMap, &dialogs_.cleanup_confirm); },
      // MapOperationHandler callbacks
      .on_map_loaded =
          [this](auto map, auto client_data, auto sprite_manager,
                 const auto &center) {
            onMapLoaded(std::move(map), std::move(client_data),
                        std::move(sprite_manager), center);
          },
      .on_notification =
          [sink = notification_sink_.get()](int type,
                                            const std::string &message) {
            if (!sink) {
              return;
            }
            using NT = AppLogic::MapOperationHandler::NotificationType;
            auto level = Core::NotificationLevel::Info;
            switch (static_cast<NT>(type)) {
            case NT::Success:
              level = Core::NotificationLevel::Success;
              break;
            case NT::Error:
              level = Core::NotificationLevel::Error;
              break;
            case NT::Warning:
              level = Core::NotificationLevel::Warning;
              break;
            case NT::Info:
            default:
              level = Core::NotificationLevel::Info;
              break;
            }
            sink->notify(level, message,
                         Core::INotificationSink::kDefaultInfoDurationMs);
          }};

  // Wire session-destroy callback to cancel active search, pending
  // properties/bulk/clear/replace controllers, and evict minimap cache
  if (session_lifecycle_) {
    session_lifecycle_->setSessionDestroyCallback(
        [mm = ui_.minimap_window.get(), sc = ui_.search_controller.get(),
         dialogs = &dialogs_, rm = &replace_mediator_](
            const AppLogic::EditorSession &session) {
          PropertiesWiring::cancelForSession(dialogs, session.getID());
          if (sc) sc->onSessionDestroyed(session.getID());
          if (rm) rm->onSessionDestroyed(session.getID());
          if (auto *map = session.getMap(); map && mm) mm->forgetMap(map);
        });
  }

  callback_mediator_.wireAll(ctx);
  replace_mediator_.wire(buildReplaceMediatorContext());
}

void Application::onMapLoaded(
    std::unique_ptr<Domain::ChunkedMap> map,
    std::unique_ptr<Services::ClientDataService> client_data,
    std::unique_ptr<Services::SpriteManager> sprite_manager,
    const Domain::Position &camera_center) {
  const bool loaded_new_client = (client_data != nullptr);
  if (loaded_new_client) {
    SearchMediator::onClientUnloaded(buildSearchMediatorContext());
    replace_mediator_.onClientUnloaded();
  }

  // Delegate resource wiring to SessionWiringService
  auto *session = session_wiring_->wireResources(
      std::move(map), std::move(client_data), std::move(sprite_manager),
      ui_.map_operations->getPendingMapPath(), ui_.map_operations.get());
  if (session) {
    session->setSelectionSettings(&settings_registry_->getSelectionSettings());
    session->setViewSettings(&settings_registry_->getViewSettings());
    session->setBrushSystem(brush_system_.get());
  }

  if ((loaded_new_client || !version_manager_.hasLoadedClientSnapshot()) &&
      ui_.map_operations && settings_registry_) {
    const uint32_t loaded_index = ui_.map_operations->getCurrentVersion();
    if (const auto *cv =
            settings_registry_->getVersionRegistry().getVersion(loaded_index)) {
      version_manager_.setLoadedClientSnapshot(loaded_index, *cv);
    }
  }

  // Delegate UI synchronization to WorkspaceController
  if (ui_.workspace_controller) {
    // Get registries from TilesetService owned by BrushSystem
    auto &tileset_service = brush_system_->getTilesetService();
    ui_.workspace_controller->bindSession(
        session, version_manager_.getClientData(),
        version_manager_.getSpriteManager(),
        &settings_registry_->getViewSettings(),
        &tileset_service.getTilesetRegistry(),
        &tileset_service.getPaletteRegistry(), &camera_center);
  }
  if (ui_.palette_window_manager) {
    ui_.palette_window_manager->refreshAfterCatalogMutation();
  }
  if (loaded_new_client) {
    replace_mediator_.onClientLoaded();
  }

  state_manager_.transition(AppStateManager::State::Editor);
}

void Application::shutdown() {
  if (rendering_manager_.isGpuInitialized()) {
    if (auto *gpu_device = rendering_manager_.getGpuDevice();
        gpu_device && gpu_device->isValid()) {
      (void)gpu_device->waitForIdle();
    }
  }

  SearchMediator::onClientUnloaded(buildSearchMediatorContext());
  replace_mediator_.onClientUnloaded();
  if (ui_.palette_window_manager) ui_.palette_window_manager->saveState();

  if (settings_registry_) {
    if (brush_system_) brush_system_->saveSettings();
    persistence_manager_.saveApplicationState(
        *settings_registry_, platform_manager_, version_manager_);
  }

  render_orchestrator_.shutdown();
  if (ui_.icon_texture_cache) ui_.icon_texture_cache->clear();
  if (ui_.map_panel) ui_.map_panel->releaseGpuResources();
  if (ui_.minimap_window) ui_.minimap_window->releaseGpuResources();
  if (ui_.ingame_box_window) ui_.ingame_box_window->releaseGpuResources();
  rendering_manager_.release();
  version_manager_.releaseAll();
  session_lifecycle_.reset();
  (void)tab_manager_.extractAllSessions();

  UI::detachImGuiContextData(&imgui_context_data_);
  platform_manager_.shutdownImGui();
  rendering_manager_.shutdownGpu();
  platform_manager_.shutdownWindow();
  spdlog::info("Application shutdown complete");
}

Coordination::VersionSwitchCoordinator Application::createVersionCoordinator() {
  return Coordination::VersionSwitchCoordinator({
      .version_manager = version_manager_,
      .tab_manager = tab_manager_,
      .session_lifecycle = *session_lifecycle_,
      .rendering_manager = rendering_manager_,
      .map_operations = *ui_.map_operations,
      .workspace_controller = *ui_.workspace_controller,
      .state_manager = state_manager_,
      .preferences = dialogs_.preferences,
      .unsaved_changes = dialogs_.unsaved_changes,
      .version_registry =
          settings_registry_ ? &settings_registry_->getVersionRegistry()
                             : nullptr,
      .startup_controller = ui_.startup_controller.get(),
      .pending_switch_execution = &pending_version_switch_,
  });
}

void Application::armPendingVersionSwitchModal() {
  dialogs_.unsaved_changes.setSaveCallback([this]() {
    if (ui_.map_operations) {
      ui_.map_operations->saveAllModifiedAsync([this](bool saved) {
        if (saved) {
          pending_version_switch_ = true;
        } else {
          version_manager_.clearPendingSwitchTarget();
        }
      });
    }
  });
  dialogs_.unsaved_changes.setDiscardCallback([this]() {
    pending_version_switch_ = true;
  });
}

void Application::openClientConfiguration() {
  if (state_manager_.isInState(AppStateManager::State::Editor) &&
      version_manager_.hasLoadedClientSnapshot()) {
    dialogs_.client_config_controller.open(
        version_manager_.getLoadedClientIndex(),
        version_manager_.getLoadedClientSnapshot());
  } else {
    dialogs_.client_config_controller.open(0, nullptr);
  }
}

int Application::run() {
  spdlog::info("Entering main loop");

  while (!should_quit_ && !platform_manager_.shouldClose()) {
    // Process events and check for display errors
    if (!platform_manager_.update()) {
      continue; // Skip frame if display is unavailable
    }

    update();
    render();

    // Process deferred actions (session destruction) AFTER render completes
    processDeferredActions();

    // Process deferred map loads (requested via popup during render phase)
    if (ui_.map_operations && ui_.map_operations->hasPendingMapLoad()) {
      ui_.map_operations->processPendingMapLoad();
    }
  }

  return 0;
}

void Application::processDeferredActions() {
  if (pending_version_switch_) {
    pending_version_switch_ = false;
    createVersionCoordinator().performSwitch();
  }

  if (!session_lifecycle_)
    return;

  session_lifecycle_->processDeferredActions(
      tab_manager_, rendering_manager_, ui_.workspace_controller.get(),
      state_manager_, [this]() {
        // Cancel any active searches, properties controllers, and replace tool before releasing client
        SearchMediator::onClientUnloaded(buildSearchMediatorContext());
        PropertiesWiring::cancelAll(&dialogs_);
        replace_mediator_.onClientUnloaded();
        // Release rendering resources
        rendering_manager_.release();
        // Clear client data ownership
        version_manager_.releaseAll();
        // Clear MapOperationHandler cached pointers
        if (ui_.map_operations) {
          ui_.map_operations->setExistingResources(nullptr, nullptr);
        }
        // Clear secondary client provider in preferences
        dialogs_.preferences.setSecondaryClientProvider(nullptr);
        // Refresh Startup caches before showing Startup state
        if (ui_.startup_controller) {
          ui_.startup_controller->refreshCaches();
        }
      });
}

void Application::requestCloseTab(int index) {
  if (session_lifecycle_) {
    session_lifecycle_->requestCloseTab(index);
  }
}

void Application::quit() { should_quit_ = true; }

SearchMediator::Context Application::buildSearchMediatorContext() noexcept {
  return SearchMediator::Context{
      .tab_manager = &tab_manager_,
      .version_manager = &version_manager_,
      .app_settings =
          settings_registry_ ? &settings_registry_->getAppSettings() : nullptr,
      .settings_registry = settings_registry_.get(),
      .brush_system = brush_system_.get(),
      .mode_coordinator = mode_coordinator_.get(),
      .map_panel = ui_.map_panel.get(),
      .palette_window_manager = ui_.palette_window_manager.get(),
      .dialogs = &dialogs_,
      .menu_bar = ui_.menu_bar.get(),
      .hotkey = ui_.hotkey_controller.get(),
      .workspace_controller = ui_.workspace_controller.get(),
      .search_controller = ui_.search_controller.get(),
      .search_results_panel = ui_.search_results_panel.get(),
      .find_item_dialog = &dialogs_.find_item,
      .search_clear_confirm = &dialogs_.search_clear_confirm,
      .search_clear_controller = &dialogs_.search_clear_controller,
  };
}

ReplaceMediator::Context Application::buildReplaceMediatorContext() noexcept {
  return ReplaceMediator::Context{
      .tab_manager = &tab_manager_,
      .version_manager = &version_manager_,
      .app_settings =
          settings_registry_ ? &settings_registry_->getAppSettings() : nullptr,
      .settings_registry = settings_registry_.get(),
      .view_settings =
          settings_registry_ ? &settings_registry_->getViewSettings() : nullptr,
      .technical_items = settings_registry_
                             ? &settings_registry_->getTechnicalItems()
                             : nullptr,
      .brush_system = brush_system_.get(),
      .map_panel = ui_.map_panel.get(),
      .menu_bar = ui_.menu_bar.get(),
      .edit_panel = ui_.edit_panel_ptr,
      .hotkey = ui_.hotkey_controller.get(),
      .workspace_controller = ui_.workspace_controller.get(),
      .replace_controller = ui_.replace_controller.get(),
      .replace_dialog = &dialogs_.replace_dialog,
      .oklab_tuning_dialog = &dialogs_.oklab_tuning_dialog,
      .rule_name_dialog = &dialogs_.rule_name_dialog,
      .replace_confirm = &dialogs_.replace_confirm,
      .replace_unsaved_rules = &dialogs_.replace_unsaved_rules,
  };
}

void Application::update() {
  platform_manager_.getFileDialogService().drainMainThreadCallbacks();
  version_manager_.update();
  if (ui_.search_controller) {
    ui_.search_controller->processFrame();
  }
  if (ui_.replace_controller) {
    ui_.replace_controller->processFrame();
  }
  dialogs_.client_config_controller.processAsync();
  state_manager_.update();
}

void Application::render() {
  const SearchMediator::Context search_ctx = buildSearchMediatorContext();

  // Build render context with all dependencies
  RenderOrchestrator::Context ctx{
      // Platform
      .imgui_backend = &platform_manager_.getImGuiBackend(),
      .window = &platform_manager_.getWindow(),
      // State
      .state_manager = &state_manager_,
      .tab_manager = &tab_manager_,
      .version_manager = &version_manager_,
      // Services
      .app_settings = &settings_registry_->getAppSettings(),
      .clipboard = ui_.clipboard_service.get(),
      .config = &settings_registry_->getConfig(),
      .settings_registry = settings_registry_.get(),
      .view_settings = &settings_registry_->getViewSettings(),
      .technical_items = &settings_registry_->getTechnicalItems(),
      .mode_coordinator = mode_coordinator_.get(),
      // Rendering
      .rendering_manager = &rendering_manager_,
      // UI Components
      .map_panel = ui_.map_panel.get(),
      .minimap = ui_.minimap_window.get(),
      .ingame_box = ui_.ingame_box_window.get(),
      .browse_tile = ui_.browse_tile_window.get(),
      .ribbon = ui_.ribbon_controller.get(),
      .file_panel = ui_.file_panel_ptr,
      .main_window = ui_.main_window.get(),
      .palette_window_manager = ui_.palette_window_manager.get(),
      .startup_dialog = ui_.startup_dialog.get(),
      .startup_controller = ui_.startup_controller.get(),
      // Dialogs
      .dialogs = &dialogs_,
      // Brush system (for preview rendering and map-wide borderize/randomize)
      .brush_system = brush_system_.get(),
      .brush_controller = &brush_system_->getController(),
      .brush_settings_panel = ui_.brush_settings_panel.get(),
      // Search components (Editor-only render gate)
      .hotkey_controller = ui_.hotkey_controller.get(),
      .search_controller = ui_.search_controller.get(),
      .search_results_panel = ui_.search_results_panel.get(),
      .on_find_item_result =
          [search_ctx](UI::Dialogs::FindItemDialogResult &&result) {
            SearchMediator::handleFindItemResult(search_ctx, std::move(result));
          },
      .on_search_results_action =
          [search_ctx](const UI::Panels::SearchResultsPanelAction &action) {
            SearchMediator::handleSearchResultsAction(search_ctx, action);
          },
      // Replace Tool hooks (Editor-only render gate + modal pass)
      .on_sync_replace_preview =
          [this](AppLogic::EditorSession *s, Services::ClientDataService *cd) {
            replace_mediator_.syncPreviewOverlay(s, cd);
          },
      .on_render_replace_window =
          [this](AppLogic::EditorSession *s, Services::ClientDataService *cd,
                 Services::SpriteManager *sm) {
            replace_mediator_.renderEditorWindow(s, cd, sm);
          },
      .on_render_replace_modals =
          [this](AppLogic::EditorSession *s, Services::ClientDataService *cd,
                 Services::SpriteManager *sm) {
            replace_mediator_.renderModals(s, cd, sm);
          },
      .on_replace_selected_tiles =
          [this]() { replace_mediator_.openForActiveSelectedItems(); },
      // Map operations (for compatibility popup)
      .map_operations = ui_.map_operations.get(),
      // Callbacks
      .on_perform_version_switch =
          [this]() { pending_version_switch_ = true; },
      .on_open_client_config = [this]() { openClientConfiguration(); },
      .on_request_close_tab = [this](int index) { requestCloseTab(index); },
      .get_active_tab_index =
          [this]() { return tab_manager_.getActiveTabIndex(); }};

  render_orchestrator_.render(ctx);
}

void Application::onUpdateStartup() {
  // Startup controller handles all startup dialog interaction
  if (ui_.startup_controller) {
    ui_.startup_controller->update();

    // Check for exit request from startup dialog
    if (ui_.startup_controller->shouldExit()) {
      quit();
    }
  }
}

void Application::onUpdateEditor() {
  // NOTE: MapCompatibilityPopup is rendered in
  // RenderOrchestrator::renderDialogs() ImGui rendering must happen during
  // render phase (between newFrame and Render)
}

} // namespace MapEditor
