#include "Application.h"

#include <chrono>
#include <memory>
#include <spdlog/spdlog.h>

#include "Application/AppStateManager.h"
#include "Application/AppWiringContext.h"
#include "Application/CallbackMediator.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/DialogContainer.h"
#include "Application/Frame/RenderOrchestrator.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/PersistenceManager.h"
#include "Application/PlatformManager.h"
#include "Application/PropertiesWiring.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Application/SessionLifecycleManager.h"
#include "Application/SessionWiringService.h"
#include "Application/UIComponentContainer.h"
#include "Application/UIFactory.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/ReplaceController.h"
#include "Controllers/SearchController.h"
#include "Controllers/StartupController.h"
#include "Controllers/WorkspaceController.h"
#include "Presentation/MainWindow.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/SettingsRegistry.h"
#include "Services/StoragePaths.h"

namespace MapEditor {

struct Application::Impl {
  // === Initialization phases ===
  bool initialize() {
    spdlog::info("Initializing Tibia Map Editor...");

    if (!initializePlatform()) {
      return false;
    }

    initializeServices();
    initializeWorkspace();
    wireCollaborators();

    spdlog::info("Initialization complete");
    return true;
  }

  bool initializePlatform() {
    const Services::StoragePaths storage_paths =
        platform_manager_.getStoragePaths();
    settings_registry_ =
        std::make_unique<Services::SettingsRegistry>(storage_paths);
    if (!settings_registry_->load()) {
      return false;
    }

    if (const auto shaders_dir = storage_paths.findBundledShadersDir();
        !shaders_dir.empty()) {
      rendering_manager_.setShaderDirectory(shaders_dir);
    } else {
      spdlog::warn(
          "Bundled shaders directory not found; using default shader directory");
    }

    if (!platform_manager_.initializeWindow(settings_registry_->getConfig())) {
      return false;
    }
    if (!rendering_manager_.initializeGpu(
            platform_manager_.getWindow().getNativeHandle())) {
      platform_manager_.shutdownWindow();
      return false;
    }
    auto *gpu_device = rendering_manager_.getGpuDevice();
    if (!gpu_device ||
        !platform_manager_.initializeImGui(
            *gpu_device, settings_registry_->getConfig(),
            settings_registry_->getAppSettings())) {
      rendering_manager_.shutdownGpu();
      platform_manager_.shutdownWindow();
      return false;
    }

    return true;
  }

  void initializeServices() {
    rendering_manager_.setTechnicalItemRegistry(
        &settings_registry_->getTechnicalItems());
    brush_system_ = std::make_unique<Brushes::BrushSystem>();
    brush_system_->setConfigService(&settings_registry_->getConfig());
    mode_coordinator_ = std::make_unique<AppLogic::CanvasModeCoordinator>(
        brush_system_->getController(),
        AppLogic::CanvasModeCoordinator::makeTabSessionCallbacks(tab_manager_));
  }

  void initializeWorkspace() {
    ui_ = UIFactory::create(UIFactoryContext{
        .settings_registry = *settings_registry_,
        .tab_manager = tab_manager_,
        .mode_coordinator = *mode_coordinator_,
        .state_manager = state_manager_,
        .brush_system = *brush_system_,
        .operation_coordinator = operation_coordinator_,
        .rendering_manager = &rendering_manager_,
        .platform_manager = &platform_manager_,
        .feedback_sink = &feedback_service_,
    });

    session_wiring_ =
        std::make_unique<SessionWiringService>(SessionWiringService::Context{
            .version_manager = &version_manager_,
            .rendering_manager = &rendering_manager_,
            .tab_manager = &tab_manager_,
            .view_settings = &settings_registry_->getViewSettings(),
            .settings_registry = settings_registry_.get(),
            .state_manager = &state_manager_,
            .brush_system = brush_system_.get(),
            .ui = &ui_,
            .dialogs = &dialogs_,
            .search_mediator = &search_mediator_,
            .replace_mediator = &replace_mediator_,
        });

    close_flow_ = std::make_unique<AppLogic::CloseFlowCoordinator>(
        AppLogic::CloseFlowCoordinator::Dependencies{
            .tab_manager = &tab_manager_,
            .session_lifecycle = &session_lifecycle_,
            .state_manager = &state_manager_,
            .version_registry = &settings_registry_->getVersionRegistry(),
            .app_settings = &settings_registry_->getAppSettings(),
            .feedback_sink = &feedback_service_,
            .hooks =
                AppLogic::CloseFlowCoordinator::ActionHooks{
                    .quit_application = [this]() { should_quit_ = true; },
                    .is_operation_blocking =
                        [this]() { return operation_coordinator_.isRunning(); },
                },
        });
  }

