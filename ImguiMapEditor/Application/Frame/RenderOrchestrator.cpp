#include "Application/Frame/RenderOrchestrator.h"
#include "Application/AppStateManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/DialogCallbackWiring.h"
#include "Application/DialogContainer.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/PlatformManager.h"
#include "Application/PropertiesWiring.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Application/UIComponentContainer.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/ReplaceController.h"
#include "Controllers/SearchController.h"
#include "Controllers/StartupController.h"
#include "Core/Config.h"
#include "Core/FloorIterator.h"
#include "Core/UiAnimationMode.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Platform/ImGuiBackend.h"
#include "Platform/SdlWindow.h"
#include "Presentation/Dialogs/BulkSpawnDialogController.h"
#include "Presentation/Dialogs/CleanupController.h"
#include "Presentation/Dialogs/ExportMinimapController.h"
#include "Presentation/Dialogs/ImportMapController.h"
#include "Presentation/Dialogs/ImportMonstersController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Presentation/Dialogs/SearchClearConfirmController.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/SettingsRegistry.h"
#include "Services/ViewSettings.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include "UI/Map/MapPanel.h"
#include "UI/Panels/BrushSettingsPanel.h"
#include "UI/Panels/SearchResultsPanel.h"
#include "UI/Ribbon/Panels/FilePanel.h"
#include "UI/Ribbon/RibbonController.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"
#include "Utils/StackFormat.h"
#include <array>
#include <chrono>
#include <imgui.h>
#include <optional>
#include <span>
#include <spdlog/spdlog.h>
#include <string_view>
#include <utility>
#include <variant>

