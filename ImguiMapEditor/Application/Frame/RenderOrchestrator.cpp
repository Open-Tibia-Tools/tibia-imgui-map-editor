#include "Application/Frame/RenderOrchestrator.h"
#include "Application/AppStateManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/DialogContainer.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/PropertiesWiring.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/SearchController.h"
#include "Controllers/StartupController.h"
#include "Platform/ImGuiBackend.h"
#include "Platform/SdlWindow.h"
#include "Core/Config.h"
#include "Core/UiAnimationMode.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Presentation/Dialogs/BulkSpawnDialogController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Presentation/Dialogs/CleanupController.h"
#include "Presentation/Dialogs/ExportMinimapController.h"
#include "Presentation/Dialogs/ImportMapController.h"
#include "Presentation/Dialogs/ImportMonstersController.h"
#include "Presentation/Dialogs/SearchClearConfirmController.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/SettingsRegistry.h"
#include "Services/ViewSettings.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include "UI/Dialogs/UnsavedChangesModal.h"
#include "UI/Map/MapPanel.h"
#include "UI/Panels/BrushSettingsPanel.h"
#include "UI/Ribbon/Panels/FilePanel.h"
#include "UI/Ribbon/RibbonController.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"
#include <SDL3/SDL.h>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h>
#include <span>
#include <spdlog/spdlog.h>
#include <utility>
#include <variant>
#include <vector>

