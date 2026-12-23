#include "CallbackMediator.h"
#include "AppStateManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "ClientVersionManager.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Domain/Item.h"
#include "Controllers/SearchController.h"
#include "Core/Config.h"
#include "Domain/ClientVersionTypes.h"
#include "MapOperationHandler.h"
#include "MapTabManager.h"
#include "Platform/GlfwWindow.h"
#include "Platform/PlatformCallbackRouter.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MenuBar.h"
#include "Presentation/NotificationHelper.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/RecentLocationsService.h"
#include "Services/SecondaryClientData.h"
#include "Services/ViewSettings.h"
#include "UI/Dialogs/AdvancedSearchDialog.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/SpawnValidatorDialog.h"
#include "UI/Dialogs/Import/ImportMapDialog.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Dialogs/UnsavedChangesModal.h"
#include "UI/Map/MapPanel.h"
#include "UI/PreferencesDialog.h"
#include "UI/Ribbon/Panels/FilePanel.h"
#include "UI/Widgets/SearchResultsWidget.h"
#include <memory>
#include <vector>
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include <optional>
#include <nfd.hpp>
#include <format>
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor {

void createInstantUnnamedMap(const CallbackMediator::Context &ctx);
void openExportMinimapDialog(const CallbackMediator::Context &ctx);

void CallbackMediator::wireMapOperationCallbacks(Context &ctx) {
  if (!ctx.map_operations)
    return;

  ctx.map_operations->setClientVersionManager(ctx.version_manager);

  // Wire map loaded callback
  ctx.map_operations->setMapLoadedCallback([ctx](auto map, auto client_data,
                                                 auto sprite_manager,
                                                 const auto &center) {
    if (ctx.on_map_loaded) {
      ctx.on_map_loaded(std::move(map), std::move(client_data),
                        std::move(sprite_manager), center);
    }
  });

  // Wire notification callback
  ctx.map_operations->setNotificationCallback(
      [ctx](auto type, const std::string &message) {
        if (ctx.on_notification) {
          ctx.on_notification(static_cast<int>(type), message);
        }
      });
}

void CallbackMediator::wireMenuCallbacks(Context &ctx) {
  ctx.menu_bar->setNewMapCallback([ctx]() { createInstantUnnamedMap(ctx); });
  ctx.menu_bar->setOpenMapCallback(
      [ctx]() { ctx.map_operations->handleOpenMap(); });
  ctx.menu_bar->setOpenSecMapCallback([ctx]() {
    NFD::UniquePath outPath;
    if (NFD::PickFolder(outPath) == NFD_OKAY) {
      ctx.map_operations->handleOpenSecMapFromMenu(outPath.get());
    }
  });
  ctx.menu_bar->setSaveMapCallback(
      [ctx]() { ctx.map_operations->handleSaveMap(); });
  ctx.menu_bar->setSaveAsMapCallback(
      [ctx]() { ctx.map_operations->handleSaveAsMap(); });

  wireCloseMapLogic(ctx, [ctx](std::function<void()> cb) {
      ctx.menu_bar->setCloseMapCallback(cb);
  });

  ctx.menu_bar->setImportMapCallback([ctx]() { ctx.import_map->show(); });
  ctx.menu_bar->setImportMonstersCallback(
      [ctx]() { ctx.import_monsters->show(); });
  ctx.menu_bar->setExportMinimapCallback(
      [ctx]() { openExportMinimapDialog(ctx); });
  ctx.menu_bar->setClientConfigurationCallback([ctx]() {
    if (ctx.open_client_config_callback) {
      ctx.open_client_config_callback();
    }
  });
  ctx.menu_bar->setPreferencesCallback([ctx]() { ctx.preferences->show(); });
  ctx.menu_bar->setSwitchClientCallback(
      [ctx]() { ctx.change_version_callback(); });
  ctx.menu_bar->setCloseAllMapsCallback(
      [ctx]() { ctx.change_version_callback(); });

  ctx.menu_bar->setQuitCallback([ctx]() { ctx.quit_callback(); });

  // Recent files
  ctx.menu_bar->setRecentFilesService(ctx.recent);
  ctx.menu_bar->setOpenRecentCallback([ctx](const std::filesystem::path &path, uint32_t index) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
      ctx.map_operations->handleOpenSecMapFromMenu(path);
    } else if (ctx.state_manager &&
               ctx.state_manager->isInState(AppStateManager::State::Editor)) {
      ctx.map_operations->handleSecondMapOpen(path);
    } else {
      ctx.map_operations->handleOpenRecentMap(path, index);
    }
  });

  // Map menu: Edit Towns opens the unified Town palette (1:1 Redux)
  ctx.menu_bar->setEditTownsCallback([pwm = ctx.palette_window_manager]() {
    if (pwm) pwm->showOrFocusPalette("hardcoded:town");
  });

  ctx.menu_bar->setMapPropertiesCallback([ctx]() {
    auto *session = ctx.tab_manager->getActiveSession();
    if (session && session->getMap()) {
      ctx.map_properties->show(session->getMap());
    }
  });

  ctx.menu_bar->setValidateSpawnsCallback([ctx]() {
    auto *session = ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    if (session && session->getMap() && ctx.spawn_validator) {
      ctx.spawn_validator->open(true);
    }
  });

  // ID conversion callbacks
  ctx.menu_bar->setConvertToServerIdCallback([ctx]() {
    if (ctx.map_operations)
      ctx.map_operations->handleConvertToServerId();
  });
  ctx.menu_bar->setConvertToClientIdCallback([ctx]() {
    if (ctx.map_operations)
      ctx.map_operations->handleConvertToClientId();
  });

  // Search menu callbacks
  ctx.menu_bar->setFindItemsCallback(
      [ctx]() { if (ctx.advanced_search) ctx.advanced_search->open(); });

  ctx.menu_bar->setFindUniqueCallback(
      [ctx]() {
          if (ctx.search_controller) {
              ctx.search_controller->searchUniqueAsync();
              ctx.view_settings->show_search_results = true;
          }
      });

  ctx.menu_bar->setFindActionCallback(
      [ctx]() {
          if (ctx.search_controller) {
              ctx.search_controller->searchActionAsync();
              ctx.view_settings->show_search_results = true;
          }
      });

  ctx.menu_bar->setFindContainerCallback(
      [ctx]() {
          if (ctx.search_controller) {
              ctx.search_controller->searchContainerAsync();
              ctx.view_settings->show_search_results = true;
          }
      });

  ctx.menu_bar->setFindWriteableCallback(
      [ctx]() {
          if (ctx.search_controller) {
              ctx.search_controller->searchWriteableAsync();
              ctx.view_settings->show_search_results = true;
          }
      });

  if (ctx.palette_window_manager) {
    ctx.menu_bar->setNewPaletteCallback(
        [pwm = ctx.palette_window_manager]() { pwm->createNewPaletteWindow(); });
    ctx.palette_window_manager->setNavigationCallback(
        [mp = ctx.map_panel](const Domain::Position &pos) {
          if (mp) mp->setCameraCenter(pos.x, pos.y, pos.z);
        });
    ctx.palette_window_manager->setActiveHouseChangedCallback(
        [rm = ctx.rendering_manager](uint32_t houseId) {
          if (rm) rm->setCurrentHouseId(houseId);
        });
    ctx.palette_window_manager->setActiveZoneChangedCallback(
        [mp = ctx.map_panel](uint16_t zoneId) {
          if (mp) mp->setActiveZoneId(zoneId);
        });
    ctx.palette_window_manager->setMapModifiedCallback([ctx]() {
      if (ctx.tab_manager) {
        if (auto *session = ctx.tab_manager->getActiveSession()) {
          session->setModified(true);
        }
      }
      if (ctx.rendering_manager) {
        ctx.rendering_manager->invalidateCache();
      }
    });
    ctx.palette_window_manager->setInvalidateMapRenderCallback(
        [rm = ctx.rendering_manager]() {
          if (rm) rm->invalidateCache();
        });
    ctx.palette_window_manager->setNotifyCallback(
        [cb = ctx.on_notification](int type, const std::string &msg) {
          if (cb) cb(type, msg);
        });
    if (ctx.hotkey) {
      ctx.hotkey->setOpenHardcodedPaletteCallback(
          [pwm = ctx.palette_window_manager](std::string_view id) {
            pwm->showOrFocusPalette(id);
          });
    }
  }
}

