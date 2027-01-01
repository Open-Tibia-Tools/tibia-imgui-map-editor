#include "Application/UiCallbackWiring.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <system_error>

#include "Application/AppStateManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/DialogCallbackWiring.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/MapCallbackWiring.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/UIComponentContainer.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/StartupController.h"
#include "Domain/Position.h"
#include "Presentation/MenuBar.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/SettingsRegistry.h"
#include "UI/Dialogs/Import/ImportMapDialog.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include "UI/Dialogs/SpawnValidatorDialog.h"
#include "UI/Map/MapPanel.h"
#include "UI/PreferencesDialog.h"
#include "UI/Ribbon/Panels/FilePanel.h"
#include "UI/Windows/PaletteWindowManager.h"

namespace MapEditor {

namespace {

[[nodiscard]] bool hasActiveMap(const AppLogic::MapTabManager *tab_manager) {
  if (!tab_manager) {
    return false;
  }
  const auto *session = tab_manager->getActiveSession();
  return session && session->getMap();
}

void wireFileAndImportMenuCallbacks(const AppWiringContext &ctx) {
  auto *menu_bar = ctx.ui ? ctx.ui->menu_bar.get() : nullptr;
  if (!menu_bar) {
    return;
  }
  auto *ops = ctx.ui->map_operations.get();
  auto *dlgs = ctx.dialogs;

  menu_bar->setNewMapCallback(
      [ctx]() { MapCallbackWiring::createInstantUnnamedMap(ctx); });
  menu_bar->setOpenMapCallback([ops, cf = ctx.close_flow]() {
    if (cf && cf->isTabMutationFrozen()) {
      return;
    }
    if (ops) {
      ops->handleOpenMap();
    }
  });
  menu_bar->setOpenSecMapCallback([ops, cf = ctx.close_flow]() {
    if (cf && cf->isTabMutationFrozen()) {
      return;
    }
    if (ops) {
      ops->handleOpenSecMapBrowse();
    }
  });
  menu_bar->setSaveMapCallback([ops]() {
    if (ops) {
      ops->handleSaveMap();
    }
  });
  menu_bar->setSaveAsMapCallback([ops]() {
    if (ops) {
      ops->handleSaveAsMap();
    }
  });
  menu_bar->setCloseMapCallback(
      [tabs = ctx.tab_manager, cf = ctx.close_flow]() {
        if (tabs && cf) {
          cf->requestCloseTabByIndex(tabs->getActiveTabIndex());
        }
      });

  menu_bar->setImportMapCallback([dlgs]() {
    if (dlgs) {
      dlgs->import_map.show();
    }
  });
  menu_bar->setImportMonstersCallback([dlgs]() {
    if (dlgs) {
      dlgs->import_monsters.show();
    }
  });
  menu_bar->setExportMinimapCallback(
      [ctx]() { DialogCallbackWiring::openExportMinimap(ctx); });
  menu_bar->setClientConfigurationCallback(
      [sm = ctx.state_manager, vm = ctx.version_manager, dlgs]() {
        DialogCallbackWiring::openClientConfiguration(sm, vm, dlgs);
      });
  menu_bar->setPreferencesCallback([dlgs]() {
    if (dlgs) {
      dlgs->preferences.show();
    }
  });
  menu_bar->setSwitchClientCallback([cf = ctx.close_flow]() {
    if (cf) {
      cf->requestClientSwitch(std::nullopt);
    }
  });
  menu_bar->setCloseAllMapsCallback([cf = ctx.close_flow]() {
    if (cf) {
      cf->requestCloseAllMaps();
    }
  });
  menu_bar->setQuitCallback([cf = ctx.close_flow]() {
    if (cf) {
      cf->requestExit();
    }
  });

  menu_bar->setRecentFilesService(
      ctx.settings_registry ? &ctx.settings_registry->getRecentLocations()
                            : nullptr);
  menu_bar->setOpenRecentCallback(
      [ops, state_mgr = ctx.state_manager, cf = ctx.close_flow](
          const std::filesystem::path &path, uint32_t index) {
        if (!ops || (cf && cf->isTabMutationFrozen())) {
          return;
        }
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec)) {
          ops->handleOpenSecMapFromMenu(path);
        } else if (state_mgr &&
                   state_mgr->isInState(AppStateManager::State::Editor)) {
          ops->handleSecondMapOpen(path);
        } else {
          ops->handleOpenRecentMap(path, index);
        }
      });
}