namespace MapEditor {

namespace {

[[nodiscard]] PropertiesWiring::Context makePropertiesContext(
    const RenderOrchestrator::Context &ctx,
    const Rendering::AnimationTicks *anim_ticks = nullptr) noexcept {
  return PropertiesWiring::Context{
      .tab_manager = ctx.tab_manager,
      .version_manager = ctx.version_manager,
      .app_settings = ctx.app_settings,
      .view_settings = ctx.view_settings,
      .brush_system = ctx.brush_system,
      .brush_controller = ctx.brush_controller,
      .mode_coordinator = ctx.mode_coordinator,
      .rendering_manager = ctx.rendering_manager,
      .map_panel = ctx.map_panel,
      .minimap = ctx.minimap,
      .browse_tile = ctx.browse_tile,
      .palette_window_manager = ctx.palette_window_manager,
      .search_controller = ctx.search_controller,
      .dialogs = ctx.dialogs,
      .clipboard = ctx.clipboard,
      .technical_items = ctx.technical_items,
      .anim_ticks = anim_ticks,
      .on_replace_selected_tiles = ctx.on_replace_selected_tiles,
  };
}

} // namespace

void RenderOrchestrator::render(Context &ctx) {
  beginFrame(ctx);

  auto *session = ctx.tab_manager->getActiveSession();

  // Render tiled background for Startup state only
  if (ctx.state_manager->isInState(AppStateManager::State::Startup)) {
    auto *gpu_device =
        (ctx.rendering_manager && ctx.rendering_manager->isGpuInitialized())
            ? ctx.rendering_manager->getGpuDevice()
            : nullptr;
    background_renderer_.tryLoad(gpu_device); // Lazy load on first use
    background_renderer_.render();
  }

  // Render StartupDialog during Startup state
  if (ctx.state_manager->isInState(AppStateManager::State::Startup) &&
      ctx.startup_dialog && ctx.startup_controller) {
    const auto &recent_maps = ctx.startup_controller->getRecentMaps();
    auto matched_index = ctx.startup_controller->getMatchedClientIndex();
    ctx.startup_dialog->render(recent_maps, matched_index);
  }

  // Only render MainWindow in Editor state
  // (Startup state is handled by StartupDialog directly)
  Rendering::AnimationTicks anim_ticks;
  if (ctx.state_manager->isInState(AppStateManager::State::Editor)) {
    // Calculate independent animation ticks for items and creatures
    int64_t ui_elapsed_ms = 0;
    if (session) {
      auto now = std::chrono::steady_clock::now();
      int64_t frame_time =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              now.time_since_epoch())
              .count();
      ui_elapsed_ms = frame_time;
      const bool anim_items =
          !ctx.view_settings || ctx.view_settings->animate_items;
      const bool anim_creatures =
          !ctx.view_settings || ctx.view_settings->animate_creatures;
      anim_ticks = Rendering::AnimationTicks::calculate(
          anim_items ? frame_time : 0, anim_creatures ? frame_time : 0);
    }

    // Suppress canvas RMB while/after FindItemDialog double-right-click Select
    // Item dismissal so MapContextMenu never opens on button release.
    if (ctx.map_panel) {
      const bool suppress_rmb =
          ctx.dialogs && ctx.dialogs->find_item.shouldSuppressCanvasRightClick();
      ctx.map_panel->setSuppressRightClick(suppress_rmb);
    }

    // Update FilePanel state
    if (ctx.file_panel) {
      ctx.file_panel->SetHasActiveSession(session != nullptr);
    }

    auto *current_map = session ? session->getMap() : nullptr;
    const auto *client_version =
        ctx.version_manager ? ctx.version_manager->getLoadedClientSnapshot()
                            : nullptr;
    if (ctx.rendering_manager) {
      ctx.rendering_manager->setClientVersion(client_version);
    }
    if (current_map && ctx.version_manager &&
        ctx.version_manager->getSpriteManager()) {
      ctx.version_manager->getSpriteManager()->setActiveFluidMapping(
          current_map->getFormatProfile().fluid_mapping);
    }

    // Derive active house highlight ID live from active House/HouseExit brush (Redux parity)
    if (ctx.rendering_manager) {
      uint32_t active_house_id = 0;
      if (ctx.brush_controller) {
        if (const auto *brush = ctx.brush_controller->getCurrentBrush()) {
          if (brush->getType() == Brushes::BrushType::House) {
            active_house_id = ctx.brush_controller->getHouseBrush()->getHouseId();
          } else if (brush->getType() == Brushes::BrushType::HouseExit) {
            active_house_id =
                ctx.brush_controller->getHouseExitBrush()->getHouseId();
          }
        }
      }
      ctx.rendering_manager->setCurrentHouseId(active_house_id);
    }

    // Sync non-destructive Replace preview overlay before map canvas renders
    if (ctx.on_sync_replace_preview) {
      auto *cd =
          ctx.version_manager ? ctx.version_manager->getClientData() : nullptr;
      ctx.on_sync_replace_preview(session, cd);
    }

    // Render main window (Editor only now) & dispatch any BE-7 context action
    const UI::MapContextAction context_action = ctx.main_window->renderEditor(
        current_map, ctx.rendering_manager, &anim_ticks);
    if (!std::holds_alternative<std::monostate>(context_action) && session) {
      const auto prop_ctx = makePropertiesContext(ctx, &anim_ticks);
      (void)Presentation::MapContextActionDispatcher::dispatch(
          context_action,
          PropertiesWiring::buildContextMenuDispatchContext(prop_ctx, *session));
    }

    renderEditorState(ctx, session, ui_elapsed_ms, &anim_ticks);
  } else {
    if (ctx.on_sync_replace_preview) {
      ctx.on_sync_replace_preview(nullptr, nullptr);
    }
    if (ctx.dialogs && ctx.dialogs->replace_dialog.isOpen()) {
      ctx.dialogs->replace_dialog.close();
    }
    if (ctx.dialogs && ctx.dialogs->oklab_tuning_dialog.isOpen()) {
      ctx.dialogs->oklab_tuning_dialog.close();
    }
  }

  renderDialogs(ctx, &anim_ticks);

  const bool want_crosshair =
      ctx.state_manager &&
      ctx.state_manager->isInState(AppStateManager::State::Editor) &&
      ctx.dialogs &&
      ctx.dialogs->entity_properties_controller.isPickingTeleportDestination() &&
      ctx.map_panel && ctx.map_panel->wantsCrosshairCursor();
  if (ctx.imgui_backend) {
    ctx.imgui_backend->setCrosshairCursorOverride(want_crosshair);
  }

  endFrame(ctx);
}

void RenderOrchestrator::shutdown() noexcept {
  background_renderer_.shutdown();
  active_cmd_ = nullptr;
}

