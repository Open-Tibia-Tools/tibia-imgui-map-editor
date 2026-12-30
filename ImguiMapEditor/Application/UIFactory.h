#pragma once

#include "Application/UIComponentContainer.h"
#include "Services/StoragePaths.h"
#include <optional>

// Forward declarations
namespace MapEditor {
class AppStateManager;
class PlatformManager;
namespace Services {
class SettingsRegistry;
} // namespace Services
namespace AppLogic {
class MapTabManager;
class OperationCoordinator;
} // namespace AppLogic
namespace Core {
class ICanvasModeService;
namespace UserFeedback {
class IFeedbackSink;
} // namespace UserFeedback
} // namespace Core
namespace Brushes {
class BrushSystem;
} // namespace Brushes
namespace Rendering {
class RenderingManager;
} // namespace Rendering
} // namespace MapEditor

namespace MapEditor {

struct UIFactoryContext {
  Services::SettingsRegistry &settings_registry;
  AppLogic::MapTabManager &tab_manager;
  Core::ICanvasModeService &mode_coordinator;
  AppStateManager &state_manager;
  Brushes::BrushSystem &brush_system;
  AppLogic::OperationCoordinator &operation_coordinator;
  Rendering::RenderingManager *rendering_manager = nullptr;
  PlatformManager *platform_manager = nullptr;
  Core::UserFeedback::IFeedbackSink *feedback_sink = nullptr;
  std::optional<Services::StoragePaths> storage_paths_override;
  bool enable_visual_disk_cache = true;
};

/**
 * Factory for creating UI components and controllers.
 * Extracted from Application to separate construction logic.
 */
class UIFactory {
public:
  static UIComponentContainer create(const UIFactoryContext &ctx);
};

} // namespace MapEditor