  [[nodiscard]] AppWiringContext makeWiringContext() noexcept {
    return AppWiringContext{
        .state_manager = &state_manager_,
        .version_manager = &version_manager_,
        .tab_manager = &tab_manager_,
        .settings_registry = settings_registry_.get(),
        .brush_system = brush_system_.get(),
        .mode_coordinator = mode_coordinator_.get(),
        .rendering_manager = &rendering_manager_,
        .platform_manager = &platform_manager_,
        .feedback_service = &feedback_service_,
        .ui = &ui_,
        .dialogs = &dialogs_,
        .session_lifecycle = &session_lifecycle_,
        .session_wiring = session_wiring_.get(),
        .close_flow = close_flow_.get(),
        .operation_coordinator = &operation_coordinator_,
        .search_mediator = &search_mediator_,
        .replace_mediator = &replace_mediator_,
    };
  }

  void wireCollaborators() { CallbackMediator::wireAll(makeWiringContext()); }

  int run() {
    spdlog::info("Entering main loop");

    while (!should_quit_ && !platform_manager_.isWindowDestroyed()) {
      if (!platform_manager_.update()) {
        continue;
      }
      if (close_flow_) {
        const bool quit_req = platform_manager_.getWindow().consumeQuitRequest();
        const bool win_close_req =
            platform_manager_.getWindow().consumeWindowCloseRequest();
        if (quit_req) {
          close_flow_->requestExit();
        } else if (win_close_req) {
          close_flow_->requestWindowClose();
        }
      }

      update();
      render();
      if (!operation_coordinator_.isRunning()) {
        processDeferredActions();

        if (ui_.map_operations && ui_.map_operations->hasPendingMapLoad() &&
            !(close_flow_ && close_flow_->isTabMutationFrozen())) {
          ui_.map_operations->processPendingMapLoad();
        }
      }
    }

    return 0;
  }

  void update() {
    feedback_service_.tick(std::chrono::steady_clock::now());
    operation_coordinator_.tick();
    version_manager_.update();

    if (!operation_coordinator_.isRunning()) {
      platform_manager_.getFileDialogService().drainMainThreadCallbacks();
      if (!operation_coordinator_.isRunning()) {
        if (ui_.search_controller) ui_.search_controller->processFrame();
        if (ui_.replace_controller) ui_.replace_controller->processFrame();
        dialogs_.map_parity_validator_controller.processFrame();
        dialogs_.spawn_validator_dialog.processFrame();
        dialogs_.client_config_controller.processAsync();
        if (state_manager_.isInState(AppStateManager::State::Startup) &&
            ui_.startup_controller) {
          ui_.startup_controller->update();
        }
      }
    }
    platform_manager_.syncWindowTitle(state_manager_.current(),
                                      tab_manager_.getActiveSession());
  }

  void render() { render_orchestrator_.render(makeWiringContext()); }

  void processDeferredActions() {
    if (ui_.main_window) {
      if (const auto pending_tab = ui_.main_window->consumePendingActiveTab();
          pending_tab.has_value() &&
          !(close_flow_ && close_flow_->isTabMutationFrozen())) {
        tab_manager_.setActiveTab(*pending_tab);
      }
    }

    if (close_flow_) {
      close_flow_->processDeferredCommit();
    }

    session_lifecycle_.processDeferredActions(
        tab_manager_, rendering_manager_, ui_.workspace_controller.get(),
        state_manager_, [this]() {
          if (session_wiring_) {
            session_wiring_->deactivateWorkspace();
          }
        });
  }