void RenderOrchestrator::beginFrame(Context &ctx) {
  active_cmd_ = nullptr;
  if (ctx.rendering_manager && ctx.rendering_manager->isGpuInitialized()) {
    auto *gpu_device = ctx.rendering_manager->getGpuDevice();
    auto *pipeline_cache = ctx.rendering_manager->getPipelineCache();
    auto *staging_ring = ctx.rendering_manager->getStagingRing();
    auto *frame_ctx = ctx.rendering_manager->getFrameContext();

    SDL_GPUCommandBuffer *cmd =
        (gpu_device && gpu_device->isValid())
            ? SDL_AcquireGPUCommandBuffer(gpu_device->handle())
            : nullptr;
    if (!cmd) {
      spdlog::error(
          "RenderOrchestrator::beginFrame: SDL_AcquireGPUCommandBuffer failed: {}",
          SDL_GetError());
    } else {
      active_cmd_ = cmd;
      if (staging_ring) {
        (void)staging_ring->mapBatch(true);
      }
      if (frame_ctx) {
        frame_ctx->beginFrame(gpu_device->handle(), cmd, staging_ring);
      }
    }

    if (ctx.map_panel) {
      ctx.map_panel->setGpuContext(gpu_device, pipeline_cache, staging_ring,
                                   frame_ctx);
    }
    if (ctx.minimap) {
      ctx.minimap->setGpuContext(gpu_device, pipeline_cache, staging_ring,
                                 frame_ctx);
    }
    if (ctx.ingame_box) {
      ctx.ingame_box->setGpuContext(gpu_device, pipeline_cache, staging_ring,
                                    frame_ctx);
    }
  }

  if (ctx.app_settings) {
    ctx.imgui_backend->setTheme(ctx.app_settings->theme);
  }
  ctx.imgui_backend->newFrame();
  if (ctx.app_settings) {
    UI::setActiveSlotStyle(ctx.app_settings->slotStyle);
  }
  if (ctx.hotkey_controller) {
    const bool is_editor =
        ctx.state_manager &&
        ctx.state_manager->isInState(AppStateManager::State::Editor);
    ctx.hotkey_controller->processImGuiInput(is_editor);
  }
}

