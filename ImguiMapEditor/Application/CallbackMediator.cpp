#include "CallbackMediator.h"

#include "AppStateManager.h"
#include "Brushes/BrushController.h"
#include "ClientVersionManager.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Core/Config.h"
#include "Core/ICanvasModeService.h"
#include "MapOperationHandler.h"
#include "MapTabManager.h"
#include "Platform/GlfwWindow.h"
#include "Platform/PlatformCallbackRouter.h"
#include "Presentation/Dialogs/BulkSpawnDialogController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Presentation/MainWindow.h"
#include "Presentation/NotificationHelper.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/AppSettings.h"
#include "Services/ViewSettings.h"
#include "Application/SearchMediator.h"
#include "SessionWiringService.h"
#include "UI/Dialogs/ExportMinimapDialog.h"
#include "UI/Dialogs/SetOutfitDialog.h"
#include "UI/Dialogs/UnsavedChangesModal.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"
#include <format>
#include <memory>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor {

void createInstantUnnamedMap(const CallbackMediator::Context &ctx) {
  if (!ctx.tab_manager || !ctx.map_operations)
    return;
  auto *session = ctx.tab_manager->getActiveSession();
  if (!session || !session->getMap())
    return;
  auto *map = session->getMap();
  uint32_t num = ctx.tab_manager->nextUnnamedNumber();
  AppLogic::NewMapConfig config;
  config.map_name = (num == 1) ? "unnamed.otbm"
                               : std::format("unnamed-{}.otbm", num);
  config.map_width = map->getWidth();
  config.map_height = map->getHeight();
  config.otbm_version = map->getVersion().otbm_version;
  config.items_major = map->getVersion().items_major_version;
  config.items_minor = map->getVersion().items_minor_version;
  config.description = map->getDescription();
  config.format_profile = map->getFormatProfile();
  if (ctx.version_manager && ctx.version_manager->hasWorkspaceMappingIntent())
    config.format_profile = *ctx.version_manager->getWorkspaceMappingIntent();
  ctx.map_operations->handleNewMapDirect(config);
}

void CallbackMediator::closePropertiesDialogs(const Context &ctx) {
  if (ctx.main_window) {
    ctx.main_window->closeAllPropertiesDialogs();
  }
  if (ctx.bulk_spawn_controller) {
    ctx.bulk_spawn_controller->cancel(ctx.bulk_spawn_dialog);
  }
  if (ctx.map_properties_controller) {
    ctx.map_properties_controller->cancel(ctx.map_properties);
  }
}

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
      .main_window = ctx.main_window,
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

} // namespace

void CallbackMediator::wireAll(Context &ctx) {
  if (ctx.ingame_box && ctx.set_outfit) {
    ctx.set_outfit->setAppSettings(ctx.app_settings);
    ctx.ingame_box->setOpenSetOutfitCallback(
        [d = ctx.set_outfit](const Domain::PreviewPlayerProfile &cur,
                             Services::ClientDataService *cd,
                             Services::SpriteManager *sm,
                             std::function<void(const Domain::PreviewPlayerProfile &)> on_apply) {
          d->open(cur, cd, sm, std::move(on_apply));
        });
  }

  wirePlatformCallbacks(ctx);
  wireTabCallbacks(ctx);
  wireMapOperationCallbacks(ctx);
  wireMenuCallbacks(ctx);
  wireSecondaryClientCallbacks(ctx);
  wireRibbonCallbacks(ctx);
  wireCleanupCallbacks(ctx);
  wireInputCallbacks(ctx);
  wireMinimapCallbacks(ctx);
  SearchMediator::wire(makeSearchMediatorContext(ctx));
  spdlog::info("CallbackMediator: All callbacks wired");
}

void CallbackMediator::wireInputCallbacks(Context &ctx) {
  if (!ctx.input_controller) return;
  ctx.input_controller->setViewSettings(ctx.view_settings);
  ctx.input_controller->setNotifyCallback(ctx.on_notification);
  if (ctx.version_manager) {
    ctx.input_controller->setSpriteManager(ctx.version_manager->getSpriteManager());
  }
  if (ctx.brush_system) {
    ctx.input_controller->setBrushSystem(ctx.brush_system);
  }
  ctx.input_controller->setOpenItemPropertiesCallback(
      [mw = ctx.main_window](Domain::Item *item, const Domain::Position &pos) {
        if (mw) {
          mw->openPropertiesDialog(item, pos);
        }
      });
  ctx.input_controller->setOpenSpawnPropertiesCallback(
      [mw = ctx.main_window](Domain::Spawn *spawn, const Domain::Position &pos) {
        if (mw) mw->openSpawnPropertiesDialog(spawn, pos);
      });
  ctx.input_controller->setOpenCreaturePropertiesCallback(
      [mw = ctx.main_window](Domain::Creature *creature, const std::string &name,
                             const Domain::Position &pos) {
        if (mw) mw->openCreaturePropertiesDialog(creature, name, pos);
      });
}