void CallbackMediator::wireSecondaryClientCallbacks(Context &ctx) {
  ctx.preferences->setLoadSecondaryCallback(
      [ctx](const std::filesystem::path &folder_path) -> bool {
        auto secondary = std::make_unique<Services::SecondaryClientData>();
        auto result = secondary->loadFromFolder(folder_path, *ctx.versions);
        if (!result.success) {
          spdlog::error("Failed to load secondary client: {}", result.error);
          ctx.preferences->setSecondaryClientProvider(nullptr);
          return false;
        }
        if (ctx.config) {
          secondary->loadSettingsFromConfig(*ctx.config);
        }

        ctx.version_manager->setSecondaryClient(std::move(secondary));

        // Create provider lambda that queries ClientVersionManager for current
        // secondary client
        auto secondary_provider = [ctx]() -> Services::SecondaryClientData * {
          return ctx.version_manager->getSecondaryClient();
        };
        ctx.preferences->setSecondaryClientProvider(secondary_provider);

        if (ctx.version_manager->getSpriteManager()) {
          auto sprite_source_provider = [ctx]() -> IO::ISpriteSource * {
            auto *sec = ctx.version_manager->getSecondaryClient();
            return sec ? sec->getSpriteSource() : nullptr;
          };
          ctx.version_manager->getSpriteManager()
              ->setSecondarySpriteSourceProvider(sprite_source_provider);
        }

        if (ctx.rendering_manager && ctx.rendering_manager->getRenderer()) {
          ctx.rendering_manager->getRenderer()
              ->getTileRenderer()
              .setSecondaryClientProvider(secondary_provider);
          ctx.rendering_manager->invalidateCache();
        }

        spdlog::info("Secondary client v{} loaded: {} items",
                     result.client_version, result.item_count);
        Presentation::showSuccess(
            "Secondary client v" + std::to_string(result.client_version / 100) +
            "." + (result.client_version % 100 < 10 ? "0" : "") +
            std::to_string(result.client_version % 100) + " loaded (" +
            std::to_string(result.item_count) + " items)");
        return true;
      });

  ctx.preferences->setUnloadSecondaryCallback([ctx]() {
    if (ctx.version_manager->hasSecondaryClient()) {
      ctx.version_manager->clearSecondaryClient();

      // Clear providers by setting empty providers
      ctx.preferences->setSecondaryClientProvider(nullptr);

      if (ctx.version_manager->getSpriteManager()) {
        ctx.version_manager->getSpriteManager()
            ->setSecondarySpriteSourceProvider(nullptr);
      }
      if (ctx.rendering_manager && ctx.rendering_manager->getRenderer()) {
        ctx.rendering_manager->getRenderer()
            ->getTileRenderer()
            .setSecondaryClientProvider(nullptr);
        ctx.rendering_manager->invalidateCache();
      }

      spdlog::info("Secondary client unloaded");
      Presentation::showInfo("Secondary client unloaded", 2000);
    }
  });

  ctx.preferences->setToggleSecondaryCallback([ctx](bool active) {
    if (ctx.version_manager->hasSecondaryClient()) {
      ctx.version_manager->getSecondaryClient()->setActive(active);
      if (ctx.rendering_manager) {
        ctx.rendering_manager->invalidateCache();
      }
      spdlog::info("Secondary client {}", active ? "activated" : "deactivated");
    }
  });

  // Set up initial provider for secondary client (may be null initially)
  ctx.preferences->setSecondaryClientProvider(
      [ctx]() -> Services::SecondaryClientData * {
        return ctx.version_manager->getSecondaryClient();
      });
}