void RenderOrchestrator::renderEditorState(
    Context &ctx, AppLogic::EditorSession *session, int64_t ui_elapsed_ms,
    const Rendering::AnimationTicks *anim_ticks) {
  // Render ribbon
  if (ctx.ribbon) {
    ctx.ribbon->Render();
  }

  auto *current_map = session ? session->getMap() : nullptr;
  auto *client_data =
      ctx.version_manager ? ctx.version_manager->getClientData() : nullptr;
  auto *sprite_manager =
      ctx.version_manager ? ctx.version_manager->getSpriteManager() : nullptr;

  if (current_map) {
    // Sync minimap with parallax-adjusted main camera visible rect
    const auto cam_pos = ctx.map_panel->getCameraPosition();
    const auto vp_size = ctx.map_panel->getViewportSize();
    const float zoom = std::max(0.01f, ctx.map_panel->getZoom());
    const int16_t cam_floor = ctx.map_panel->getCurrentFloor();
    const float offset_tiles =
        Rendering::FloorIterator::getFloorOffset(cam_floor, cam_floor) /
        Config::Rendering::TILE_SIZE;
    ctx.minimap->syncWithCamera(
        cam_pos.x + offset_tiles, cam_pos.y + offset_tiles, cam_floor,
        vp_size.x / (Config::Rendering::TILE_SIZE * zoom),
        vp_size.y / (Config::Rendering::TILE_SIZE * zoom));
    ctx.minimap->setViewSettings(ctx.view_settings);
    ctx.minimap->render(&ctx.view_settings->show_minimap_window);

    // Browse tile window (orchestrated by BrowseTileController)
    PropertiesWiring::processBrowseTileFrame(
        makePropertiesContext(ctx, anim_ticks), session);

    // Tileset/Palettes widget (brush selection)
    // New PaletteWindowManager - render all category and detached windows
    if (ctx.palette_window_manager) {
      ctx.palette_window_manager->renderAllWindows();
    }

    // Brush settings panel (dockable)
    if (ctx.brush_settings_panel && ctx.view_settings) {
      ctx.brush_settings_panel->render(&ctx.view_settings->show_brush_settings);
    }
  }

  // Strict Editor-only render gate for SearchResultsPanel & FindItemDialog
  if (session && client_data) {
    if (ctx.search_results_panel) {
      const UI::Panels::SearchResultsPanelRenderContext panel_ctx{
          .state = &session->getSearchState(),
          .client_data = client_data,
          .sprite_manager = sprite_manager,
          .technical_items = ctx.technical_items,
          .current_mutation_epoch = session->getMapMutationEpoch(),
          .animation_mode = ctx.app_settings
                                ? ctx.app_settings->uiAnimationMode
                                : UiAnimationMode::OnHover,
          .elapsed_ms = ui_elapsed_ms,
      };
      const auto action = ctx.search_results_panel->render(panel_ctx);
      if (!ctx.search_results_panel->isOpen() &&
          session->getSearchPulseTarget().active) {
        session->dismissSearchCanvasPulse();
      }
      if (!std::holds_alternative<std::monostate>(action) &&
          ctx.on_search_results_action) {
        ctx.on_search_results_action(action);
      }
    }

    if (ctx.dialogs) {
      const UI::Dialogs::FindItemDialogRenderContext find_ctx{
          .client_data = client_data,
          .sprite_manager = sprite_manager,
          .brush_registry =
              ctx.brush_system ? &ctx.brush_system->getRegistry() : nullptr,
          .technical_items = ctx.technical_items,
          .catalog_service =
              ctx.search_controller
                  ? &ctx.search_controller->getCatalogService()
                  : nullptr,
          .app_settings = ctx.app_settings,
      };
      auto result = ctx.dialogs->find_item.render(find_ctx);
      if (ctx.dialogs->find_item.consumeSettingsDirty() &&
          ctx.settings_registry) {
        ctx.settings_registry->save();
      }
      if (!std::holds_alternative<std::monostate>(result)) {
        if (ctx.dialogs->entity_properties_controller.ownsFindItemPicker()) {
          const auto prop_ctx = makePropertiesContext(ctx, anim_ticks);
          (void)ctx.dialogs->entity_properties_controller.handleFindItemResult(
              result,
              PropertiesWiring::buildEntityProcessContext(prop_ctx, session));
        } else if (ctx.on_find_item_result) {
          ctx.on_find_item_result(std::move(result));
        }
      }
    }
  } else if (ctx.dialogs && ctx.dialogs->find_item.isOpen()) {
    ctx.dialogs->find_item.close(ctx.app_settings);
    if (ctx.dialogs->find_item.consumeSettingsDirty() &&
        ctx.settings_registry) {
      ctx.settings_registry->save();
    }
  }

  // Strict Editor-only render gate for Advanced Replace Tool window
  if (ctx.on_render_replace_window) {
    ctx.on_render_replace_window(session, client_data, sprite_manager);
  }
}

