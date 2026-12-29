#include "Application/CallbackMediator.h"

#include <spdlog/spdlog.h>

#include "Application/DialogCallbackWiring.h"
#include "Application/MapCallbackWiring.h"
#include "Application/MapTabManager.h"
#include "Application/PropertiesWiring.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Application/UiCallbackWiring.h"

namespace MapEditor {

namespace {

SearchMediator::Context
makeSearchMediatorContext(const CallbackMediator::Context &ctx) noexcept {
  return SearchMediator::Context{
      .tab_manager = ctx.tab_manager,
      .version_manager = ctx.version_manager,
      .app_settings = ctx.app_settings,
      .settings_registry = ctx.settings_registry,
      .brush_system = ctx.brush_system,
      .mode_coordinator = ctx.mode_coordinator,
      .map_panel = ctx.map_panel,
      .palette_window_manager = ctx.palette_window_manager,
      .dialogs = ctx.dialogs,
      .menu_bar = ctx.menu_bar,
      .hotkey = ctx.hotkey,
      .workspace_controller = ctx.workspace_controller,
      .search_controller = ctx.search_controller,
      .search_results_panel = ctx.search_results_panel,
      .find_item_dialog = ctx.find_item_dialog,
      .search_clear_confirm = ctx.search_clear_confirm,
      .search_clear_controller = ctx.search_clear_controller,
  };
}

PropertiesWiring::Context
makePropertiesWiringContext(const CallbackMediator::Context &ctx) noexcept {
  return PropertiesWiring::Context{
      .tab_manager = ctx.tab_manager,
      .version_manager = ctx.version_manager,
      .app_settings = ctx.app_settings,
      .view_settings = ctx.view_settings,
      .selection_settings = ctx.selection_settings,
      .brush_system = ctx.brush_system,
      .brush_controller = ctx.brush_controller,
      .mode_coordinator = ctx.mode_coordinator,
      .map_panel = ctx.map_panel,
      .browse_tile = ctx.browse_tile,
      .palette_window_manager = ctx.palette_window_manager,
      .input_controller = ctx.input_controller,
      .hotkey = ctx.hotkey,
      .search_controller = ctx.search_controller,
      .workspace_controller = ctx.workspace_controller,
      .dialogs = ctx.dialogs,
      .clipboard = ctx.clipboard,
      .technical_items = ctx.technical_items,
  };
}

DialogCallbackWiring::Context
makeDialogWiringContext(const CallbackMediator::Context &ctx) noexcept {
  return DialogCallbackWiring::Context{
      .tab_manager = ctx.tab_manager,
      .version_manager = ctx.version_manager,
      .app_settings = ctx.app_settings,
      .config = ctx.config,
      .versions = ctx.versions,
      .rendering_manager = ctx.rendering_manager,
      .map_panel = ctx.map_panel,
      .ingame_box = ctx.ingame_box,
      .map_operations = ctx.map_operations,
      .workspace_controller = ctx.workspace_controller,
      .dialogs = ctx.dialogs,
      .export_minimap = ctx.export_minimap,
      .preferences = ctx.preferences,
      .map_properties = ctx.map_properties,
      .map_properties_controller = ctx.map_properties_controller,
      .set_outfit = ctx.set_outfit,
  };
}

MapCallbackWiring::NewMapContext
makeNewMapContext(const CallbackMediator::Context &ctx) noexcept {
  return MapCallbackWiring::NewMapContext{
      .tab_manager = ctx.tab_manager,
      .map_operations = ctx.map_operations,
      .version_manager = ctx.version_manager,
  };
}

MapCallbackWiring::CloseTabContext
makeCloseTabContext(const CallbackMediator::Context &ctx) {
  return MapCallbackWiring::CloseTabContext{
      .tab_manager = ctx.tab_manager,
      .map_operations = ctx.map_operations,
      .unsaved_modal = ctx.unsaved_modal,
      .request_close_tab = ctx.request_close_tab,
      .on_close_properties_dialogs =
          [dialogs = ctx.dialogs]() { PropertiesWiring::cancelAll(dialogs); },
  };
}

MapCallbackWiring::Context
makeMapWiringContext(const CallbackMediator::Context &ctx,
                     const DialogCallbackWiring::Context &dialog_ctx,
                     const SearchMediator::Context &search_ctx) {
  return MapCallbackWiring::Context{
      .version_manager = ctx.version_manager,
      .tab_manager = ctx.tab_manager,
      .view_settings = ctx.view_settings,
      .selection_settings = ctx.selection_settings,
      .brush_system = ctx.brush_system,
      .rendering_manager = ctx.rendering_manager,
      .map_panel = ctx.map_panel,
      .minimap = ctx.minimap,
      .ingame_box = ctx.ingame_box,
      .browse_tile = ctx.browse_tile,
      .palette_window_manager = ctx.palette_window_manager,
      .main_window = ctx.main_window,
      .input_controller = ctx.input_controller,
      .map_operations = ctx.map_operations,
      .brush_controller = ctx.brush_controller,
      .mode_coordinator = ctx.mode_coordinator,
      .unsaved_modal = ctx.unsaved_modal,
      .request_close_tab = ctx.request_close_tab,
      .on_close_properties_dialogs =
          [dialogs = ctx.dialogs]() { PropertiesWiring::cancelAll(dialogs); },
      .on_tab_session_switched =
          [search_ctx, dialog_ctx, replace_mediator = ctx.replace_mediator](
              AppLogic::EditorSession *session) {
            SearchMediator::onTabChanged(search_ctx, session);
            if (replace_mediator) {
              replace_mediator->onTabChanged(session);
            }
            DialogCallbackWiring::bindParityValidatorSession(dialog_ctx,
                                                             session);
          },
      .on_open_export_minimap =
          [dialog_ctx]() {
            DialogCallbackWiring::openExportMinimap(dialog_ctx);
          },
      .on_map_loaded = ctx.on_map_loaded,
  };
}

UiCallbackWiring::Context
makeUiWiringContext(const CallbackMediator::Context &ctx,
                    const DialogCallbackWiring::Context &dialog_ctx) {
  const auto new_map_ctx = makeNewMapContext(ctx);
  const auto close_ctx = makeCloseTabContext(ctx);
  return UiCallbackWiring::Context{
      .state_manager = ctx.state_manager,
      .version_manager = ctx.version_manager,
      .tab_manager = ctx.tab_manager,
      .recent = ctx.recent,
      .rendering_manager = ctx.rendering_manager,
      .map_panel = ctx.map_panel,
      .palette_window_manager = ctx.palette_window_manager,
      .menu_bar = ctx.menu_bar,
      .file_panel = ctx.file_panel,
      .hotkey = ctx.hotkey,
      .map_operations = ctx.map_operations,
      .dialogs = ctx.dialogs,
      .import_map = ctx.import_map,
      .import_monsters = ctx.import_monsters,
      .preferences = ctx.preferences,
      .spawn_validator = ctx.spawn_validator,
      .on_new_map =
          [new_map_ctx]() {
            MapCallbackWiring::createInstantUnnamedMap(new_map_ctx);
          },
      .on_close_active_tab =
          [close_ctx]() {
            if (close_ctx.tab_manager) {
              MapCallbackWiring::requestCloseTabWithUnsavedCheck(
                  close_ctx, close_ctx.tab_manager->getActiveTabIndex());
            }
          },
      .on_open_map_properties =
          [dialog_ctx]() {
            DialogCallbackWiring::openMapProperties(dialog_ctx);
          },
      .on_open_export_minimap =
          [dialog_ctx]() {
            DialogCallbackWiring::openExportMinimap(dialog_ctx);
          },
      .quit_callback = ctx.quit_callback,
      .change_version_callback = ctx.change_version_callback,
      .open_client_config_callback = ctx.open_client_config_callback,
      .trigger_invalid_items_cleanup = ctx.trigger_invalid_items_cleanup,
      .trigger_house_items_cleanup = ctx.trigger_house_items_cleanup,
      .trigger_invalid_zones_cleanup = ctx.trigger_invalid_zones_cleanup,
      .trigger_invalid_houses_cleanup = ctx.trigger_invalid_houses_cleanup,
      .trigger_borderize_map = ctx.trigger_borderize_map,
      .trigger_randomize_map = ctx.trigger_randomize_map,
  };
}

} // namespace

void CallbackMediator::closePropertiesDialogs(const Context &ctx) {
  PropertiesWiring::cancelAll(ctx.dialogs);
}

void CallbackMediator::requestCloseTabWithUnsavedCheck(const Context &ctx,
                                                       int index) {
  MapCallbackWiring::requestCloseTabWithUnsavedCheck(makeCloseTabContext(ctx),
                                                     index);
}

void CallbackMediator::wireAll(Context &ctx) {
  const auto dialog_ctx = makeDialogWiringContext(ctx);
  const auto search_ctx = makeSearchMediatorContext(ctx);

  DialogCallbackWiring::wire(dialog_ctx);
  MapCallbackWiring::wire(makeMapWiringContext(ctx, dialog_ctx, search_ctx));
  UiCallbackWiring::wire(makeUiWiringContext(ctx, dialog_ctx));
  PropertiesWiring::wire(makePropertiesWiringContext(ctx));
  SearchMediator::wire(search_ctx);
  spdlog::info("CallbackMediator: All callbacks wired");
}

} // namespace MapEditor