  void shutdown() {
    if (shutdown_complete_) {
      return;
    }
    shutdown_complete_ = true;

    operation_coordinator_.shutdown();
    if (close_flow_) {
      close_flow_->cancel();
    }
    dialogs_.client_config_controller.close();
    dialogs_.client_config.cancelPendingFileDialogs();
    dialogs_.export_minimap_controller.cancelPending();
    dialogs_.import_controller.cancelPending();
    dialogs_.import_monsters_controller.cancelPending();
    dialogs_.cleanup_controller.cancelPending();
    dialogs_.map_parity_validator_controller.stopScan();
    feedback_service_.cancelAllPendingModals();
    ui_.cancelPendingFileDialogs();

    if (rendering_manager_.isGpuInitialized()) {
      if (auto *gpu_device = rendering_manager_.getGpuDevice();
          gpu_device && gpu_device->isValid()) {
        (void)gpu_device->waitForIdle();
      }
    }

    search_mediator_.onClientUnloaded();
    replace_mediator_.onClientUnloaded();

    if (settings_registry_) {
      PersistenceManager::saveApplicationState(
          *settings_registry_, platform_manager_, version_manager_,
          brush_system_.get(), ui_.palette_window_manager.get());
    }

    if (ui_.workspace_controller) {
      ui_.workspace_controller->unbindSession();
    }
    PropertiesWiring::cancelAll(&dialogs_);

    // Disconnect tab/session callbacks before extracting and draining sessions.
    tab_manager_.setTabChangedCallback({});
    tab_manager_.setSessionModifiedCallback({});
    tab_manager_.setSessionTilesMutatedCallback({});
    tab_manager_.setSessionFormatProfileChangedCallback({});
    tab_manager_.setSessionMapBoundsChangedCallback({});

    session_lifecycle_.clearPendingIndices();
    session_lifecycle_.queueSessionsForDestruction(
        tab_manager_.extractAllSessions());
    session_lifecycle_.destroyPendingSessions(rendering_manager_);
    tab_manager_.setClientData(nullptr);

    render_orchestrator_.shutdown();
    ui_.releaseGpuResources();
    rendering_manager_.release();
    if (brush_system_) {
      brush_system_->getController().setZoneToolRegistry(nullptr);
      brush_system_->getRegistry().setClientDataService(nullptr);
      brush_system_->getTilesetService().setClientDataService(nullptr);
    }
    version_manager_.releaseAll();

    platform_manager_.shutdownImGui();
    rendering_manager_.shutdownGpu();
    platform_manager_.shutdownWindow();
    spdlog::info("Application shutdown complete");
  }

  // Platform & services
  PlatformManager platform_manager_;
  bool should_quit_ = false;
  bool shutdown_complete_ = false;
  std::unique_ptr<Services::SettingsRegistry> settings_registry_;
  Services::UserFeedback::FeedbackService feedback_service_;

  // Client version & rendering state
  ClientVersionManager version_manager_;
  AppStateManager state_manager_;
  Rendering::RenderingManager rendering_manager_;
  AppLogic::MapTabManager tab_manager_;
  RenderOrchestrator render_orchestrator_;

  // Brush system & canvas mode authority (must outlive ui_ and dialogs_)
  std::unique_ptr<Brushes::BrushSystem> brush_system_;
  std::unique_ptr<AppLogic::CanvasModeCoordinator> mode_coordinator_;

  // UI components & dialogs
  UIComponentContainer ui_;
  DialogContainer dialogs_;

  // Search & Replace mediators (declared after ui_ & dialogs_ so observers detach first)
  SearchMediator search_mediator_;
  ReplaceMediator replace_mediator_;

  // Session lifecycle, workspace wiring & unified close/exit coordinator
  AppLogic::SessionLifecycleManager session_lifecycle_;
  std::unique_ptr<SessionWiringService> session_wiring_;
  std::unique_ptr<AppLogic::CloseFlowCoordinator> close_flow_;
  AppLogic::OperationCoordinator operation_coordinator_;
};

Application::Application() : impl_(std::make_unique<Impl>()) {}

Application::~Application() {
  if (impl_) {
    impl_->shutdown();
  }
}

bool Application::initialize() { return impl_->initialize(); }

int Application::run() { return impl_->run(); }

void Application::quit() { impl_->should_quit_ = true; }

} // namespace MapEditor