void CallbackMediator::wireRibbonCallbacks(Context &ctx) {
  if (ctx.browse_tile && ctx.brush_controller) {
    ctx.browse_tile->setSelectRawCallback([bc = ctx.brush_controller](uint16_t item_id) {
      auto *reg = const_cast<Brushes::BrushRegistry *>(bc->getBrushRegistry());
      if (reg && item_id != 0) {
        if (auto *raw = reg->getOrCreateRAWBrush(item_id)) {
          bc->setBrush(raw);
        }
      }
    });
    ctx.browse_tile->setCanSwitchDoorCallback(
        [bc = ctx.brush_controller](const Domain::Position &pos, const Domain::Item *item) {
          return bc->canSwitchDoorAt(pos, item);
        });
    ctx.browse_tile->setSwitchDoorCallback(
        [bc = ctx.brush_controller](const Domain::Position &pos, const Domain::Item *item) {
          return bc->switchDoorAt(pos, item);
        });
    ctx.browse_tile->setDoorOpenStateCallback(
        [bc = ctx.brush_controller](const Domain::Position &pos, const Domain::Item *item) {
          return bc->getDoorOpenStateAt(pos, item);
        });
  }

  if (ctx.file_panel) {
    ctx.file_panel->SetNewMapCallback(
        [ctx]() { createInstantUnnamedMap(ctx); });
    ctx.file_panel->SetOpenMapCallback(
        [ctx]() { ctx.map_operations->handleOpenMap(); });
    ctx.file_panel->SetSaveMapCallback(
        [ctx]() { ctx.map_operations->handleSaveMap(); });
    ctx.file_panel->SetSaveAsMapCallback(
        [ctx]() { ctx.map_operations->handleSaveAsMap(); });

    wireCloseMapLogic(ctx, [ctx](std::function<void()> cb) {
        ctx.file_panel->SetCloseMapCallback(cb);
    });

    // Check modified state for visual indicator
    ctx.file_panel->SetCheckModifiedCallback([ctx]() -> bool {
        if (!ctx.tab_manager) return false;
        auto* session = ctx.tab_manager->getActiveSession();
        return session && session->isModified();
    });

    // Check loading state
    ctx.file_panel->SetCheckLoadingCallback([ctx]() -> bool {
        return ctx.map_operations && ctx.map_operations->isLoading();
    });
  }
}

