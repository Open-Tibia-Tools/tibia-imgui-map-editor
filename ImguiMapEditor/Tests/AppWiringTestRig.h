#pragma once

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
#include "Application/PropertiesWiring.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Application/SessionLifecycleManager.h"
#include "Application/SessionWiringService.h"
#include "Application/UIComponentContainer.h"
#include "Application/UIFactory.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/StartupController.h"
#include "Controllers/WorkspaceController.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/SettingsRegistry.h"
#include "Services/StoragePaths.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/TestTempDir.h"
#include "UI/Windows/MinimapWindow.h"

#include <chrono>
#include <filesystem>
#include <imgui.h>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace MapEditor::TestSupport {

struct AppWiringTestRigOptions {
  std::chrono::milliseconds modal_delay =
      AppLogic::OperationCoordinator::kDefaultDeferredOpenDelay;
  AppLogic::OperationCoordinator::ClockFn clock_fn{};
  std::filesystem::path shader_dir{};
  bool init_gpu = false;
  bool gpu_debug = true;
  bool bind_mock_file_dialogs = true;
};

/**
 * Shared production wiring rig assembling the real Application collaborator
 * graph (UIFactory + SessionWiringService + CloseFlowCoordinator +
 * CallbackMediator::wireAll + OperationCoordinator + FeedbackService +
 * RenderOrchestrator) in an isolated ScopedTempDir.
 *
 * Member declaration order places OperationCoordinator LAST so worker threads
 * join before any collaborator unwinds.
 */
struct AppWiringTestRig {
  using Options = AppWiringTestRigOptions;

  TestHarness::ScopedTempDir tmp;
  TempPlatformPaths platform_paths;
  Services::StoragePaths storage_paths;
  MockFileDialogService mock_file_dialogs;
  Services::SettingsRegistry settings_registry;
  Services::UserFeedback::FeedbackService feedback_service;
  ClientVersionManager version_manager;
  AppStateManager state_manager;
  Rendering::RenderingManager rendering_manager;
  AppLogic::MapTabManager tab_manager;
  RenderOrchestrator render_orchestrator;
  Brushes::BrushSystem brush_system;
  AppLogic::CanvasModeCoordinator mode_coordinator;
  UIComponentContainer ui;
  DialogContainer dialogs;
  SearchMediator search_mediator;
  ReplaceMediator replace_mediator;
  AppLogic::SessionLifecycleManager session_lifecycle;
  std::unique_ptr<SessionWiringService> session_wiring;
  std::unique_ptr<AppLogic::CloseFlowCoordinator> close_flow;
  bool quit_requested = false;
  bool shutdown_done = false;
  // Declared LAST so ~OperationCoordinator joins worker threads first.
  AppLogic::OperationCoordinator op_coord;

  explicit AppWiringTestRig(std::string_view temp_prefix, Options opts = {})
      : tmp(temp_prefix), platform_paths(tmp.path, tmp.path / "cfg"),
        storage_paths(&platform_paths), settings_registry(storage_paths),
        mode_coordinator(
            brush_system.getController(),
            AppLogic::CanvasModeCoordinator::makeTabSessionCallbacks(
                tab_manager)),
        op_coord(opts.modal_delay, std::move(opts.clock_fn)) {
    std::error_code ec;
    std::filesystem::create_directories(platform_paths.pref_dir, ec);
    if (!settings_registry.load()) {
      throw std::runtime_error("SettingsRegistry::load failed");
    }

    if (opts.init_gpu) {
      if (!opts.shader_dir.empty()) {
        rendering_manager.setShaderDirectory(opts.shader_dir);
      }
      if (!rendering_manager.initializeGpu(
              nullptr,
              Rendering::GpuDevice::Options{.debug_mode = opts.gpu_debug})) {
        throw std::runtime_error(
            "RenderingManager::initializeGpu(headless) failed");
      }
    }
    rendering_manager.setTechnicalItemRegistry(
        &settings_registry.getTechnicalItems());
    brush_system.setConfigService(&settings_registry.getConfig());

    ui = UIFactory::create(UIFactoryContext{
        .settings_registry = settings_registry,
        .tab_manager = tab_manager,
        .mode_coordinator = mode_coordinator,
        .state_manager = state_manager,
        .brush_system = brush_system,
        .operation_coordinator = op_coord,
        .rendering_manager = &rendering_manager,
        .platform_manager = nullptr,
        .feedback_sink = &feedback_service,
        .storage_paths_override = storage_paths,
        .enable_visual_disk_cache = false,
    });

    if (opts.bind_mock_file_dialogs) {
      ui.map_operations->setFileDialogService(&mock_file_dialogs);
      ui.startup_controller->setFileDialogService(&mock_file_dialogs);
      ui.minimap_window->setFileDialogService(&mock_file_dialogs);
      dialogs.import_map.setFileDialogService(&mock_file_dialogs);
      dialogs.import_monsters.setFileDialogService(&mock_file_dialogs);
      dialogs.export_minimap.setFileDialogService(&mock_file_dialogs);
      dialogs.client_config.setFileDialogService(&mock_file_dialogs);
      dialogs.preferences.setFileDialogService(&mock_file_dialogs);
    }

    session_wiring =
        std::make_unique<SessionWiringService>(SessionWiringService::Context{
            .version_manager = &version_manager,
            .rendering_manager = &rendering_manager,
            .tab_manager = &tab_manager,
            .view_settings = &settings_registry.getViewSettings(),
            .settings_registry = &settings_registry,
            .state_manager = &state_manager,
            .brush_system = &brush_system,
            .ui = &ui,
            .dialogs = &dialogs,
            .search_mediator = &search_mediator,
            .replace_mediator = &replace_mediator,
        });

    close_flow = std::make_unique<AppLogic::CloseFlowCoordinator>(
        AppLogic::CloseFlowCoordinator::Dependencies{
            .tab_manager = &tab_manager,
            .session_lifecycle = &session_lifecycle,
            .state_manager = &state_manager,
            .version_registry = &settings_registry.getVersionRegistry(),
            .app_settings = &settings_registry.getAppSettings(),
            .feedback_sink = &feedback_service,
            .hooks =
                AppLogic::CloseFlowCoordinator::ActionHooks{
                    .quit_application = [this]() { quit_requested = true; },
                    .is_operation_blocking =
                        [this]() { return op_coord.isRunning(); },
                },
        });

    CallbackMediator::wireAll(makeContext());
  }