void RenderOrchestrator::renderDialogs(
    Context &ctx, const Rendering::AnimationTicks *anim_ticks) {
  auto &dialogs = *ctx.dialogs;

  // Unsaved changes modal (async save/discard callbacks drive completion)
  if (dialogs.unsaved_changes.render() ==
          UI::UnsavedChangesModal::Result::Cancel &&
      ctx.version_manager) {
    ctx.version_manager->clearPendingSwitchTarget();
  }

  // Import map dialog
  dialogs.import_controller.processResult(
      {ctx.tab_manager, ctx.version_manager->getClientData(),
       ctx.rendering_manager, // Pass rendering_manager instead of renderer
       &dialogs.import_map});

  // Import monsters/NPCs (definitions / spawns XML) dialog
  dialogs.import_monsters_controller.processResult(
      {ctx.tab_manager,
       ctx.version_manager ? ctx.version_manager->getClientData() : nullptr,
       ctx.rendering_manager, &dialogs.import_monsters});
  {
    auto *active = ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    dialogs.export_minimap_controller.processResult(
        {active ? active->getMap() : nullptr,
         ctx.version_manager ? ctx.version_manager->getClientData() : nullptr,
         ctx.app_settings, ctx.config, &dialogs.export_minimap});
  }
  dialogs.preferences.render();

  {
    auto *active =
        ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    PropertiesWiring::processDialogsFrame(makePropertiesContext(ctx, anim_ticks),
                                          active);
  }
  dialogs.set_outfit.render();

  // Cleanup confirmation
  dialogs.cleanup_controller.processResult(
      {ctx.tab_manager, ctx.version_manager->getClientData(),
       ctx.rendering_manager, // Pass rendering_manager instead of renderer
       &dialogs.cleanup_confirm, ctx.brush_system});

  // Search Results clear-item-properties confirmation
  {
    auto *active =
        ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    dialogs.search_clear_controller.processFrame(
        Presentation::SearchClearConfirmController::ProcessContext{
            .dialog = &dialogs.search_clear_confirm,
            .map = active ? active->getMap() : nullptr,
            .history = active ? &active->getHistoryManager() : nullptr,
            .active_session_id = active ? active->getID() : 0u,
            .on_mutated =
                [active](std::span<const Domain::Position> mutated,
                         size_t /*cleared_count*/) {
                  if (active && !mutated.empty()) {
                    active->notifyTilesMutated(mutated);
                  }
                },
            .show_notifications = true,
        });
  }

  // Selection bulk spawn size / spawn timer modal
  {
    auto *active =
        ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    dialogs.bulk_spawn_controller.processFrame(
        Presentation::BulkSpawnDialogController::ProcessContext{
            .dialog = &dialogs.bulk_spawn_value,
            .document = active,
            .history = active,
            .active_session_id = active ? active->getID() : 0u,
            .show_notifications = true,
        });
  }

  // Spawn Validator window (Map -> Validate Spawns...)
  {
    auto *active = ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    if (!active || !active->getMap()) {
      if (dialogs.spawn_validator_dialog.isOpen()) {
        dialogs.spawn_validator_dialog.detachMap();
        dialogs.spawn_validator_dialog.close();
      }
    } else if (dialogs.spawn_validator_dialog.isOpen()) {
      const auto prop_ctx = makePropertiesContext(ctx, anim_ticks);
      UI::SpawnValidatorDialog::Context sv_ctx{
          .map = active->getMap(),
          .history = &active->getHistoryManager(),
          .client_data =
              ctx.version_manager ? ctx.version_manager->getClientData() : nullptr,
          .on_jump_to_pos = [mp = ctx.map_panel](const Domain::Position &pos) {
            if (mp) mp->setCameraCenter(pos.x, pos.y, pos.z);
          },
          .on_edit_spawn = [prop_ctx](Domain::Spawn *spawn,
                                      const Domain::Position &pos) {
            if (!spawn) return;
            (void)PropertiesWiring::openEntityProperties(
                prop_ctx,
                Services::Properties::PropertyTarget{
                    .kind = Services::Properties::PropertyTargetKind::Spawn,
                    .pos = pos,
                    .instance_id = spawn->getInstanceId(),
                });
          },
          .on_edit_creature = [prop_ctx](Domain::Creature *creature,
                                         const std::string & /*name*/,
                                         const Domain::Position &pos) {
            if (!creature) return;
            (void)PropertiesWiring::openEntityProperties(
                prop_ctx,
                Services::Properties::PropertyTarget{
                    .kind = Services::Properties::PropertyTargetKind::Creature,
                    .pos = pos,
                    .instance_id = creature->getInstanceId(),
                });
          },
          .on_tiles_mutated = [active](std::span<const Domain::Position> positions) {
            if (active && !positions.empty()) {
              active->notifyTilesMutated(positions);
            }
          },
          .on_notify = [](int /*type*/, const std::string &msg) {
            spdlog::info("{}", msg);
          },
      };
      dialogs.spawn_validator_dialog.render(sv_ctx);
    }
  }

  // Map compatibility popup (for second map loading)
  if (ctx.map_operations) {
    auto &popup = ctx.map_operations->getCompatibilityPopup();
    popup.render();

    if (popup.hasResult()) {
      auto result = popup.consumeResult();
      auto map_path = popup.getMapPath();

      switch (result) {
      case UI::MapCompatibilityPopup::Result::ForceLoad: {
        const std::string utf8_path = Utils::fromUtf8Path(map_path);
        spdlog::info("Force loading incompatible map: {}", utf8_path);
        ctx.config->addRecentFile(utf8_path);
        // Defer map loading until after frame to avoid mid-frame state changes
        ctx.map_operations->requestDeferredMapLoad(
            map_path, ctx.map_operations->getCurrentVersion());
        break;
      }
      case UI::MapCompatibilityPopup::Result::LoadWithNewClient:
        if (popup.isIntentMismatch() && ctx.on_perform_version_switch) {
          spdlog::info("Switching client / closing maps from MapCompatibilityPopup");
          ctx.on_perform_version_switch();
        } else if (ctx.on_open_client_config) {
          spdlog::info("Opening Client Configuration from MapCompatibilityPopup");
          ctx.on_open_client_config();
        }
        break;
      case UI::MapCompatibilityPopup::Result::Cancel:
      case UI::MapCompatibilityPopup::Result::None:
        break;
      }
    }
  }

  // Replace Tool modals (chance editor, rule name, confirm execute/delete/clear, unsaved rules)
  if (ctx.on_render_replace_modals) {
    auto *active =
        ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    auto *cd =
        ctx.version_manager ? ctx.version_manager->getClientData() : nullptr;
    auto *sm =
        ctx.version_manager ? ctx.version_manager->getSpriteManager() : nullptr;
    ctx.on_render_replace_modals(active, cd, sm);
  }

  // Map Diagnostics window (opened explicitly via Map -> Map Diagnostics...)
  dialogs.map_parity_validator_controller.render();

  // Global Client Configuration dialog (available in both Startup and Editor states)
  dialogs.client_config.render(dialogs.client_config_controller);
}

