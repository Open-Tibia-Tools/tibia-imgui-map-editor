#include "UIFactory.h"

#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/ZoneSystemSetup.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Controllers/ReplaceController.h"
#include "Controllers/SearchController.h"
#include "Controllers/StartupController.h"
#include "Controllers/WorkspaceController.h"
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
#include <utility>

namespace MapEditor {

namespace {

void createWorkspaceViewsAndControllers(const UIFactoryContext &ctx,
                                        UIComponentContainer &components) {
  components.startup_dialog = std::make_unique<UI::StartupDialog>();
  components.startup_dialog->initialize(&ctx.version_registry, &ctx.config);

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
  components.map_panel->setViewSettings(ctx.view_settings);
  components.map_panel->setTechnicalItemRegistry(ctx.technical_items);
  if (!ctx.shader_directory.empty()) {
    components.map_panel->setShaderDirectory(ctx.shader_directory);
  }
  if (gpu_ready) {
    components.map_panel->setGpuContext(gpu_device, pipeline_cache,
                                        staging_ring, frame_ctx);
  }

  components.ingame_box_window = std::make_unique<UI::IngameBoxWindow>();
  components.ingame_box_window->setAppSettings(
      &ctx.app_settings, [app = &ctx.app_settings, cfg = &ctx.config]() {
        app->saveToConfig(*cfg);
        cfg->save();
      });
  if (gpu_ready) {
    components.ingame_box_window->setGpuContext(gpu_device, pipeline_cache,
                                                staging_ring, frame_ctx);
  }
  components.minimap_window = std::make_unique<UI::MinimapWindow>();
  components.minimap_window->setNotificationSink(&ctx.notification_sink);
  components.minimap_window->setFileDialogService(ctx.file_dialog_service);
  if (!ctx.shader_directory.empty()) {
    components.minimap_window->setShaderDirectory(ctx.shader_directory);
  }
  if (gpu_ready) {
    components.minimap_window->setGpuContext(gpu_device, pipeline_cache,
                                             staging_ring, frame_ctx);
  }
  components.browse_tile_window = std::make_unique<UI::BrowseTileWindow>();

  auto &brush_settings = ctx.brush_system.getSettingsService();
  brush_settings.addSettingsChangedListener(
      [&brush_settings, &selection_settings = ctx.selection_settings,
       last_auto_border = brush_settings.getAutoBorder()]() mutable {
        const bool cur = brush_settings.getAutoBorder();
        if (cur != last_auto_border) {
          last_auto_border = cur;
          selection_settings.border_is_ground = cur;
        }
      });

  components.icon_texture_cache = std::make_unique<UI::IconTextureCache>();
  components.icon_texture_cache->loadAll("assets/png", gpu_device);
  components.brush_settings_panel =
      std::make_unique<UI::Panels::BrushSettingsPanel>(
          &ctx.brush_system.getSettingsService(), &ctx.brush_controller,
          &ctx.brush_registry, components.icon_texture_cache.get());
  components.brush_settings_panel->setModeCoordinator(&ctx.mode_coordinator);

  components.hotkey_controller = std::make_unique<AppLogic::HotkeyController>(
      ctx.hotkey_registry, ctx.view_settings, components.map_panel.get(),
      *components.ingame_box_window, ctx.tab_manager);
  components.hotkey_controller->setBrushController(&ctx.brush_controller);
  components.hotkey_controller->setModeCoordinator(&ctx.mode_coordinator);
  components.hotkey_controller->setSelectionSettings(&ctx.selection_settings);

  components.menu_bar = std::make_unique<Presentation::MenuBar>(
      ctx.view_settings, ctx.selection_settings, components.map_panel.get(),
      &ctx.tab_manager);
  components.menu_bar->setAppSettings(&ctx.app_settings);
  components.menu_bar->setBrushSettingsService(
      &ctx.brush_system.getSettingsService());
  components.menu_bar->setHotkeyRegistry(&ctx.hotkey_registry);
  components.menu_bar->setThemePtr(&ctx.app_settings.theme);

  components.input_controller = std::make_unique<Controllers::MapInputController>(
      ctx.selection_settings, nullptr);
  components.input_controller->setBrushController(&ctx.brush_controller);
  components.input_controller->setModeCoordinator(&ctx.mode_coordinator);
  components.input_controller->setViewSettings(&ctx.view_settings);
  components.input_controller->setBrushSystem(&ctx.brush_system);

  components.search_controller =
      std::make_unique<Controllers::SearchController>();
  components.replace_controller =
      std::make_unique<Controllers::ReplaceController>(
          Controllers::ReplaceSessionResolver{}, &ctx.notification_sink);
  components.search_results_panel =
      std::make_unique<UI::Panels::SearchResultsPanel>();

  components.map_panel->setInputController(components.input_controller.get());
  components.map_panel->setSelectionSettings(&ctx.selection_settings);
  components.map_panel->setHighlightSettings(&ctx.app_settings.highlight);
  components.map_panel->setBrushController(&ctx.brush_controller);
  components.map_panel->setModeCoordinator(&ctx.mode_coordinator);
  components.map_panel->setNotificationSink(&ctx.notification_sink);

  components.clipboard_service = std::make_unique<Services::ClipboardService>(
      ctx.tab_manager.getCopyBuffer());
}

void createOperationsAndRibbon(const UIFactoryContext &ctx,
                               UIComponentContainer &components) {
  auto zone_systems = AppLogic::createDefaultZoneSystems();
  components.zone_codecs = std::move(zone_systems.codecs);
  components.zone_tools = std::move(zone_systems.tools);
  components.zone_panels = std::move(zone_systems.panels);
  ctx.brush_controller.setZoneToolRegistry(components.zone_tools.get());

  components.map_operations = std::make_unique<AppLogic::MapOperationHandler>(
      ctx.config, ctx.version_registry, ctx.recent_locations, ctx.view_settings,
      ctx.tab_manager, ctx.brush_registry, ctx.tileset_service);
  components.map_operations->setZoneCodecRegistry(components.zone_codecs.get());
  components.map_operations->setFileDialogService(ctx.file_dialog_service);

  components.startup_controller = std::make_unique<AppLogic::StartupController>(
      *components.startup_dialog, *components.map_operations, ctx.config,
      ctx.version_registry, ctx.recent_locations, ctx.state_manager);
  components.startup_controller->setFileDialogService(ctx.file_dialog_service);
  components.startup_controller->setSystemLauncher(ctx.system_launcher);

  components.palette_window_manager =
      std::make_unique<UI::PaletteWindowManager>();
  components.palette_window_manager->setTechnicalItemRegistry(
      ctx.technical_items);
  components.palette_window_manager->setZonePanelRegistry(
      components.zone_panels.get());
  components.palette_window_manager->setAppSettings(
      &ctx.app_settings, [app = &ctx.app_settings, cfg = &ctx.config]() {
        app->saveToConfig(*cfg);
        cfg->save();
      });
  components.palette_window_manager->setBrushRegistry(&ctx.brush_registry);
  components.palette_window_manager->setModeCoordinator(&ctx.mode_coordinator);
  components.menu_bar->setPaletteDependencies(
      components.palette_window_manager.get(),
      &ctx.tileset_service.getPaletteRegistry());
  components.menu_bar->loadBundledMenuBar();

  components.ribbon_controller =
      std::make_unique<UI::Ribbon::RibbonController>();

  auto file_panel = std::make_unique<UI::Ribbon::FilePanel>();
  components.file_panel_ptr = file_panel.get();

  auto edit_panel = std::make_unique<UI::Ribbon::EditPanel>(&ctx.tab_manager);
  components.edit_panel_ptr = edit_panel.get();
  auto view_panel = std::make_unique<UI::Ribbon::ViewPanel>(
      ctx.view_settings, components.map_panel.get(), &ctx.selection_settings);

  auto theme_panel = std::make_unique<UI::Ribbon::ThemePanel>();
  components.theme_panel_ptr = theme_panel.get();
  components.theme_panel_ptr->setThemePtr(&ctx.app_settings.theme);

  auto selection_panel = std::make_unique<UI::Ribbon::SelectionPanel>(
      ctx.selection_settings, &ctx.tab_manager, &ctx.view_settings);
  auto brushes_panel = std::make_unique<UI::Ribbon::BrushesPanel>(
      &ctx.brush_controller, components.palette_window_manager.get(),
      &ctx.hotkey_registry, &ctx.mode_coordinator);
  auto palettes_panel = std::make_unique<UI::Ribbon::PalettesPanel>(
      components.palette_window_manager.get(),
      ctx.tileset_service.getPaletteRegistry(), &ctx.app_settings);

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
  components.main_window = std::make_unique<Presentation::MainWindow>(
      ctx.view_settings, *components.map_panel, *components.ingame_box_window,
      *components.menu_bar, &ctx.tab_manager);
  components.main_window->setClipboardService(
      components.clipboard_service.get());
  components.main_window->setBrushController(&ctx.brush_controller);
  components.main_window->setSelectionSettings(&ctx.selection_settings);
  components.main_window->setTechnicalItemRegistry(ctx.technical_items);
  components.main_window->setBrushRegistry(&ctx.brush_registry);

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
          components.palette_window_manager.get(), ctx.brush_controller,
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