  ~AppWiringTestRig() { cleanShutdown(); }

  AppWiringTestRig(const AppWiringTestRig &) = delete;
  AppWiringTestRig &operator=(const AppWiringTestRig &) = delete;

  [[nodiscard]] AppWiringContext makeContext() noexcept {
    return AppWiringContext{
        .state_manager = &state_manager,
        .version_manager = &version_manager,
        .tab_manager = &tab_manager,
        .settings_registry = &settings_registry,
        .brush_system = &brush_system,
        .mode_coordinator = &mode_coordinator,
        .rendering_manager = &rendering_manager,
        .platform_manager = nullptr,
        .feedback_service = &feedback_service,
        .ui = &ui,
        .dialogs = &dialogs,
        .session_lifecycle = &session_lifecycle,
        .session_wiring = session_wiring.get(),
        .close_flow = close_flow.get(),
        .operation_coordinator = &op_coord,
        .search_mediator = &search_mediator,
        .replace_mediator = &replace_mediator,
    };
  }

  void drainOperations(int max_ms = 15000) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds{max_ms};
    while (op_coord.isRunning()) {
      if (std::chrono::steady_clock::now() >= deadline) {
        throw std::runtime_error(
            "Timed out waiting for OperationCoordinator to become idle");
      }
      op_coord.tick();
      feedback_service.tick(std::chrono::steady_clock::now());
      version_manager.update();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    op_coord.tick();
  }

  void processDeferred() {
    if (close_flow) {
      close_flow->processDeferredCommit();
    }
    session_lifecycle.processDeferredActions(
        tab_manager, rendering_manager, ui.workspace_controller.get(),
        state_manager, [this]() {
          if (session_wiring) {
            session_wiring->deactivateWorkspace();
          }
        });
  }

  void renderHeadlessFrame() {
    ImGui::NewFrame();
    render_orchestrator.render(makeContext());
  }

  void cleanShutdown() noexcept {
    if (shutdown_done) {
      return;
    }
    shutdown_done = true;
    op_coord.shutdown();
    if (close_flow) {
      close_flow->cancel();
    }
    dialogs.client_config_controller.close();
    dialogs.export_minimap_controller.cancelPending();
    dialogs.import_controller.cancelPending();
    dialogs.import_monsters_controller.cancelPending();
    dialogs.cleanup_controller.cancelPending();
    dialogs.map_parity_validator_controller.stopScan();
    dialogs.spawn_validator_dialog.resetSessionState();
    feedback_service.cancelAllPendingModals();
    ui.cancelPendingFileDialogs();

    if (rendering_manager.isGpuInitialized()) {
      if (auto *dev = rendering_manager.getGpuDevice(); dev && dev->isValid()) {
        (void)dev->waitForIdle();
      }
    }

    search_mediator.onClientUnloaded();
    replace_mediator.onClientUnloaded();
    if (ui.workspace_controller) {
      ui.workspace_controller->unbindSession();
    }
    PropertiesWiring::cancelAll(&dialogs);
    dialogs.set_outfit.close();
    (void)tab_manager.extractAllSessions();
    tab_manager.setClientData(nullptr);

    render_orchestrator.shutdown();
    ui.releaseGpuResources();
    rendering_manager.release();
    brush_system.getRegistry().setClientDataService(nullptr);
    brush_system.getTilesetService().setClientDataService(nullptr);
    version_manager.releaseAll();
    if (rendering_manager.isGpuInitialized()) {
      rendering_manager.shutdownGpu();
    }
  }
};

} // namespace MapEditor::TestSupport