void RenderOrchestrator::endFrame(Context &ctx) {
  ImGui::Render();

  SDL_GPUCommandBuffer *cmd = active_cmd_;
  active_cmd_ = nullptr;
  if (!ctx.rendering_manager || !ctx.rendering_manager->isGpuInitialized() ||
      !cmd) {
    return;
  }

  auto *gpu_device = ctx.rendering_manager->getGpuDevice();
  auto *staging_ring = ctx.rendering_manager->getStagingRing();
  auto *frame_ctx = ctx.rendering_manager->getFrameContext();
  auto *sdl_window =
      ctx.window ? static_cast<SDL_Window *>(ctx.window->getNativeHandle())
                 : nullptr;

  if (gpu_device && gpu_device->isValid() && sdl_window && frame_ctx) {
    SDL_GPUTexture *swap_tex = nullptr;
    Uint32 sw = 0;
    Uint32 sh = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, sdl_window, &swap_tex, &sw,
                                               &sh)) {
      spdlog::warn("SDL_WaitAndAcquireGPUSwapchainTexture failed: {}",
                   SDL_GetError());
    }

    if (swap_tex != nullptr && sw > 0 && sh > 0) {
      const SDL_GPUTextureFormat swap_fmt =
          SDL_GetGPUSwapchainTextureFormat(gpu_device->handle(), sdl_window);
      frame_ctx->setSwapchainTarget(swap_tex, sw, sh, swap_fmt);
      (void)frame_ctx->flushPendingOverlayUploads();
      if (ctx.imgui_backend) {
        ctx.imgui_backend->prepareDrawData(cmd);
      }

      SDL_GPUColorTargetInfo color_target{};
      color_target.texture = swap_tex;
      color_target.clear_color = SDL_FColor{0.08f, 0.08f, 0.10f, 1.0f};
      color_target.load_op = SDL_GPU_LOADOP_CLEAR;
      color_target.store_op = SDL_GPU_STOREOP_STORE;
      color_target.cycle = false;

      if (SDL_GPURenderPass *pass =
              SDL_BeginGPURenderPass(cmd, &color_target, 1u, nullptr)) {
        frame_ctx->setActiveSwapchainRenderPass(pass);
        if (ctx.imgui_backend) {
          ctx.imgui_backend->renderDrawData(cmd, pass);
        }
        frame_ctx->setActiveSwapchainRenderPass(nullptr);
        SDL_EndGPURenderPass(pass);
      }
    }
  }

  if (staging_ring) {
    staging_ring->unmapAll();
  }
  if (!SDL_SubmitGPUCommandBuffer(cmd)) {
    spdlog::error("SDL_SubmitGPUCommandBuffer failed: {}", SDL_GetError());
  }
  if (frame_ctx) {
    frame_ctx->endFrame();
  }
  if (staging_ring) {
    staging_ring->reset();
  }
  if (ctx.imgui_backend) {
    ctx.imgui_backend->renderPlatformWindows();
  }
}

} // namespace MapEditor