void openExportMinimapDialog(const CallbackMediator::Context &ctx) {
  if (!ctx.export_minimap) return;
  auto *session = ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  std::string base = "minimap";
  if (session && !session->getFilePath().empty()) {
    base = Utils::fromUtf8Path(session->getFilePath().stem());
  }
  const std::string dir = ctx.app_settings ? ctx.app_settings->minimapExportDir : "";
  const int16_t floor = ctx.map_panel ? ctx.map_panel->getCurrentFloor() : 7;
  ctx.export_minimap->show(dir, base, floor);
}

void CallbackMediator::wireMinimapCallbacks(Context &ctx) {
  if (!ctx.minimap) return;
  ctx.minimap->setViewportSyncCallback(
      [map_panel = ctx.map_panel](int32_t x, int32_t y, int16_t z) {
        if (!map_panel) return;
        const float off =
            Rendering::FloorIterator::getFloorOffset(z, z) / Config::Rendering::TILE_SIZE;
        map_panel->setCurrentFloor(z);
        map_panel->setCameraPosition(static_cast<float>(x) + 0.5f - off,
                                     static_cast<float>(y) + 0.5f - off);
      });
  ctx.minimap->setExportMinimapCallback([ctx]() { openExportMinimapDialog(ctx); });
}

void CallbackMediator::wirePlatformCallbacks(Context &ctx) {
  GLFWwindow *native = static_cast<GLFWwindow *>(ctx.window->getNativeHandle());
  ctx.callback_router->initialize(native, ctx.hotkey, [ctx]() {
    return ctx.state_manager->isInState(AppStateManager::State::Editor);
  });
}