void wireMapMenuCallbacks(const AppWiringContext &ctx) {
  auto *menu_bar = ctx.ui ? ctx.ui->menu_bar.get() : nullptr;
  if (!menu_bar) {
    return;
  }
  auto *ops = ctx.ui->map_operations.get();
  auto *dlgs = ctx.dialogs;

  menu_bar->setEditTownsCallback(
      [pwm = ctx.ui->palette_window_manager.get()]() {
        if (pwm) {
          pwm->showOrFocusPalette("hardcoded:town");
        }
      });
  menu_bar->setMapPropertiesCallback(
      [ctx]() { DialogCallbackWiring::openMapProperties(ctx); });
  menu_bar->setValidateSpawnsCallback([tabs = ctx.tab_manager, dlgs]() {
    if (hasActiveMap(tabs) && dlgs) {
      dlgs->spawn_validator_dialog.open(true);
    }
  });
  menu_bar->setRemoveUnreachableTilesCallback(
      [tabs = ctx.tab_manager, dlgs]() {
        if (!tabs || !dlgs) {
          return;
        }
        if (auto *session = tabs->getActiveSession();
            session && session->getMap()) {
          dlgs->remove_unreachable_controller.open(
              dlgs->remove_unreachable_dialog, session->getID());
        }
      });
  menu_bar->setParityValidatorCallback([dlgs]() {
    if (dlgs) {
      dlgs->map_parity_validator_controller.open();
    }
  });
  menu_bar->setConvertToServerIdCallback([ops]() {
    if (ops) {
      ops->handleConvertToServerId();
    }
  });
  menu_bar->setConvertToClientIdCallback([ops]() {
    if (ops) {
      ops->handleConvertToClientId();
    }
  });
}

void wirePaletteWindowCallbacks(const AppWiringContext &ctx) {
  auto *pwm = ctx.ui ? ctx.ui->palette_window_manager.get() : nullptr;
  if (!pwm) {
    return;
  }

  if (ctx.ui->menu_bar) {
    ctx.ui->menu_bar->setNewPaletteCallback(
        [pwm]() { pwm->createNewPaletteWindow(); });
  }
  pwm->setNavigationCallback(
      [mp = ctx.ui->map_panel.get()](const Domain::Position &pos) {
        if (mp) {
          mp->centerOnTile(pos);
        }
      });
  pwm->setActiveHouseChangedCallback(
      [rm = ctx.rendering_manager](uint32_t house_id) {
        if (rm) {
          rm->setCurrentHouseId(house_id);
        }
      });
  pwm->setActiveZoneChangedCallback(
      [mp = ctx.ui->map_panel.get()](uint16_t zone_id) {
        if (mp) {
          mp->setActiveZoneId(zone_id);
        }
      });
  pwm->setMapModifiedCallback(
      [tabs = ctx.tab_manager, rm = ctx.rendering_manager]() {
        if (tabs) {
          if (auto *session = tabs->getActiveSession()) {
            session->setModified(true);
            session->reconcileTrackedSearchResults();
          }
        }
        if (rm) {
          rm->invalidateCache();
        }
      });
  pwm->setInvalidateMapRenderCallback([rm = ctx.rendering_manager]() {
    if (rm) {
      rm->invalidateCache();
    }
  });
  if (ctx.ui->hotkey_controller) {
    ctx.ui->hotkey_controller->setOpenHardcodedPaletteCallback(
        [pwm](std::string_view id) { pwm->showOrFocusPalette(id); });
  }
}

void wireRibbonCallbacks(const AppWiringContext &ctx) {
  auto *file_panel = ctx.ui ? ctx.ui->file_panel_ptr : nullptr;
  if (!file_panel) {
    return;
  }
  auto *ops = ctx.ui->map_operations.get();

  file_panel->SetNewMapCallback(
      [ctx]() { MapCallbackWiring::createInstantUnnamedMap(ctx); });
  file_panel->SetOpenMapCallback([ops, cf = ctx.close_flow]() {
    if (cf && cf->isTabMutationFrozen()) {
      return;
    }
    if (ops) {
      ops->handleOpenMap();
    }
  });
  file_panel->SetSaveMapCallback([ops]() {
    if (ops) {
      ops->handleSaveMap();
    }
  });
  file_panel->SetSaveAsMapCallback([ops]() {
    if (ops) {
      ops->handleSaveAsMap();
    }
  });
  file_panel->SetCloseMapCallback(
      [tabs = ctx.tab_manager, cf = ctx.close_flow]() {
        if (tabs && cf) {
          cf->requestCloseTabByIndex(tabs->getActiveTabIndex());
        }
      });
  file_panel->SetCheckModifiedCallback([tabs = ctx.tab_manager]() -> bool {
    if (!tabs) {
      return false;
    }
    auto *session = tabs->getActiveSession();
    return session && session->isModified();
  });
  file_panel->SetCheckLoadingCallback(
      [oc = ctx.operation_coordinator]() -> bool {
        return oc && oc->isRunning();
      });
}

