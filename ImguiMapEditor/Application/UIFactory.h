#pragma once

#include "Application/UIComponentContainer.h"
#include "Services/StoragePaths.h"
#include <memory>

// Forward declarations
namespace MapEditor {
class AppStateManager;
namespace Services {
struct ViewSettings;
struct AppSettings;
class HotkeyRegistry;
class ConfigService;
class ClientVersionRegistry;
class RecentLocationsService;
class TechnicalItemRegistry;
class TilesetService;
} // namespace Services
namespace Domain {
struct SelectionSettings;
}
namespace AppLogic {
class MapTabManager;
} // namespace AppLogic
namespace Core {
class ICanvasModeService;
class IFileDialogService;
class ISystemLauncher;
} // namespace Core
namespace Brushes {
class BrushController;
class BrushRegistry;
class BrushSystem;
} // namespace Brushes
namespace Rendering {
class RenderingManager;
} // namespace Rendering
} // namespace MapEditor

namespace MapEditor {

struct UIFactoryContext {
  Services::ViewSettings &view_settings;
  Domain::SelectionSettings &selection_settings;
  Services::HotkeyRegistry &hotkey_registry;
  Services::AppSettings &app_settings;
  Services::ConfigService &config;
  Services::ClientVersionRegistry &version_registry;
  Services::RecentLocationsService &recent_locations;
  AppLogic::MapTabManager &tab_manager;
  Core::ICanvasModeService &mode_coordinator;
  AppStateManager &state_manager;
  Brushes::BrushSystem &brush_system;
  Brushes::BrushController &brush_controller;
  Brushes::BrushRegistry &brush_registry;
  Services::TilesetService &tileset_service; // For palette/tileset UI access
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  Rendering::RenderingManager *rendering_manager = nullptr;
  Core::IFileDialogService *file_dialog_service = nullptr;
  Core::ISystemLauncher *system_launcher = nullptr;
  Services::StoragePaths storage_paths{};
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
