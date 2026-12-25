#include "Application/Frame/RenderOrchestrator.h"
#include "Application/AppStateManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/DialogContainer.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Controllers/StartupController.h"
#include "Platform/GlfwWindow.h"
#include "Platform/ImGuiBackend.h"
#include "Core/Config.h"
#include "Presentation/Dialogs/CleanupController.h"
#include "Presentation/Dialogs/ExportMinimapController.h"
#include "Presentation/Dialogs/ImportMapController.h"
#include "Presentation/Dialogs/ImportMonstersController.h"
#include "Presentation/MainWindow.h"
#include "Presentation/NotificationHelper.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/ViewSettings.h"
#include "UI/Dialogs/AdvancedSearchDialog.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include "UI/Dialogs/UnsavedChangesModal.h"
#include "UI/Map/MapPanel.h"
#include "UI/Panels/BrushSettingsPanel.h"
#include "UI/Ribbon/Panels/FilePanel.h"
#include "UI/Ribbon/RibbonController.h"
#include "UI/Widgets/SearchResultsWidget.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"
#include <filesystem>
#include <glad/glad.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <span>
#include <vector>

// ImGuiToast integration
#include "ImGuiNotify.hpp"
namespace MapEditor {

void RenderOrchestrator::render(Context &ctx) {
  beginFrame(ctx);

  auto *session = ctx.tab_manager->getActiveSession();

  // Render tiled background for Startup state only
  if (ctx.state_manager->isInState(AppStateManager::State::Startup)) {
    background_renderer_.tryLoad(); // Lazy load on first use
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
  if (ctx.state_manager->isInState(AppStateManager::State::Editor)) {

    // Calculate independent animation ticks for items and creatures
    Rendering::AnimationTicks anim_ticks;
    if (session) {
      auto now = std::chrono::steady_clock::now();
      int64_t frame_time =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              now.time_since_epoch())
              .count();
      const bool anim_items =
          !ctx.view_settings || ctx.view_settings->animate_items;
      const bool anim_creatures =
          !ctx.view_settings || ctx.view_settings->animate_creatures;
      anim_ticks = Rendering::AnimationTicks::calculate(
          anim_items ? frame_time : 0, anim_creatures ? frame_time : 0);
    }

    // Update FilePanel state
    if (ctx.file_panel) {
      ctx.file_panel->SetHasActiveSession(session != nullptr);
    }

    auto *current_map = session ? session->getMap() : nullptr;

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

    // Render main window (Editor only now)
    ctx.main_window->renderEditor(current_map, ctx.rendering_manager,
                                  &anim_ticks);

    renderEditorState(ctx, session);
  }

  renderDialogs(ctx);

  renderNotifications();
  endFrame(ctx);
}

void RenderOrchestrator::beginFrame(Context &ctx) {
  ctx.imgui_backend->newFrame();
}

void RenderOrchestrator::renderEditorState(Context &ctx,
                                           AppLogic::EditorSession *session) {
  // Render ribbon
  if (ctx.ribbon) {
    ctx.ribbon->Render();
  }

  auto *current_map = session ? session->getMap() : nullptr;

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

    // Browse tile window
    if (ctx.view_settings->show_browse_tile) {
      ctx.browse_tile->setSelection(&session->getSelectionService());
    }
    ctx.browse_tile->render(&ctx.view_settings->show_browse_tile);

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
}

void RenderOrchestrator::renderDialogs(Context &ctx) {
  auto &dialogs = *ctx.dialogs;

  // Unsaved changes modal
  auto modal_result = dialogs.unsaved_changes.render();
  switch (modal_result) {
  case UI::UnsavedChangesModal::Result::Save: {
    bool can_close = *ctx.pending_close_all
                         ? !ctx.tab_manager->hasUnsavedChanges()
                         : (ctx.tab_manager->getActiveSession() &&
                            !ctx.tab_manager->getActiveSession()->isModified());
    if (can_close) {
      if (*ctx.pending_close_all) {
        *ctx.pending_close_all = false;
        if (ctx.on_perform_version_switch)
          ctx.on_perform_version_switch();
      } else {
        if (ctx.on_request_close_tab)
          ctx.on_request_close_tab(ctx.get_active_tab_index());
      }
    }
    break;
  }
  case UI::UnsavedChangesModal::Result::Discard:
    if (*ctx.pending_close_all) {
      *ctx.pending_close_all = false;
      if (ctx.on_perform_version_switch)
        ctx.on_perform_version_switch();
    } else {
      if (ctx.on_request_close_tab)
        ctx.on_request_close_tab(ctx.get_active_tab_index());
    }
    break;
  case UI::UnsavedChangesModal::Result::Cancel:
    *ctx.pending_close_all = false;
    if (ctx.version_manager) {
      ctx.version_manager->clearPendingSwitchTarget();
    }
    break;
  case UI::UnsavedChangesModal::Result::None:
    break;
  }

  // Import map dialog
  dialogs.import_controller.processResult(
      {ctx.tab_manager, ctx.version_manager->getClientData(),
       ctx.rendering_manager, // Pass rendering_manager instead of renderer
       &dialogs.import_map});

  // Import monsters/NPCs (spawns.xml) dialog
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

  dialogs.map_properties.render();
  dialogs.set_outfit.render();

  // Cleanup confirmation
  dialogs.cleanup_controller.processResult(
      {ctx.tab_manager, ctx.version_manager->getClientData(),
       ctx.rendering_manager, // Pass rendering_manager instead of renderer
       &dialogs.cleanup_confirm, ctx.brush_system});

  // Spawn Validator window (Map -> Validate Spawns...)
  {
    auto *active = ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
    if (!active || !active->getMap()) {
      if (dialogs.spawn_validator_dialog.isOpen()) {
        dialogs.spawn_validator_dialog.detachMap();
        dialogs.spawn_validator_dialog.close();
      }
    } else if (dialogs.spawn_validator_dialog.isOpen()) {
      UI::SpawnValidatorDialog::Context sv_ctx{
          .map = active->getMap(),
          .history = &active->getHistoryManager(),
          .client_data =
              ctx.version_manager ? ctx.version_manager->getClientData() : nullptr,
          .on_jump_to_pos = [mp = ctx.map_panel](const Domain::Position &pos) {
            if (mp) mp->setCameraCenter(pos.x, pos.y, pos.z);
          },
          .on_edit_spawn = [mw = ctx.main_window](Domain::Spawn *spawn,
                                                  const Domain::Position &pos) {
            if (mw && spawn) mw->openSpawnPropertiesDialog(spawn, pos);
          },
          .on_edit_creature = [mw = ctx.main_window](Domain::Creature *creature,
                                                     const std::string &name,
                                                     const Domain::Position &pos) {
            if (mw && creature) mw->openCreaturePropertiesDialog(creature, name, pos);
          },
          .on_tiles_mutated = [active](std::span<const Domain::Position> positions) {
            if (active && !positions.empty()) {
              active->notifyTilesMutated(positions);
            }
          },
          .on_notify = [](int type, const std::string &msg) {
            Presentation::showNotification(type, msg);
          },
      };
      dialogs.spawn_validator_dialog.render(sv_ctx);
    }
  }

  // Advanced Search dialog (Ctrl+F)
  if (ctx.advanced_search_dialog) {
    ctx.advanced_search_dialog->render();
  }

  // Search Results widget (dockable)
  if (ctx.search_results_widget && ctx.view_settings) {
    ctx.search_results_widget->render(&ctx.view_settings->show_search_results);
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

  // Global Client Configuration dialog (available in both Startup and Editor states)
  dialogs.client_config.render(dialogs.client_config_controller);
}

void RenderOrchestrator::renderNotifications() {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 5.f);
  ImGui::RenderNotifications();
  ImGui::PopStyleVar(1);
}

void RenderOrchestrator::endFrame(Context &ctx) {
  ImGui::Render();

  int w, h;
  ctx.window->getFramebufferSize(w, h);
  glViewport(0, 0, w, h);
  glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);

  ctx.imgui_backend->renderDrawData();
  ctx.window->swapBuffers();
}

} // namespace MapEditor