void CallbackMediator::wireCleanupCallbacks(Context &ctx) {
  ctx.menu_bar->setCleanInvalidItemsCallback([ctx]() {
    auto *session = ctx.tab_manager->getActiveSession();
    if (session && session->getMap() && ctx.version_manager->hasClientData()) {
      ctx.trigger_invalid_items_cleanup();
    }
  });

  ctx.menu_bar->setCleanHouseItemsCallback([ctx]() {
    auto *session = ctx.tab_manager->getActiveSession();
    if (session && session->getMap() && ctx.version_manager->hasClientData()) {
      ctx.trigger_house_items_cleanup();
    }
  });

  ctx.menu_bar->setCleanInvalidZonesCallback([ctx]() {
    auto *session = ctx.tab_manager->getActiveSession();
    if (session && session->getMap() && ctx.trigger_invalid_zones_cleanup) {
      ctx.trigger_invalid_zones_cleanup();
    }
  });

  ctx.menu_bar->setClearInvalidHousesCallback([ctx]() {
    auto *session = ctx.tab_manager->getActiveSession();
    if (session && session->getMap() && ctx.trigger_invalid_houses_cleanup) {
      ctx.trigger_invalid_houses_cleanup();
    }
  });

  ctx.menu_bar->setBorderizeMapCallback([ctx]() {
    auto *session = ctx.tab_manager->getActiveSession();
    if (session && session->getMap() && ctx.trigger_borderize_map) {
      ctx.trigger_borderize_map();
    }
  });

  ctx.menu_bar->setRandomizeMapCallback([ctx]() {
    auto *session = ctx.tab_manager->getActiveSession();
    if (session && session->getMap() && ctx.trigger_randomize_map) {
      ctx.trigger_randomize_map();
    }
  });
}

void CallbackMediator::wireSearchCallbacks(Context &ctx) {
  // Wire Ctrl+F to open Advanced Search dialog
  if (ctx.hotkey && ctx.advanced_search) {
    ctx.hotkey->setQuickSearchCallback(
        [as = ctx.advanced_search]() { as->open(); });
  }

  // Wire Ctrl+Shift+F to toggle Search Results Widget
  if (ctx.hotkey && ctx.view_settings) {
    ctx.hotkey->setAdvancedSearchCallback(
        [vs = ctx.view_settings]() { vs->show_search_results = !vs->show_search_results; });
  }

  // Wire SearchResultsWidget navigate callback
  if (ctx.search_results && ctx.map_panel) {
    ctx.search_results->setNavigateCallback(
        [mp = ctx.map_panel](const Domain::Position &pos) {
          mp->setCameraCenter(pos.x, pos.y, pos.z);
        });
  }

  // Wire SearchResultsWidget's Advanced Search button
  if (ctx.search_results && ctx.advanced_search) {
    ctx.search_results->setOpenAdvancedSearchCallback(
        [ads = ctx.advanced_search]() { ads->open(); });
  }
}

} // namespace MapEditor