namespace {

void wireMapContextMenuCallbacks(const CallbackMediator::Context &ctx) {
  ctx.main_window->setGetBrushCandidatesCallback(
      [ctx](const Domain::Position &pos, const Domain::Item *item,
            UI::BrushPickMode mode) -> UI::MapContextMenu::BrushCandidateGroup {
        if (!ctx.tab_manager || !ctx.brush_controller) {
          return {};
        }
        auto *session = ctx.tab_manager->getActiveSession();
        if (!session || !session->getMap()) {
          return {};
        }
        const auto *tile = session->getMap()->getTile(pos);
        if (!tile) {
          return {};
        }
        const auto *registry = ctx.brush_controller->getBrushRegistry();
        const auto *cd = session->getClientData();

        auto resolved =
            ctx.brush_controller->resolveBrushesFromTile(*tile, mode, item);
        UI::MapContextMenu::BrushCandidateGroup out;
        out.primaryIndex = resolved.primaryIndex;
        out.candidates.reserve(resolved.candidates.size());
        for (auto &sel : resolved.candidates) {
          std::string displayName;
          if (sel.rawItemId.has_value()) {
            const Domain::ItemType *itemType =
                cd ? cd->getItemTypeByServerId(*sel.rawItemId) : nullptr;
            displayName = UI::formatRawDisplayName(*sel.rawItemId, itemType);
          } else if (sel.mode == Brushes::BrushPickMode::House ||
                     sel.mode == Brushes::BrushPickMode::HouseExit) {
            displayName = sel.displayName;
          } else if (sel.brush) {
            const auto meta = UI::resolveBrushDisplayMeta(sel.brush, registry, cd);
            displayName =
                meta.displayName.empty() ? sel.brush->getName() : meta.displayName;
          } else {
            displayName = sel.displayName;
          }
          out.candidates.push_back(UI::MapContextMenu::BrushCandidate{
              .selection = std::move(sel), .name = std::move(displayName)});
        }
        return out;
      });

  ctx.main_window->setSelectBrushCandidateCallback(
      [ctx](const Brushes::ResolvedBrushSelection &selection) -> std::string {
        if (!ctx.brush_controller || !ctx.mode_coordinator) {
          return {};
        }
        if (!ctx.mode_coordinator->selectResolvedBrush(
                selection, Core::BrushActivationReason::ContextMenuPick)) {
          return {};
        }
        const auto *active = ctx.brush_controller->getCurrentBrush();
        if (!active) {
          return {};
        }
        if (ctx.palette_window_manager) {
          ctx.palette_window_manager->jumpToBrush("", "", active);
        }
        if ((selection.mode == Brushes::BrushPickMode::House ||
             selection.mode == Brushes::BrushPickMode::HouseExit) &&
            !selection.displayName.empty()) {
          return selection.displayName;
        }
        const auto *session =
            ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
        const auto *cd = session
                             ? session->getClientData()
                             : (ctx.version_manager
                                    ? ctx.version_manager->getClientData()
                                    : nullptr);
        const auto meta = UI::resolveBrushDisplayMeta(
            active, ctx.brush_controller->getBrushRegistry(), cd);
        return meta.displayName.empty() ? active->getName() : meta.displayName;
      });

  ctx.main_window->setFillSelectionLabelCallback([ctx]() -> std::string {
    auto *session =
        ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    if (!ctx.brush_controller || !session ||
        session->getSelectionService().isEmpty()) {
      return {};
    }
    const auto *brush = ctx.brush_controller->getEffectiveBrushForFill();
    if (brush && ctx.brush_controller->canFillBrush(brush)) {
      return "Fill Selection with " + brush->getName();
    }
    return {};
  });

  ctx.main_window->setFillSelectionCallback([ctx]() -> bool {
    auto *session =
        ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    if (!ctx.brush_controller || !session ||
        session->getSelectionService().isEmpty()) {
      return false;
    }
    const auto fillResult = ctx.brush_controller->applyFillToSelection(
        session->getSelectionService().getPositions());
    if (fillResult.applied && fillResult.capped) {
      Presentation::showWarning(fillResult.summary + " (safety limit reached)");
    } else if (fillResult.applied && !fillResult.summary.empty()) {
      Presentation::showSuccess(fillResult.summary);
    }
    return fillResult.applied;
  });

  ctx.main_window->setChangeSpawnSizeCallback([ctx]() {
    auto *session =
        ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    if (!ctx.bulk_spawn_controller || !ctx.bulk_spawn_dialog || !session ||
        !session->getMap()) {
      return;
    }
    (void)ctx.bulk_spawn_controller->requestChangeSpawnSize({
        .dialog = ctx.bulk_spawn_dialog,
        .map = session->getMap(),
        .selection = &session->getSelectionService(),
        .session_id = session->getID(),
    });
  });

  ctx.main_window->setChangeSpawnTimerCallback([ctx]() {
    auto *session =
        ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    if (!ctx.bulk_spawn_controller || !ctx.bulk_spawn_dialog || !session ||
        !session->getMap()) {
      return;
    }
    (void)ctx.bulk_spawn_controller->requestChangeSpawnTimer({
        .dialog = ctx.bulk_spawn_dialog,
        .map = session->getMap(),
        .selection = &session->getSelectionService(),
        .session_id = session->getID(),
    });
  });
}

void wireMainWindowCallbacks(const CallbackMediator::Context &ctx) {
  if (!ctx.main_window) {
    return;
  }

  ctx.main_window->setCloseTabCallback(
      [ctx](int index) { ctx.request_close_tab(index); });

  ctx.main_window->setBrowseTileCallback(
      [ctx](uint16_t item_server_id) {
        if (ctx.tab_manager && ctx.tab_manager->getActiveSession()) {
          ctx.view_settings->show_browse_tile = true;

          // Preserve the existing context selection and only focus the
          // browser on the requested item when one is provided.
          if (ctx.browse_tile && item_server_id > 0) {
            ctx.browse_tile->selectItemByServerId(item_server_id);
          }
        }
      });

  ctx.main_window->setRotateItemCallback(
      [ctx](const Domain::Position &pos, const Domain::Item *item) -> bool {
        return ctx.brush_controller &&
               ctx.brush_controller->rotateItemAt(pos, item);
      });

  ctx.main_window->setRotateCreatureCallback(
      [ctx](const Domain::Position &pos) -> bool {
        return ctx.brush_controller &&
               ctx.brush_controller->rotateCreatureAt(pos);
      });

  ctx.main_window->setCanRotateItemCallback(
      [ctx](const Domain::Position &pos, const Domain::Item *item) -> bool {
        return ctx.brush_controller &&
               ctx.brush_controller->canRotateItemAt(pos, item);
      });

  ctx.main_window->setSwitchDoorCallback(
      [ctx](const Domain::Position &pos, const Domain::Item *item) -> bool {
        return ctx.brush_controller &&
               ctx.brush_controller->switchDoorAt(pos, item);
      });

  ctx.main_window->setCanSwitchDoorCallback(
      [ctx](const Domain::Position &pos, const Domain::Item *item) -> bool {
        return ctx.brush_controller &&
               ctx.brush_controller->canSwitchDoorAt(pos, item);
      });

  ctx.main_window->setDoorStateCallback(
      [ctx](const Domain::Position &pos,
            const Domain::Item *item) -> std::optional<bool> {
        if (!ctx.brush_controller) {
          return std::nullopt;
        }
        return ctx.brush_controller->getDoorOpenStateAt(pos, item);
      });

  ctx.main_window->setSpawnPropertiesCallback(
      [ctx](Domain::Spawn *spawn, const Domain::Position &pos) {
        if (ctx.main_window) {
          ctx.main_window->openSpawnPropertiesDialog(spawn, pos);
        }
      });

  ctx.main_window->setCreaturePropertiesCallback(
      [ctx](Domain::Creature *creature, const std::string &name,
            const Domain::Position &creature_pos) {
        if (ctx.main_window) {
          ctx.main_window->openCreaturePropertiesDialog(creature, name,
                                                        creature_pos);
        }
      });

  wireMapContextMenuCallbacks(ctx);
}

void wireTabSessionCallbacks(
    const CallbackMediator::Context &ctx,
    std::shared_ptr<bool> suppressModifiedInvalidation) {
  ctx.tab_manager->setTabChangedCallback([ctx](int old_index, int new_index) {
    if (ctx.main_window) {
      ctx.main_window->closeAllPropertiesDialogs();
    }
    if (ctx.bulk_spawn_controller) {
      ctx.bulk_spawn_controller->cancel(ctx.bulk_spawn_dialog);
    }
    if (ctx.map_properties_controller) {
      ctx.map_properties_controller->cancel(ctx.map_properties);
    }
    auto *old_session =
        (old_index >= 0) ? ctx.tab_manager->getSession(old_index) : nullptr;
    if (ctx.input_controller) {
      ctx.input_controller->resetInputState(old_session);
      if (ctx.version_manager) {
        ctx.input_controller->setClientDataService(
            ctx.version_manager->getClientData());
        ctx.input_controller->setSpriteManager(
            ctx.version_manager->getSpriteManager());
      }
    }
    if (old_session) {
      auto &state = old_session->getViewState();
      state.camera_x = ctx.map_panel->getCameraPosition().x;
      state.camera_y = ctx.map_panel->getCameraPosition().y;
      state.zoom = ctx.map_panel->getZoom();
      state.current_floor = ctx.map_panel->getCurrentFloor();
      state.lighting_enabled = ctx.view_settings->map_lighting_enabled;
      state.server_light_intensity =
          ctx.view_settings->map_server_light_intensity;
      state.server_light_color = ctx.view_settings->map_server_light_color;
      state.client_ambient_percent =
          ctx.view_settings->map_client_ambient_percent;
      state.ambient_light = ctx.view_settings->map_ambient_light;
      state.show_ingame_box = ctx.view_settings->show_ingame_box;
      ctx.minimap->saveState(old_session->getMinimapState());
      ctx.ingame_box->saveState(old_session->getIngamePreviewState());
      ctx.browse_tile->saveState(*old_session);
    }

    auto *session = ctx.tab_manager->getSession(new_index);
    ctx.map_panel->setEditorSession(session);

    if (session) {
      session->setViewSettings(ctx.view_settings);
      session->setSelectionSettings(
          ctx.selection_settings
              ? ctx.selection_settings
              : (ctx.input_controller
                     ? &ctx.input_controller->getSelectionSettings()
                     : nullptr));
      if (ctx.brush_system) {
        session->setBrushSystem(ctx.brush_system);
      }
      const auto &state = session->getViewState();

      if (session->getMap()) {
        ctx.map_panel->setMapBounds(session->getMap()->getWidth(),
                                    session->getMap()->getHeight());
      }

      ctx.map_panel->setZoom(state.zoom);
      ctx.map_panel->setCameraPosition(state.camera_x, state.camera_y);
      ctx.map_panel->setCurrentFloor(static_cast<int16_t>(state.current_floor));
      ctx.view_settings->map_lighting_enabled = state.lighting_enabled;
      ctx.view_settings->map_server_light_intensity =
          state.server_light_intensity;
      ctx.view_settings->map_server_light_color = state.server_light_color;
      ctx.view_settings->map_client_ambient_percent =
          state.client_ambient_percent;
      ctx.view_settings->map_ambient_light = state.ambient_light;
      ctx.view_settings->show_ingame_box = state.show_ingame_box;
      ctx.minimap->setMap(session->getMap(),
                          ctx.version_manager->getClientData());
      ctx.minimap->restoreState(session->getMinimapState());
      ctx.ingame_box->restoreState(session->getIngamePreviewState());
      ctx.browse_tile->restoreState(*session);

      ctx.browse_tile->setMap(session->getMap(),
                              ctx.version_manager->getClientData(),
                              ctx.version_manager->getSpriteManager());
      ctx.browse_tile->setSelection(&session->getSelectionService());
      ctx.browse_tile->setSession(session, session);
    } else {
      if (ctx.minimap) {
        ctx.minimap->setMap(nullptr, nullptr);
      }
      if (ctx.browse_tile) {
        ctx.browse_tile->setMap(nullptr, nullptr, nullptr);
        ctx.browse_tile->setSelection(nullptr);
        ctx.browse_tile->setSession(nullptr, nullptr);
      }
    }

    if (ctx.mode_coordinator) {
      ctx.mode_coordinator->onTabSwitched();
      SessionWiringService::handleTabSessionSwitch(
          old_session, session, ctx.brush_controller, *ctx.mode_coordinator,
          ctx.palette_window_manager, ctx.rendering_manager,
          ctx.version_manager ? ctx.version_manager->getClientData() : nullptr);
    }

    SearchMediator::onTabChanged(makeSearchMediatorContext(ctx), session);
  });

  ctx.tab_manager->setSessionTilesMutatedCallback(
      [ctx, suppressModifiedInvalidation](
          std::span<const Domain::Position> positions) {
        if (positions.empty() || !ctx.tab_manager) return;
        auto *session = ctx.tab_manager->getActiveSession();
        if (!session) return;
        if (ctx.rendering_manager) {
          ctx.rendering_manager->invalidateTiles(session->getID(), positions);
        }
        *suppressModifiedInvalidation = true;
        session->setModified(true);
        *suppressModifiedInvalidation = false;
      });

  ctx.tab_manager->setSessionModifiedCallback(
      [ctx, suppressModifiedInvalidation](bool /*modified*/) {
        if (*suppressModifiedInvalidation) return;
        if (auto *session = ctx.tab_manager->getActiveSession()) {
          if (ctx.rendering_manager) {
            if (auto *state =
                    ctx.rendering_manager->getRenderState(session->getID())) {
              state->invalidateAll();
            }
          }
        }
      });
}

} // namespace