void wireStartupCallbacks(const AppWiringContext &ctx) {
  auto *startup = ctx.ui ? ctx.ui->startup_controller.get() : nullptr;
  if (!startup) {
    return;
  }
  startup->setPreferencesCallback([dlgs = ctx.dialogs]() {
    if (dlgs) {
      dlgs->preferences.show();
    }
  });
  startup->setClientConfigCallback(
      [sm = ctx.state_manager, vm = ctx.version_manager, dlgs = ctx.dialogs]() {
        DialogCallbackWiring::openClientConfiguration(sm, vm, dlgs);
      });
  startup->setExitCallback([cf = ctx.close_flow]() {
    if (cf) {
      cf->requestExit();
    }
  });
}

void wireCleanupCallbacks(const AppWiringContext &ctx) {
  auto *menu_bar = ctx.ui ? ctx.ui->menu_bar.get() : nullptr;
  if (!menu_bar || !ctx.dialogs) {
    return;
  }

  using CleanupType = Presentation::CleanupController::CleanupType;
  auto bindCleanup = [tabs = ctx.tab_manager, vm = ctx.version_manager,
                      rm = ctx.rendering_manager, bs = ctx.brush_system,
                      fb = ctx.feedback_service, oc = ctx.operation_coordinator,
                      dialogs = ctx.dialogs](CleanupType type,
                                             bool require_client) {
    return [tabs, vm, rm, bs, fb, oc, dialogs, type, require_client]() {
      if (!hasActiveMap(tabs)) {
        return;
      }
      if (require_client && (!vm || !vm->hasClientData())) {
        return;
      }
      dialogs->cleanup_controller.requestCleanup(
          type,
          Presentation::CleanupController::Context{
              .tab_manager = tabs,
              .client_data = vm ? vm->getClientData() : nullptr,
              .rendering_manager = rm,
              .brush_system = bs,
              .feedback = fb,
              .operation_runner = oc,
          });
    };
  };

  menu_bar->setCleanInvalidItemsCallback(
      bindCleanup(CleanupType::InvalidItems, true));
  menu_bar->setCleanHouseItemsCallback(
      bindCleanup(CleanupType::HouseItems, true));
  menu_bar->setCleanInvalidZonesCallback(
      bindCleanup(CleanupType::InvalidZones, false));
  menu_bar->setClearInvalidHousesCallback(
      bindCleanup(CleanupType::InvalidHouses, false));
  menu_bar->setBorderizeMapCallback(
      bindCleanup(CleanupType::BorderizeMap, false));
  menu_bar->setRandomizeMapCallback(
      bindCleanup(CleanupType::RandomizeMap, false));
}

void wireHotkeyMapCallbacks(const AppWiringContext &ctx) {
  auto *hotkey = ctx.ui ? ctx.ui->hotkey_controller.get() : nullptr;
  if (!hotkey) {
    return;
  }
  auto *ops = ctx.ui->map_operations.get();

  hotkey->setSaveCallback([ops]() {
    if (ops) {
      ops->handleSaveMap();
    }
  });
  hotkey->setNewMapCallback(
      [ctx]() { MapCallbackWiring::createInstantUnnamedMap(ctx); });
  hotkey->setOpenMapCallback([ops, cf = ctx.close_flow]() {
    if (cf && cf->isTabMutationFrozen()) {
      return;
    }
    if (ops) {
      ops->handleOpenMap();
    }
  });
  hotkey->setSaveAsMapCallback([ops]() {
    if (ops) {
      ops->handleSaveAsMap();
    }
  });
  hotkey->setCloseMapCallback(
      [tabs = ctx.tab_manager, cf = ctx.close_flow]() {
        if (tabs && cf) {
          cf->requestCloseTabByIndex(tabs->getActiveTabIndex());
        }
      });
  hotkey->setEditTownsCallback(
      [pwm = ctx.ui->palette_window_manager.get()]() {
        if (pwm) {
          pwm->showOrFocusPalette("hardcoded:town");
        }
      });
  hotkey->setMapPropertiesCallback(
      [ctx]() { DialogCallbackWiring::openMapProperties(ctx); });
}

} // namespace

void UiCallbackWiring::wire(const AppWiringContext &ctx) {
  wireStartupCallbacks(ctx);
  wireFileAndImportMenuCallbacks(ctx);
  wireMapMenuCallbacks(ctx);
  wirePaletteWindowCallbacks(ctx);
  wireRibbonCallbacks(ctx);
  wireCleanupCallbacks(ctx);
  wireHotkeyMapCallbacks(ctx);
}

} // namespace MapEditor
