#include "Application/UiCallbackWiring.h"

#include <cstdint>
#include <filesystem>
#include <string_view>
#include <system_error>

#include "Application/AppStateManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Controllers/HotkeyController.h"
#include "Domain/Position.h"
#include "Presentation/MenuBar.h"
#include "Rendering/Frame/RenderingManager.h"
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

void wireFileAndImportMenuCallbacks(const UiCallbackWiring::Context &ctx) {
  if (!ctx.menu_bar) {
    return;
  }

  ctx.menu_bar->setNewMapCallback([cb = ctx.on_new_map]() {
    if (cb) {
      cb();
    }
  });
  ctx.menu_bar->setOpenMapCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleOpenMap();
    }
  });
  ctx.menu_bar->setOpenSecMapCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleOpenSecMapBrowse();
    }
  });
  ctx.menu_bar->setSaveMapCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleSaveMap();
    }
  });
  ctx.menu_bar->setSaveAsMapCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleSaveAsMap();
    }
  });
  ctx.menu_bar->setCloseMapCallback([cb = ctx.on_close_active_tab]() {
    if (cb) {
      cb();
    }
  });

  ctx.menu_bar->setImportMapCallback([dlg = ctx.import_map]() {
    if (dlg) {
      dlg->show();
    }
  });
  ctx.menu_bar->setImportMonstersCallback([dlg = ctx.import_monsters]() {
    if (dlg) {
      dlg->show();
    }
  });
  ctx.menu_bar->setExportMinimapCallback([cb = ctx.on_open_export_minimap]() {
    if (cb) {
      cb();
    }
  });
  ctx.menu_bar->setClientConfigurationCallback(
      [cb = ctx.open_client_config_callback]() {
        if (cb) {
          cb();
        }
      });
  ctx.menu_bar->setPreferencesCallback([dlg = ctx.preferences]() {
    if (dlg) {
      dlg->show();
    }
  });
  ctx.menu_bar->setSwitchClientCallback([cb = ctx.change_version_callback]() {
    if (cb) {
      cb();
    }
  });
  ctx.menu_bar->setCloseAllMapsCallback([cb = ctx.change_version_callback]() {
    if (cb) {
      cb();
    }
  });
  ctx.menu_bar->setQuitCallback([cb = ctx.quit_callback]() {
    if (cb) {
      cb();
    }
  });

  ctx.menu_bar->setRecentFilesService(ctx.recent);
  ctx.menu_bar->setOpenRecentCallback(
      [ops = ctx.map_operations, state_mgr = ctx.state_manager](
          const std::filesystem::path &path, uint32_t index) {
        if (!ops) {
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

void wireMapMenuCallbacks(const UiCallbackWiring::Context &ctx) {
  if (!ctx.menu_bar) {
    return;
  }

  ctx.menu_bar->setEditTownsCallback([pwm = ctx.palette_window_manager]() {
    if (pwm) {
      pwm->showOrFocusPalette("hardcoded:town");
    }
  });
  ctx.menu_bar->setMapPropertiesCallback([cb = ctx.on_open_map_properties]() {
    if (cb) {
      cb();
    }
  });
  ctx.menu_bar->setValidateSpawnsCallback(
      [tabs = ctx.tab_manager, validator = ctx.spawn_validator]() {
        if (hasActiveMap(tabs) && validator) {
          validator->open(true);
        }
      });
  ctx.menu_bar->setParityValidatorCallback([dialogs = ctx.dialogs]() {
    if (dialogs) {
      dialogs->map_parity_validator_controller.open();
    }
  });
  ctx.menu_bar->setConvertToServerIdCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleConvertToServerId();
    }
  });
  ctx.menu_bar->setConvertToClientIdCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleConvertToClientId();
    }
  });
}