void CallbackMediator::wireTabCallbacks(Context &ctx) {
  auto suppressModifiedInvalidation = std::make_shared<bool>(false);

  if (ctx.brush_controller) {
    ctx.brush_controller->setTilesMutatedCallback(
        [ctx, suppressModifiedInvalidation](
            const std::vector<Domain::Position> &positions) {
          if (positions.empty() || !ctx.tab_manager) {
            return;
          }

          auto *session = ctx.tab_manager->getActiveSession();
          if (!session) {
            return;
          }

          session->reconcileSearchResults(positions);

          if (ctx.rendering_manager) {
            ctx.rendering_manager->invalidateTiles(session->getID(),
                                                   positions);
          }

          *suppressModifiedInvalidation = true;
          session->setModified(true);
          *suppressModifiedInvalidation = false;
        });
  }

  wireMainWindowCallbacks(ctx);

  ctx.hotkey->setSaveCallback([ctx]() {
    if (ctx.map_operations) {
      ctx.map_operations->handleSaveMap();
    }
  });
  ctx.hotkey->setNewMapCallback([ctx]() { createInstantUnnamedMap(ctx); });
  ctx.hotkey->setOpenMapCallback([ctx]() {
    if (ctx.map_operations) {
      ctx.map_operations->handleOpenMap();
    }
  });
  ctx.hotkey->setSaveAsMapCallback([ctx]() {
    if (ctx.map_operations) {
      ctx.map_operations->handleSaveAsMap();
    }
  });
  wireCloseMapLogic(ctx, [ctx](std::function<void()> cb) {
    ctx.hotkey->setCloseMapCallback(cb);
  });
  ctx.hotkey->setEditTownsCallback([pwm = ctx.palette_window_manager]() {
    if (pwm) {
      pwm->showOrFocusPalette("hardcoded:town");
    }
  });
  ctx.hotkey->setMapPropertiesCallback([ctx]() {
    if (auto *s = ctx.tab_manager->getActiveSession();
        s && s->getMap() && ctx.map_properties_controller) {
      (void)ctx.map_properties_controller->open({
          .dialog = ctx.map_properties,
          .map = s->getMap(),
          .versions = ctx.versions,
          .session_id = s->getID(),
      });
    }
  });

  wireTabSessionCallbacks(ctx, std::move(suppressModifiedInvalidation));
}

} // namespace MapEditor