namespace MapEditor {

namespace {

[[nodiscard]] std::string_view
formatStatusBaseline(std::array<char, 96> &buf,
                     const Domain::ClientVersion *cv) noexcept {
  if (!cv) {
    return "Ready";
  }
  const std::string_view name = cv->getName();
  if (!name.empty()) {
    return Utils::formatToStack(buf, "Ready | {}", name);
  }
  const uint32_t v = cv->getVersion();
  return Utils::formatToStack(buf, "Ready | Client {}.{:02}", v / 100u,
                              v % 100u);
}

} // namespace

void RenderOrchestrator::render(const AppWiringContext &ctx) {
  const bool op_running =
      ctx.operation_coordinator && ctx.operation_coordinator->isRunning();
  const bool top_modal_active =
      op_running ||
      (ctx.feedback_service && ctx.feedback_service->hasPendingModals());

  if (!beginFrame(ctx, top_modal_active)) {
    return;
  }

  auto *ui = ctx.ui;
  auto *sr = ctx.settings_registry;
  auto *view_settings = sr ? &sr->getViewSettings() : nullptr;
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;

  if (ctx.state_manager &&
      ctx.state_manager->isInState(AppStateManager::State::Startup)) {
    auto *gpu_device =
        (ctx.rendering_manager && ctx.rendering_manager->isGpuInitialized())
            ? ctx.rendering_manager->getGpuDevice()
            : nullptr;
    const Services::StoragePaths storage_paths =
        ctx.platform_manager ? ctx.platform_manager->getStoragePaths()
                             : Services::StoragePaths{};
    background_renderer_.tryLoad(gpu_device, storage_paths);
    background_renderer_.render();

    if (ui && ui->startup_dialog && ui->startup_controller) {
      const auto &recent_maps = ui->startup_controller->getRecentMaps();
      const auto matched_index = ui->startup_controller->getMatchedClientIndex();
      ImGui::BeginDisabled(top_modal_active);
      ui->startup_dialog->render(recent_maps, matched_index);
      ImGui::EndDisabled();
    }
  }

  Rendering::AnimationTicks anim_ticks;
  if (ctx.state_manager &&
      ctx.state_manager->isInState(AppStateManager::State::Editor)) {
    int64_t ui_elapsed_ms = 0;
    if (session) {
      const auto now = std::chrono::steady_clock::now();
      const int64_t frame_time =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              now.time_since_epoch())
              .count();
      ui_elapsed_ms = frame_time;
      const bool anim_items = !view_settings || view_settings->animate_items;
      const bool anim_creatures =
          !view_settings || view_settings->animate_creatures;
      anim_ticks = Rendering::AnimationTicks::calculate(
          anim_items ? frame_time : 0, anim_creatures ? frame_time : 0);
    }

    if (ui && ui->map_panel) {
      const bool suppress_rmb =
          ctx.dialogs && ctx.dialogs->find_item.shouldSuppressCanvasRightClick();
      ui->map_panel->setSuppressRightClick(suppress_rmb);
    }
    if (ui && ui->file_panel_ptr) {
      ui->file_panel_ptr->SetHasActiveSession(session != nullptr);
    }

    auto *current_map = session ? session->getMap() : nullptr;
    const auto *client_version =
        ctx.version_manager ? ctx.version_manager->getLoadedClientSnapshot()
                            : nullptr;
    if (ctx.rendering_manager) {
      ctx.rendering_manager->setClientVersion(client_version);
    }
    if (!op_running && current_map && ctx.version_manager &&
        ctx.version_manager->getSpriteManager()) {
      ctx.version_manager->getSpriteManager()->setActiveFluidMapping(
          current_map->getFormatProfile().fluid_mapping);
    }

    if (!op_running && ctx.rendering_manager) {
      uint32_t active_house_id = 0;
      auto *bc = ctx.brush_system ? &ctx.brush_system->getController() : nullptr;
      if (bc) {
        if (const auto *brush = bc->getCurrentBrush()) {
          if (brush->getType() == Brushes::BrushType::House) {
            active_house_id = bc->getHouseBrush()->getHouseId();
          } else if (brush->getType() == Brushes::BrushType::HouseExit) {
            active_house_id = bc->getHouseExitBrush()->getHouseId();
          }
        }
      }
      ctx.rendering_manager->setCurrentHouseId(active_house_id);
    }

    if (!op_running && ctx.replace_mediator) {
      const auto *cd =
          ctx.version_manager ? ctx.version_manager->getClientData() : nullptr;
      ctx.replace_mediator->syncPreviewOverlay(session, cd);
    }

    if (ui && ui->main_window) {
      ui->main_window->setInputBlocked(op_running);
      ui->main_window->setTabMutationsFrozen(
          op_running ||
          (ctx.close_flow && ctx.close_flow->isTabMutationFrozen()));
      std::array<char, 96> baseline_buf{};
      const std::string_view baseline =
          formatStatusBaseline(baseline_buf, client_version);
      const UI::MapContextAction context_action = ui->main_window->renderEditor(
          current_map, ctx.rendering_manager, &anim_ticks, baseline);
      if (!op_running &&
          !std::holds_alternative<std::monostate>(context_action) && session) {
        (void)Presentation::MapContextActionDispatcher::dispatch(
            context_action,
            PropertiesWiring::buildContextMenuDispatchContext(ctx, *session));
      }
    }

    renderEditorState(ctx, session, ui_elapsed_ms, &anim_ticks,
                      top_modal_active, op_running);
  } else {
    if (!op_running && ctx.replace_mediator) {
      ctx.replace_mediator->syncPreviewOverlay(nullptr, nullptr);
    }
    if (ctx.dialogs && ctx.dialogs->replace_dialog.isOpen()) {
      ctx.dialogs->replace_dialog.close();
    }
    if (ctx.dialogs && ctx.dialogs->oklab_tuning_dialog.isOpen()) {
      ctx.dialogs->oklab_tuning_dialog.close();
    }
  }

  renderDialogs(ctx, &anim_ticks, top_modal_active, op_running);

  const bool want_crosshair =
      !op_running && ctx.state_manager &&
      ctx.state_manager->isInState(AppStateManager::State::Editor) &&
      ctx.dialogs &&
      ctx.dialogs->entity_properties_controller.isPickingTeleportDestination() &&
      ui && ui->map_panel && ui->map_panel->wantsCrosshairCursor();
  if (ctx.platform_manager) {
    ctx.platform_manager->getImGuiBackend().setCrosshairCursorOverride(
        want_crosshair);
  }

  endFrame(ctx);
}

void RenderOrchestrator::shutdown() noexcept {
  background_renderer_.shutdown();
}