void wirePaletteWindowCallbacks(const UiCallbackWiring::Context &ctx) {
  if (!ctx.palette_window_manager) {
    return;
  }

  if (ctx.menu_bar) {
    ctx.menu_bar->setNewPaletteCallback(
        [pwm = ctx.palette_window_manager]() { pwm->createNewPaletteWindow(); });
  }
  ctx.palette_window_manager->setNavigationCallback(
      [mp = ctx.map_panel](const Domain::Position &pos) {
        if (mp) {
          mp->setCameraCenter(pos.x, pos.y, pos.z);
        }
      });
  ctx.palette_window_manager->setActiveHouseChangedCallback(
      [rm = ctx.rendering_manager](uint32_t house_id) {
        if (rm) {
          rm->setCurrentHouseId(house_id);
        }
      });
  ctx.palette_window_manager->setActiveZoneChangedCallback(
      [mp = ctx.map_panel](uint16_t zone_id) {
        if (mp) {
          mp->setActiveZoneId(zone_id);
        }
      });
  ctx.palette_window_manager->setMapModifiedCallback(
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
  ctx.palette_window_manager->setInvalidateMapRenderCallback(
      [rm = ctx.rendering_manager]() {
        if (rm) {
          rm->invalidateCache();
        }
      });
  if (ctx.hotkey) {
    ctx.hotkey->setOpenHardcodedPaletteCallback(
        [pwm = ctx.palette_window_manager](std::string_view id) {
          pwm->showOrFocusPalette(id);
        });
  }
}

void wireRibbonCallbacks(const UiCallbackWiring::Context &ctx) {
  if (!ctx.file_panel) {
    return;
  }

  ctx.file_panel->SetNewMapCallback([cb = ctx.on_new_map]() {
    if (cb) {
      cb();
    }
  });
  ctx.file_panel->SetOpenMapCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleOpenMap();
    }
  });
  ctx.file_panel->SetSaveMapCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleSaveMap();
    }
  });
  ctx.file_panel->SetSaveAsMapCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleSaveAsMap();
    }
  });
  ctx.file_panel->SetCloseMapCallback([cb = ctx.on_close_active_tab]() {
    if (cb) {
      cb();
    }
  });
  ctx.file_panel->SetCheckModifiedCallback([tabs = ctx.tab_manager]() -> bool {
    if (!tabs) {
      return false;
    }
    auto *session = tabs->getActiveSession();
    return session && session->isModified();
  });
  ctx.file_panel->SetCheckLoadingCallback(
      [ops = ctx.map_operations]() -> bool {
        return ops && ops->isLoading();
      });
}

void wireCleanupCallbacks(const UiCallbackWiring::Context &ctx) {
  if (!ctx.menu_bar) {
    return;
  }

  ctx.menu_bar->setCleanInvalidItemsCallback(
      [tabs = ctx.tab_manager, vm = ctx.version_manager,
       trigger = ctx.trigger_invalid_items_cleanup]() {
        if (hasActiveMap(tabs) && vm && vm->hasClientData() && trigger) {
          trigger();
        }
      });
  ctx.menu_bar->setCleanHouseItemsCallback(
      [tabs = ctx.tab_manager, vm = ctx.version_manager,
       trigger = ctx.trigger_house_items_cleanup]() {
        if (hasActiveMap(tabs) && vm && vm->hasClientData() && trigger) {
          trigger();
        }
      });
  ctx.menu_bar->setCleanInvalidZonesCallback(
      [tabs = ctx.tab_manager, trigger = ctx.trigger_invalid_zones_cleanup]() {
        if (hasActiveMap(tabs) && trigger) {
          trigger();
        }
      });
  ctx.menu_bar->setClearInvalidHousesCallback(
      [tabs = ctx.tab_manager, trigger = ctx.trigger_invalid_houses_cleanup]() {
        if (hasActiveMap(tabs) && trigger) {
          trigger();
        }
      });
  ctx.menu_bar->setBorderizeMapCallback(
      [tabs = ctx.tab_manager, trigger = ctx.trigger_borderize_map]() {
        if (hasActiveMap(tabs) && trigger) {
          trigger();
        }
      });
  ctx.menu_bar->setRandomizeMapCallback(
      [tabs = ctx.tab_manager, trigger = ctx.trigger_randomize_map]() {
        if (hasActiveMap(tabs) && trigger) {
          trigger();
        }
      });
}

void wireHotkeyMapCallbacks(const UiCallbackWiring::Context &ctx) {
  if (!ctx.hotkey) {
    return;
  }

  ctx.hotkey->setSaveCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleSaveMap();
    }
  });
  ctx.hotkey->setNewMapCallback([cb = ctx.on_new_map]() {
    if (cb) {
      cb();
    }
  });
  ctx.hotkey->setOpenMapCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleOpenMap();
    }
  });
  ctx.hotkey->setSaveAsMapCallback([ops = ctx.map_operations]() {
    if (ops) {
      ops->handleSaveAsMap();
    }
  });
  ctx.hotkey->setCloseMapCallback([cb = ctx.on_close_active_tab]() {
    if (cb) {
      cb();
    }
  });
  ctx.hotkey->setEditTownsCallback([pwm = ctx.palette_window_manager]() {
    if (pwm) {
      pwm->showOrFocusPalette("hardcoded:town");
    }
  });
  ctx.hotkey->setMapPropertiesCallback([cb = ctx.on_open_map_properties]() {
    if (cb) {
      cb();
    }
  });
}

} // namespace

void UiCallbackWiring::wire(const Context &ctx) {
  wireFileAndImportMenuCallbacks(ctx);
  wireMapMenuCallbacks(ctx);
  wirePaletteWindowCallbacks(ctx);
  wireRibbonCallbacks(ctx);
  wireCleanupCallbacks(ctx);
  wireHotkeyMapCallbacks(ctx);
}

} // namespace MapEditor
