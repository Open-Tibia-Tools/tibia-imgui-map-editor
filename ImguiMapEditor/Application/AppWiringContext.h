#pragma once

namespace MapEditor {

class AppStateManager;
class ClientVersionManager;
struct DialogContainer;
class PlatformManager;
class ReplaceMediator;
class SearchMediator;
class SessionWiringService;
struct UIComponentContainer;

namespace AppLogic {
class CloseFlowCoordinator;
class MapTabManager;
class OperationCoordinator;
class SessionLifecycleManager;
} // namespace AppLogic

namespace Brushes {
class BrushSystem;
} // namespace Brushes

namespace Core {
class ICanvasModeService;
} // namespace Core

namespace Rendering {
class RenderingManager;
} // namespace Rendering

namespace Services {
class SettingsRegistry;
namespace UserFeedback {
class FeedbackService;
} // namespace UserFeedback
} // namespace Services

/**
 * Internal Application-layer aggregate reference bundle passed directly across
 * CallbackMediator, DialogCallbackWiring, MapCallbackWiring, UiCallbackWiring,
 * PropertiesWiring, SearchMediator, ReplaceMediator, and RenderOrchestrator.
 * Eliminates multi-tier Context repacking and per-frame callback allocations.
 */
struct AppWiringContext {
  AppStateManager *state_manager = nullptr;
  ClientVersionManager *version_manager = nullptr;
  AppLogic::MapTabManager *tab_manager = nullptr;
  Services::SettingsRegistry *settings_registry = nullptr;
  Brushes::BrushSystem *brush_system = nullptr;
  Core::ICanvasModeService *mode_coordinator = nullptr;
  Rendering::RenderingManager *rendering_manager = nullptr;
  PlatformManager *platform_manager = nullptr;
  Services::UserFeedback::FeedbackService *feedback_service = nullptr;
  UIComponentContainer *ui = nullptr;
  DialogContainer *dialogs = nullptr;
  AppLogic::SessionLifecycleManager *session_lifecycle = nullptr;
  SessionWiringService *session_wiring = nullptr;
  AppLogic::CloseFlowCoordinator *close_flow = nullptr;
  AppLogic::OperationCoordinator *operation_coordinator = nullptr;
  SearchMediator *search_mediator = nullptr;
  ReplaceMediator *replace_mediator = nullptr;
};

} // namespace MapEditor
