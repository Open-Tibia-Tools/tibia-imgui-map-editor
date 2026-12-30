#include "UIFactory.h"

#include "Application/AppStateManager.h"
#include "Application/Coordination/MapBrushFeedbackCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/PlatformManager.h"
#include "Application/ZoneSystemSetup.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Controllers/ReplaceController.h"
#include "Controllers/SearchController.h"
#include "Controllers/StartupController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/ICanvasModeService.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MenuBar.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ClipboardService.h"
#include "Services/ConfigService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/RecentLocationsService.h"
#include "Services/SettingsRegistry.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include "UI/Map/MapPanel.h"
#include "UI/Panels/BrushSettingsPanel.h"
#include "UI/Panels/SearchResultsPanel.h"
#include "UI/Ribbon/Panels/BrushesPanel.h"
#include "UI/Ribbon/Panels/EditPanel.h"
#include "UI/Ribbon/Panels/FilePanel.h"
#include "UI/Ribbon/Panels/PalettesPanel.h"
#include "UI/Ribbon/Panels/SelectionPanel.h"
#include "UI/Ribbon/Panels/ThemePanel.h"
#include "UI/Ribbon/Panels/ViewPanel.h"
#include "UI/Ribbon/RibbonController.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include <memory>
#include <optional>
#include <utility>

