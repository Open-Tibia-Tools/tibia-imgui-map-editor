#pragma once

#include "Application/AppStateManager.h"
#include "Application/AppWiringContext.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/DialogContainer.h"
#include "Application/Frame/RenderOrchestrator.h"
#include "Application/MapTabManager.h"
#include "Application/PlatformManager.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Application/SessionLifecycleManager.h"
#include "Application/SessionWiringService.h"
#include "Application/UIComponentContainer.h"
#include "Brushes/BrushSystem.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/SettingsRegistry.h"
#include <memory>

namespace MapEditor {

/**
 * Main application composition root and main-loop host.
 * Owns top-level lifecycle ordering; delegates wiring, persistence, rendering,
 * close/exit flows, and workspace transitions to dedicated collaborators.
 */
class Application {
public:
  Application();
  ~Application();

  Application(const Application &) = delete;
  Application &operator=(const Application &) = delete;

  bool initialize();
  int run();
  void quit();

private:
  // === Initialization phases ===
  bool initializePlatform();
  void initializeServices();
  void initializeWorkspace();
  void wireCollaborators();

  // === Main loop & lifecycle ===
  [[nodiscard]] AppWiringContext makeWiringContext() noexcept;
  void update();
  void render();
  void processDeferredActions();
  void shutdown();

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

} // namespace MapEditor