bool RenderOrchestrator::beginFrame(const AppWiringContext &ctx,
                                    bool block_hotkeys) {
  auto *ui = ctx.ui;
  auto *app_settings =
      ctx.settings_registry ? &ctx.settings_registry->getAppSettings() : nullptr;

  if (ctx.rendering_manager && ctx.rendering_manager->isGpuInitialized()) {
    void *native_window =
        ctx.platform_manager
            ? ctx.platform_manager->getWindow().getNativeHandle()
            : nullptr;
    if (!ctx.rendering_manager->beginSwapchainFrame(native_window)) {
      return false;
    }

    auto *gpu_device = ctx.rendering_manager->getGpuDevice();
    auto *pipeline_cache = ctx.rendering_manager->getPipelineCache();
    auto *staging_ring = ctx.rendering_manager->getStagingRing();
    auto *frame_ctx = ctx.rendering_manager->getFrameContext();

    if (ui && ui->map_panel) {
      ui->map_panel->setGpuContext(gpu_device, pipeline_cache, staging_ring,
                                   frame_ctx);
    }
    if (ui && ui->minimap_window) {
      ui->minimap_window->setGpuContext(gpu_device, pipeline_cache,
                                        staging_ring, frame_ctx);
    }
    if (ui && ui->ingame_box_window) {
      ui->ingame_box_window->setGpuContext(gpu_device, pipeline_cache,
                                           staging_ring, frame_ctx);
    }
  }

  if (ctx.platform_manager) {
    auto &imgui = ctx.platform_manager->getImGuiBackend();
    if (app_settings) {
      imgui.setTheme(app_settings->theme);
    }
    imgui.newFrame();
  }
  if (app_settings) {
    UI::setActiveSlotStyle(app_settings->slotStyle);
  }
  if (!block_hotkeys && ui && ui->hotkey_controller) {
    const bool is_editor =
        ctx.state_manager &&
        ctx.state_manager->isInState(AppStateManager::State::Editor);
    ui->hotkey_controller->processImGuiInput(is_editor);
  }
  return true;
}

void RenderOrchestrator::renderEditorState(
    const AppWiringContext &ctx, AppLogic::EditorSession *session,
    int64_t ui_elapsed_ms, const Rendering::AnimationTicks *anim_ticks,
    bool top_modal_active, bool op_running) {
  auto *ui = ctx.ui;
  auto *sr = ctx.settings_registry;
  auto *app_settings = sr ? &sr->getAppSettings() : nullptr;
  auto *view_settings = sr ? &sr->getViewSettings() : nullptr;
  const auto *technical_items = sr ? &sr->getTechnicalItems() : nullptr;
  const bool registries_busy =
      op_running && ctx.operation_coordinator &&
      ctx.operation_coordinator->locksClientRegistries();

  if (ui && ui->ribbon_controller) {
    ImGui::BeginDisabled(top_modal_active);
    ui->ribbon_controller->Render(registries_busy);
    ImGui::EndDisabled();
  }

  ImGui::BeginDisabled(top_modal_active);

  auto *current_map = session ? session->getMap() : nullptr;
  const auto *client_data =
      (registries_busy || !ctx.version_manager)
          ? nullptr
          : ctx.version_manager->getClientData();
  auto *sprite_manager =
      (registries_busy || !ctx.version_manager)
          ? nullptr
          : ctx.version_manager->getSpriteManager();

  if (current_map && ui) {
    if (ui->map_panel && ui->minimap_window && view_settings) {
      if (!registries_busy) {
        const auto cam_pos = ui->map_panel->getCameraPosition();
        const auto vp_size = ui->map_panel->getViewportSize();
        const float zoom = std::max(0.01f, ui->map_panel->getZoom());
        const int16_t cam_floor = ui->map_panel->getCurrentFloor();
        const float offset_tiles =
            Core::FloorIterator::getFloorOffset(cam_floor, cam_floor) /
            Config::Rendering::TILE_SIZE;
        ui->minimap_window->syncWithCamera(
            cam_pos.x + offset_tiles, cam_pos.y + offset_tiles, cam_floor,
            vp_size.x / (Config::Rendering::TILE_SIZE * zoom),
            vp_size.y / (Config::Rendering::TILE_SIZE * zoom));
        ui->minimap_window->setViewSettings(view_settings);
      }
      ui->minimap_window->render(&view_settings->show_minimap_window);
    }

    PropertiesWiring::processBrowseTileFrame(ctx, session, op_running,
                                             registries_busy);

    if (ui->palette_window_manager) {
      ui->palette_window_manager->renderAllWindows(registries_busy);
    }
    if (ui->brush_settings_panel && view_settings) {
      ui->brush_settings_panel->render(&view_settings->show_brush_settings,
                                       registries_busy);
    }
  }

  if (session && (client_data || registries_busy)) {
    if (ui && ui->search_results_panel) {
      const UI::Panels::SearchResultsPanelRenderContext panel_ctx{
          .state = registries_busy ? nullptr : &session->getSearchState(),
          .client_data = client_data,
          .sprite_manager = sprite_manager,
          .technical_items = registries_busy ? nullptr : technical_items,
          .current_mutation_epoch = session->getMapMutationEpoch(),
          .animation_mode = app_settings ? app_settings->uiAnimationMode
                                         : UiAnimationMode::OnHover,
          .elapsed_ms = ui_elapsed_ms,
      };
      const auto action = ui->search_results_panel->render(panel_ctx);
      if (!op_running) {
        if (!ui->search_results_panel->isOpen() &&
            session->getSearchPulseTarget().active) {
          session->dismissSearchCanvasPulse();
        }
        if (!std::holds_alternative<std::monostate>(action) &&
            ctx.search_mediator) {
          ctx.search_mediator->handleSearchResultsAction(action);
        }
      }
    }

    if (ctx.dialogs && !registries_busy) {
      const UI::Dialogs::FindItemDialogRenderContext find_ctx{
          .client_data = client_data,
          .sprite_manager = sprite_manager,
          .brush_registry =
              ctx.brush_system ? &ctx.brush_system->getRegistry() : nullptr,
          .technical_items = technical_items,
          .catalog_service =
              (ui && ui->search_controller)
                  ? &ui->search_controller->getCatalogService()
                  : nullptr,
          .app_settings = app_settings,
      };
      auto result = ctx.dialogs->find_item.render(find_ctx);
      if (!op_running) {
        if (ctx.dialogs->find_item.consumeSettingsDirty() && sr) {
          sr->save();
        }
        if (!std::holds_alternative<std::monostate>(result)) {
          if (ctx.dialogs->entity_properties_controller.ownsFindItemPicker()) {
            (void)ctx.dialogs->entity_properties_controller
                .handleFindItemResult(
                    result,
                    PropertiesWiring::buildEntityProcessContext(ctx, session,
                                                                anim_ticks));
          } else if (ctx.search_mediator) {
            ctx.search_mediator->handleFindItemResult(std::move(result));
          }
        }
      }
    }
  } else if (!registries_busy && ctx.dialogs &&
             ctx.dialogs->find_item.isOpen()) {
    ctx.dialogs->find_item.close(app_settings);
    if (ctx.dialogs->find_item.consumeSettingsDirty() && sr) {
      sr->save();
    }
  }

  if (ctx.replace_mediator && !registries_busy) {
    ctx.replace_mediator->renderEditorWindow(session, client_data,
                                             sprite_manager, op_running);
  }
  ImGui::EndDisabled();
}