namespace MapEditor {

UIComponentContainer::UIComponentContainer() = default;
UIComponentContainer::~UIComponentContainer() = default;
UIComponentContainer::UIComponentContainer(UIComponentContainer &&) noexcept =
    default;
UIComponentContainer &
UIComponentContainer::operator=(UIComponentContainer &&) noexcept = default;

void UIComponentContainer::releaseGpuResources() noexcept {
  if (icon_texture_cache) {
    icon_texture_cache->clear();
  }
  if (map_panel) {
    map_panel->releaseGpuResources();
  }
  if (minimap_window) {
    minimap_window->releaseGpuResources();
  }
  if (ingame_box_window) {
    ingame_box_window->releaseGpuResources();
  }
}

void UIComponentContainer::cancelPendingFileDialogs() noexcept {
  if (map_operations) {
    map_operations->cancelPendingDialogs();
  }
  if (startup_controller) {
    startup_controller->cancelPendingDialogs();
  }
}

namespace {

void createWorkspaceViewsAndControllers(const UIFactoryContext &ctx,
                                        UIComponentContainer &components) {
  auto &settings = ctx.settings_registry;
  auto &view_settings = settings.getViewSettings();
  auto &selection_settings = settings.getSelectionSettings();
  auto &hotkey_registry = settings.getHotkeyRegistry();
  auto &app_settings = settings.getAppSettings();
  auto &config = settings.getConfig();
  auto &version_registry = settings.getVersionRegistry();
  const auto *technical_items = &settings.getTechnicalItems();

  auto &brush_controller = ctx.brush_system.getController();
  auto &brush_registry = ctx.brush_system.getRegistry();
  auto *file_dialog_service =
      ctx.platform_manager ? &ctx.platform_manager->getFileDialogService()
                           : nullptr;
  const Services::StoragePaths storage_paths =
      ctx.storage_paths_override
          ? *ctx.storage_paths_override
          : (ctx.platform_manager ? ctx.platform_manager->getStoragePaths()
                                  : Services::StoragePaths{});

  components.startup_dialog = std::make_unique<UI::StartupDialog>();
  components.startup_dialog->initialize(&version_registry, &config);

  auto *gpu_device =
      ctx.rendering_manager ? ctx.rendering_manager->getGpuDevice() : nullptr;
  auto *pipeline_cache = ctx.rendering_manager
                             ? ctx.rendering_manager->getPipelineCache()
                             : nullptr;
  auto *staging_ring =
      ctx.rendering_manager ? ctx.rendering_manager->getStagingRing() : nullptr;
  auto *frame_ctx = ctx.rendering_manager
                        ? ctx.rendering_manager->getFrameContext()
                        : nullptr;
  const bool gpu_ready =
      ctx.rendering_manager && ctx.rendering_manager->isGpuInitialized();

  components.map_panel = std::make_unique<UI::MapPanel>(
      std::make_unique<Presentation::OverlayManager>());
  components.map_panel->setViewSettings(view_settings);
  components.map_panel->setTechnicalItemRegistry(technical_items);
  if (gpu_ready) {
    components.map_panel->setGpuContext(gpu_device, pipeline_cache,
                                        staging_ring, frame_ctx);
  }

  components.ingame_box_window = std::make_unique<UI::IngameBoxWindow>();
  components.ingame_box_window->setAppSettings(
      &app_settings, [app = &app_settings, cfg = &config]() {
        app->saveToConfig(*cfg);
        cfg->save();
      });
  if (gpu_ready) {
    components.ingame_box_window->setGpuContext(gpu_device, pipeline_cache,
                                                staging_ring, frame_ctx);
  }
  components.minimap_window = std::make_unique<UI::MinimapWindow>();
  components.minimap_window->setFileDialogService(file_dialog_service);
  if (gpu_ready) {
    components.minimap_window->setGpuContext(gpu_device, pipeline_cache,
                                             staging_ring, frame_ctx);
  }
  components.browse_tile_window = std::make_unique<UI::BrowseTileWindow>();

  auto &brush_settings = ctx.brush_system.getSettingsService();
  brush_settings.addSettingsChangedListener(
      [&brush_settings, &selection_settings,
       last_auto_border = brush_settings.getAutoBorder()]() mutable {
        const bool cur = brush_settings.getAutoBorder();
        if (cur != last_auto_border) {
          last_auto_border = cur;
          selection_settings.border_is_ground = cur;
        }
      });

  components.icon_texture_cache = std::make_unique<UI::IconTextureCache>();
  components.icon_texture_cache->loadAll("assets/png", gpu_device,
                                         storage_paths);
  components.brush_settings_panel =
      std::make_unique<UI::Panels::BrushSettingsPanel>(
          &ctx.brush_system.getSettingsService(), &brush_controller,
          &brush_registry, components.icon_texture_cache.get());
  components.brush_settings_panel->setModeCoordinator(&ctx.mode_coordinator);

  components.hotkey_controller = std::make_unique<AppLogic::HotkeyController>(
      hotkey_registry, view_settings, components.map_panel.get(),
      *components.ingame_box_window, ctx.tab_manager);
  components.hotkey_controller->setBrushController(&brush_controller);
  components.hotkey_controller->setModeCoordinator(&ctx.mode_coordinator);
  components.hotkey_controller->setSelectionSettings(&selection_settings);

  components.menu_bar = std::make_unique<Presentation::MenuBar>(
      view_settings, selection_settings, components.map_panel.get(),
      &ctx.tab_manager);
  components.menu_bar->setAppSettings(&app_settings);
  components.menu_bar->setBrushSettingsService(
      &ctx.brush_system.getSettingsService());
  components.menu_bar->setHotkeyRegistry(&hotkey_registry);
  components.menu_bar->setThemePtr(&app_settings.theme);
  components.menu_bar->setFeedbackSink(ctx.feedback_sink);

  components.input_controller = std::make_unique<Controllers::MapInputController>(
      selection_settings, nullptr,
      std::make_unique<AppLogic::MapBrushFeedbackCoordinator>());
  components.input_controller->setBrushController(&brush_controller);
  components.input_controller->setModeCoordinator(&ctx.mode_coordinator);
  components.input_controller->setViewSettings(&view_settings);
  components.input_controller->setBrushSystem(&ctx.brush_system);

  components.search_controller =
      std::make_unique<Controllers::SearchController>();
  components.replace_controller =
      std::make_unique<Controllers::ReplaceController>(
          Controllers::ReplaceSessionResolver{}, std::nullopt, std::nullopt,
          ctx.enable_visual_disk_cache, storage_paths);
  components.replace_controller->setFeedbackSink(ctx.feedback_sink);
  components.search_results_panel =
      std::make_unique<UI::Panels::SearchResultsPanel>();

  components.map_panel->setInputController(components.input_controller.get());
  components.map_panel->setSelectionSettings(&selection_settings);
  components.map_panel->setHighlightSettings(&app_settings.highlight);
  components.map_panel->setBrushController(&brush_controller);
  components.map_panel->setModeCoordinator(&ctx.mode_coordinator);

  components.clipboard_service = std::make_unique<Services::ClipboardService>(
      ctx.tab_manager.getCopyBuffer());
}

void createOperationsAndRibbon(const UIFactoryContext &ctx,
                               UIComponentContainer &components) {
  auto &settings = ctx.settings_registry;
  auto &view_settings = settings.getViewSettings();
  auto &selection_settings = settings.getSelectionSettings();
  auto &hotkey_registry = settings.getHotkeyRegistry();
  auto &app_settings = settings.getAppSettings();
  auto &config = settings.getConfig();
  auto &version_registry = settings.getVersionRegistry();
  auto &recent_locations = settings.getRecentLocations();
  const auto *technical_items = &settings.getTechnicalItems();

  auto &brush_controller = ctx.brush_system.getController();
  auto &brush_registry = ctx.brush_system.getRegistry();
  auto &tileset_service = ctx.brush_system.getTilesetService();
  auto *file_dialog_service =
      ctx.platform_manager ? &ctx.platform_manager->getFileDialogService()
                           : nullptr;
  auto *system_launcher =
      ctx.platform_manager ? &ctx.platform_manager->getSystemLauncher()
                           : nullptr;
  const Services::StoragePaths storage_paths =
      ctx.storage_paths_override
          ? *ctx.storage_paths_override
          : (ctx.platform_manager ? ctx.platform_manager->getStoragePaths()
                                  : Services::StoragePaths{});

  auto zone_systems = AppLogic::createDefaultZoneSystems();
  components.zone_codecs = std::move(zone_systems.codecs);
  components.zone_tools = std::move(zone_systems.tools);
  components.zone_panels = std::move(zone_systems.panels);
  brush_controller.setZoneToolRegistry(components.zone_tools.get());

  components.map_operations = std::make_unique<AppLogic::MapOperationHandler>(
      config, version_registry, recent_locations, ctx.tab_manager,
      brush_registry, tileset_service, ctx.operation_coordinator);
  components.map_operations->setZoneCodecRegistry(components.zone_codecs.get());
  components.map_operations->setFileDialogService(file_dialog_service);
  components.map_operations->setFeedbackSink(ctx.feedback_sink);
  components.map_operations->setAppSettings(&app_settings);
  components.map_operations->setStoragePaths(storage_paths);

  components.startup_controller = std::make_unique<AppLogic::StartupController>(
      *components.startup_dialog, *components.map_operations, config,
      version_registry, recent_locations, ctx.state_manager);
  components.startup_controller->setFileDialogService(file_dialog_service);
  components.startup_controller->setSystemLauncher(system_launcher);
  components.startup_controller->setFeedbackSink(ctx.feedback_sink);
  components.map_operations->setStartupLoadErrorCallback(
      [sc = components.startup_controller.get()](std::string_view err) {
        if (sc) {
          sc->reportLoadError(err);
        }
      });

  components.palette_window_manager =
      std::make_unique<UI::PaletteWindowManager>();
  components.palette_window_manager->setTechnicalItemRegistry(technical_items);
  components.palette_window_manager->setZonePanelRegistry(
      components.zone_panels.get());
  components.palette_window_manager->setAppSettings(
      &app_settings, [app = &app_settings, cfg = &config]() {
        app->saveToConfig(*cfg);
        cfg->save();
      });
  components.palette_window_manager->setBrushRegistry(&brush_registry);
  components.palette_window_manager->setModeCoordinator(&ctx.mode_coordinator);
  components.palette_window_manager->setFeedbackSink(ctx.feedback_sink);
  components.menu_bar->setPaletteDependencies(
      components.palette_window_manager.get(),
      &tileset_service.getPaletteRegistry());
  components.menu_bar->loadBundledMenuBar(storage_paths);

  components.ribbon_controller =
      std::make_unique<UI::Ribbon::RibbonController>();

  auto file_panel = std::make_unique<UI::Ribbon::FilePanel>();
  components.file_panel_ptr = file_panel.get();

  auto edit_panel = std::make_unique<UI::Ribbon::EditPanel>(&ctx.tab_manager);
  components.edit_panel_ptr = edit_panel.get();
  auto view_panel = std::make_unique<UI::Ribbon::ViewPanel>(
      view_settings, components.map_panel.get(), &selection_settings);

  auto theme_panel = std::make_unique<UI::Ribbon::ThemePanel>();
  theme_panel->setThemePtr(&app_settings.theme);

  auto selection_panel = std::make_unique<UI::Ribbon::SelectionPanel>(
      selection_settings, &ctx.tab_manager, &view_settings);
  auto brushes_panel = std::make_unique<UI::Ribbon::BrushesPanel>(
      &brush_controller, components.palette_window_manager.get(),
      &hotkey_registry, &ctx.mode_coordinator);
  auto palettes_panel = std::make_unique<UI::Ribbon::PalettesPanel>(
      components.palette_window_manager.get(),
      tileset_service.getPaletteRegistry(), &app_settings);

  components.ribbon_controller->AddPanel(std::move(file_panel));
  components.ribbon_controller->AddPanel(std::move(edit_panel));
  components.ribbon_controller->AddPanel(std::move(view_panel));
  components.ribbon_controller->AddPanel(std::move(theme_panel));
  components.ribbon_controller->AddPanel(std::move(selection_panel));
  components.ribbon_controller->AddPanel(std::move(brushes_panel));
  components.ribbon_controller->AddPanel(std::move(palettes_panel));
}

void createMainWindowAndWorkspaceController(const UIFactoryContext &ctx,
                                            UIComponentContainer &components) {
  auto &settings = ctx.settings_registry;
  auto &brush_controller = ctx.brush_system.getController();
  auto &brush_registry = ctx.brush_system.getRegistry();

  components.main_window = std::make_unique<Presentation::MainWindow>(
      settings.getViewSettings(), *components.map_panel,
      *components.ingame_box_window, *components.menu_bar, &ctx.tab_manager);
  components.main_window->setClipboardService(
      components.clipboard_service.get());
  components.main_window->setBrushController(&brush_controller);
  components.main_window->setSelectionSettings(
      &settings.getSelectionSettings());
  components.main_window->setTechnicalItemRegistry(
      &settings.getTechnicalItems());
  components.main_window->setBrushRegistry(&brush_registry);

  auto *input_ctrl = components.input_controller.get();
  Presentation::WorkspaceController::SessionHooks workspace_hooks{
      .on_client_data_changed =
          [input_ctrl](Services::ClientDataService *data) {
            input_ctrl->setClientDataService(data);
          },
      .on_sprite_manager_changed =
          [input_ctrl](Services::SpriteManager *sprites) {
            input_ctrl->setSpriteManager(sprites);
          },
  };
  components.workspace_controller =
      std::make_unique<Presentation::WorkspaceController>(
          *components.map_panel, *components.minimap_window,
          *components.browse_tile_window,
          components.palette_window_manager.get(), brush_controller,
          ctx.mode_coordinator, std::move(workspace_hooks));
}

} // namespace

UIComponentContainer UIFactory::create(const UIFactoryContext &ctx) {
  UIComponentContainer components;
  createWorkspaceViewsAndControllers(ctx, components);
  createOperationsAndRibbon(ctx, components);
  createMainWindowAndWorkspaceController(ctx, components);
  return components;
}

} // namespace MapEditor