void RenderOrchestrator::renderDialogs(
    const AppWiringContext &ctx, const Rendering::AnimationTicks *anim_ticks,
    bool top_modal_active, bool op_running) {
  if (!ctx.dialogs) {
    return;
  }
  auto &dialogs = *ctx.dialogs;
  auto *ui = ctx.ui;
  auto *sr = ctx.settings_registry;
  auto *app_settings = sr ? &sr->getAppSettings() : nullptr;
  auto *config = sr ? &sr->getConfig() : nullptr;
  auto *active =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  const bool registries_busy =
      op_running && ctx.operation_coordinator &&
      ctx.operation_coordinator->locksClientRegistries();
  const auto *client_data =
      (registries_busy || !ctx.version_manager)
          ? nullptr
          : ctx.version_manager->getClientData();
  auto *sprite_manager =
      (registries_busy || !ctx.version_manager)
          ? nullptr
          : ctx.version_manager->getSpriteManager();
  const auto *client_version =
      ctx.version_manager ? ctx.version_manager->getLoadedClientSnapshot()
                          : nullptr;
  const auto *zone_codecs =
      (ui && ui->map_operations) ? ui->map_operations->getZoneCodecRegistry()
                                 : nullptr;

  ImGui::BeginDisabled(top_modal_active);

  if (!op_running) {
    auto *mutable_client_data = ctx.version_manager
                                    ? ctx.version_manager->getMutableClientData()
                                    : nullptr;
    dialogs.import_controller.processResult({
        .tab_manager = ctx.tab_manager,
        .client_data = mutable_client_data,
        .client_version = client_version,
        .zone_codecs = zone_codecs,
        .brush_registry =
            ctx.brush_system ? &ctx.brush_system->getRegistry() : nullptr,
        .tileset_service =
            ctx.brush_system ? &ctx.brush_system->getTilesetService() : nullptr,
        .rendering_manager = ctx.rendering_manager,
        .dialog = &dialogs.import_map,
        .map_panel = ui ? ui->map_panel.get() : nullptr,
        .palette_window_manager =
            ui ? ui->palette_window_manager.get() : nullptr,
        .minimap_window = ui ? ui->minimap_window.get() : nullptr,
        .feedback = ctx.feedback_service,
        .operation_runner = ctx.operation_coordinator,
    });

    dialogs.import_monsters_controller.processResult(
        {.tab_manager = ctx.tab_manager,
         .client_data = mutable_client_data,
         .rendering_manager = ctx.rendering_manager,
         .dialog = &dialogs.import_monsters,
         .brush_registry =
             ctx.brush_system ? &ctx.brush_system->getRegistry() : nullptr,
         .tileset_service =
             ctx.brush_system ? &ctx.brush_system->getTilesetService() : nullptr,
         .on_catalog_mutated =
             [pwm = ui ? ui->palette_window_manager.get() : nullptr]() {
               if (pwm) {
                 pwm->refreshAfterCatalogMutation();
               }
             },
         .feedback = ctx.feedback_service,
         .operation_runner = ctx.operation_coordinator});

    dialogs.export_minimap_controller.processResult(
        {.session_id = active ? active->getID() : 0u,
         .map = active ? active->getMap() : nullptr,
         .client_data = client_data,
         .app_settings = app_settings,
         .config = config,
         .dialog = &dialogs.export_minimap,
         .feedback = ctx.feedback_service,
         .operation_runner = ctx.operation_coordinator});
  } else {
    (void)dialogs.import_map.render();
    (void)dialogs.import_monsters.render();
    (void)dialogs.export_minimap.render(nullptr);
  }

  dialogs.preferences.render();
  dialogs.client_config.render(dialogs.client_config_controller);

  if (ui && ui->map_operations) {
    auto &popup = ui->map_operations->getCompatibilityPopup();
    popup.render();

    if (!op_running && popup.hasResult()) {
      const auto result = popup.consumeResult();
      const auto map_path = popup.getMapPath();

      switch (result) {
      case UI::MapCompatibilityPopup::Result::ForceLoad: {
        const std::string utf8_path = Utils::fromUtf8Path(map_path);
        spdlog::info("Force loading incompatible map: {}", utf8_path);
        ui->map_operations->requestDeferredMapLoad(
            map_path, ui->map_operations->getCurrentVersion());
        break;
      }
      case UI::MapCompatibilityPopup::Result::LoadWithNewClient:
        if (popup.isIntentMismatch() && ctx.close_flow) {
          spdlog::info(
              "Switching client / closing maps from MapCompatibilityPopup");
          ctx.close_flow->requestClientSwitch(std::nullopt);
        } else {
          spdlog::info(
              "Opening Client Configuration from MapCompatibilityPopup");
          DialogCallbackWiring::openClientConfiguration(
              ctx.state_manager, ctx.version_manager, ctx.dialogs);
        }
        break;
      case UI::MapCompatibilityPopup::Result::Cancel:
      case UI::MapCompatibilityPopup::Result::None:
        break;
      }
    }
  }

  if (!registries_busy) {
    PropertiesWiring::processDialogsFrame(ctx, active, anim_ticks,
                                          /*read_only=*/op_running);
    dialogs.set_outfit.render(client_data, sprite_manager, op_running);

    if (!op_running) {
      dialogs.bulk_spawn_controller.processFrame(
          Presentation::BulkSpawnDialogController::ProcessContext{
              .dialog = &dialogs.bulk_spawn_value,
              .document = active,
              .history = active,
              .active_session_id = active ? active->getID() : 0u,
              .show_notifications = true,
              .feedback = ctx.feedback_service,
          });
    } else {
      (void)dialogs.bulk_spawn_value.render();
    }

    if (!active || !active->getMap()) {
      if (!op_running && dialogs.spawn_validator_dialog.isOpen()) {
        dialogs.spawn_validator_dialog.detachMap();
        dialogs.spawn_validator_dialog.close();
      }
    } else if (dialogs.spawn_validator_dialog.isOpen()) {
      const auto active_sid = active->getID();
      UI::SpawnValidatorDialog::Context sv_ctx{
          .map = active->getMap(),
          .history = op_running ? nullptr : &active->getHistoryManager(),
          .client_data = client_data,
          .session_id = active_sid,
          .read_only = op_running,
          .feedback_sink = op_running ? nullptr : ctx.feedback_service,
          .on_jump_to_pos =
              op_running
                  ? std::function<void(const Domain::Position &)>{}
                  : std::function<void(const Domain::Position &)>(
                        [mp = ui ? ui->map_panel.get() : nullptr](
                            const Domain::Position &pos) {
                          if (mp) {
                            mp->centerOnTile(pos);
                          }
                        }),
          .on_edit_spawn =
              op_running
                  ? std::function<void(Domain::Spawn *,
                                       const Domain::Position &)>{}
                  : std::function<void(Domain::Spawn *,
                                       const Domain::Position &)>(
                        [&ctx](Domain::Spawn *spawn,
                               const Domain::Position &pos) {
                          if (!spawn) return;
                          (void)PropertiesWiring::openEntityProperties(
                              ctx,
                              Services::Properties::PropertyTarget{
                                  .kind = Services::Properties::
                                      PropertyTargetKind::Spawn,
                                  .pos = pos,
                                  .instance_id = spawn->getInstanceId(),
                              });
                        }),
          .on_edit_creature =
              op_running
                  ? std::function<void(Domain::Creature *, const std::string &,
                                       const Domain::Position &)>{}
                  : std::function<void(Domain::Creature *, const std::string &,
                                       const Domain::Position &)>(
                        [&ctx](Domain::Creature *creature,
                               const std::string & /*name*/,
                               const Domain::Position &pos) {
                          if (!creature) return;
                          (void)PropertiesWiring::openEntityProperties(
                              ctx,
                              Services::Properties::PropertyTarget{
                                  .kind = Services::Properties::
                                      PropertyTargetKind::Creature,
                                  .pos = pos,
                                  .instance_id = creature->getInstanceId(),
                              });
                        }),
          .on_tiles_mutated =
              op_running
                  ? std::function<void(std::span<const Domain::Position>)>{}
                  : std::function<void(std::span<const Domain::Position>)>(
                        [tabs = ctx.tab_manager, active_sid](
                            std::span<const Domain::Position> positions) {
                          if (!tabs || positions.empty()) {
                            return;
                          }
                          if (auto *live = tabs->findSessionById(active_sid)) {
                            live->notifyTilesMutated(positions);
                          }
                        }),
      };
      dialogs.spawn_validator_dialog.render(sv_ctx);
    }

    dialogs.remove_unreachable_controller.processFrame(
        dialogs.remove_unreachable_dialog,
        Presentation::RemoveUnreachableTilesController::Context{
            .tab_manager = ctx.tab_manager,
            .client_data = client_data,
            .client_version = client_version,
            .zone_codecs = zone_codecs,
            .rendering_manager = ctx.rendering_manager,
            .minimap_window = ui ? ui->minimap_window.get() : nullptr,
            .feedback = ctx.feedback_service,
            .operation_runner = ctx.operation_coordinator,
        },
        op_running);

    if (ctx.replace_mediator) {
      ctx.replace_mediator->renderModals(active, client_data, sprite_manager,
                                         op_running);
    }

    dialogs.map_parity_validator_controller.render();
  }

  ImGui::EndDisabled();

  bool show_progress_modal = false;
  bool progress_modal_open = false;
  if (ctx.operation_coordinator) {
    (void)ctx.operation_coordinator->pollProgressSnapshot(
        progress_snapshot_job_id_, progress_snapshot_version_,
        progress_snapshot_);
    show_progress_modal =
        ctx.operation_coordinator->shouldShowProgressModal();
    const auto modal_res =
        dialogs.progress_modal.render(progress_snapshot_, show_progress_modal);
    progress_modal_open = modal_res.is_open || dialogs.progress_modal.isOpen();
    if (modal_res.cancel_requested) {
      ctx.operation_coordinator->requestCancel();
    }
  }

  if (ctx.feedback_service && !op_running && !show_progress_modal &&
      !progress_modal_open) {
    dialogs.feedback_modal_host.render(*ctx.feedback_service);
  }
}

void RenderOrchestrator::endFrame(const AppWiringContext &ctx) {
  ImGui::Render();
  if (ctx.rendering_manager && ctx.rendering_manager->isGpuInitialized()) {
    ctx.rendering_manager->flushPendingOverlayUploads();
    auto *frame_ctx = ctx.rendering_manager->getFrameContext();
    if (ctx.platform_manager && frame_ctx) {
      ctx.platform_manager->getImGuiBackend().prepareDrawData(*frame_ctx);
    }
    if (ctx.rendering_manager->beginSwapchainRenderPass(0.08f, 0.08f, 0.10f,
                                                        1.0f)) {
      if (ctx.platform_manager && frame_ctx) {
        ctx.platform_manager->getImGuiBackend().renderDrawData(*frame_ctx);
      }
    }
    ctx.rendering_manager->endSwapchainRenderPassAndSubmit();
  }
}

} // namespace MapEditor
