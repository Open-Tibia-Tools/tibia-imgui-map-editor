#include "SessionWiringService.h"
#include "Application/ClientVersionManager.h"
#include "Application/EditorSession.h"
#include "Domain/ChunkedMap.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Core/ICanvasModeService.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Services/ClientDataService.h"
#include "Services/SecondaryClientData.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ViewSettings.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"
#include <spdlog/spdlog.h>

namespace MapEditor {

AppLogic::EditorSession *SessionWiringService::wireResources(
    std::unique_ptr<Domain::ChunkedMap> map,
    std::unique_ptr<Services::ClientDataService> client_data,
    std::unique_ptr<Services::SpriteManager> sprite_manager,
    const std::filesystem::path &map_path,
    AppLogic::MapOperationHandler *map_operations) {

  // Architecture trace: show what SessionWiringService receives
  spdlog::info("[SessionWiringService] wireResources() called with:");
  spdlog::info("  - map: {} (tiles: {})", map ? "valid" : "null",
               map ? map->getTileCount() : 0);
  spdlog::info("  - client_data: {}",
               client_data ? "valid (OWNERSHIP TRANSFER)" : "null");
  spdlog::info("  - sprite_manager: {}",
               sprite_manager ? "valid (OWNERSHIP TRANSFER)" : "null");
  spdlog::info("  - map_path: {}", Utils::fromUtf8Path(map_path));

  // Step 1: Transfer client data ownership BEFORE opening map
  // so sessions get valid client_data for lighting
  if (client_data) {
    spdlog::info("[SessionWiringService] Step 1: Transferring client_data to "
                 "ClientVersionManager");
    ctx_.version_manager->setClientData(std::move(client_data));
    ctx_.tab_manager->setClientData(ctx_.version_manager->getClientData());
  }

  // Ensure TabManager checks RenderingManager
  ctx_.tab_manager->setRenderingManager(ctx_.rendering_manager);

  // Lock workspace mapping intent on the first opened/created map.
  if (ctx_.version_manager && !ctx_.version_manager->hasWorkspaceMappingIntent() &&
      map) {
    ctx_.version_manager->setWorkspaceMappingIntent(map->getFormatProfile());
  }

  // Step 2: Open map in tab manager
  spdlog::info("[SessionWiringService] Step 2: Opening map in MapTabManager");
  ctx_.tab_manager->openMap(std::move(map), map_path);

  // Step 3: Create renderer using factory and transfer sprite manager ownership
  if (sprite_manager) {
    spdlog::info("[SessionWiringService] Step 3: Transferring sprite_manager "
                 "to ClientVersionManager");
    ctx_.version_manager->setSpriteManager(std::move(sprite_manager));
    if (auto *sm = ctx_.version_manager->getSpriteManager();
        sm && ctx_.rendering_manager) {
      sm->setGpuDevice(ctx_.rendering_manager->getGpuDevice());
    }

    // Create renderer using factory pattern - this is the key DI fix!
    spdlog::info("[SessionWiringService] Step 4: Creating renderer via "
                 "RenderingManager::createRenderer() FACTORY");
    spdlog::info("  - Passing client_data: {}",
                 ctx_.version_manager->getClientData() ? "valid" : "null");
    spdlog::info("  - Passing sprite_manager: {}",
                 ctx_.version_manager->getSpriteManager() ? "valid" : "null");

    auto renderer = ctx_.rendering_manager->createRenderer(
        ctx_.version_manager->getClientData(),
        ctx_.version_manager->getSpriteManager());
    renderer->setViewSettings(ctx_.view_settings);

    spdlog::info(
        "[SessionWiringService] Step 5: Setting renderer on RenderingManager");
    ctx_.rendering_manager->setRenderer(
        std::move(renderer),
        ctx_.version_manager->getSpriteManager() // Wires callback internally
    );

    // Re-attach an already-loaded secondary client (e.g. configured from Preferences on Startup)
    if (ctx_.version_manager->hasSecondaryClient()) {
      auto *vm = ctx_.version_manager;
      if (auto *sm = vm->getSpriteManager()) {
        sm->setSecondarySpriteSourceProvider([vm]() -> IO::ISpriteSource * {
          auto *sec = vm->getSecondaryClient();
          return sec ? sec->getSpriteSource() : nullptr;
        });
      }
      if (ctx_.rendering_manager && ctx_.rendering_manager->getRenderer()) {
        ctx_.rendering_manager->getRenderer()
            ->getTileRenderer()
            .setSecondaryClientProvider([vm]() -> Services::SecondaryClientData * {
              return vm->getSecondaryClient();
            });
        ctx_.rendering_manager->invalidateCache();
      }
      spdlog::info("[SessionWiringService] Re-attached existing secondary client "
                   "to SpriteManager and TileRenderer");
    }

    // Step 6: Update MapOperationHandler resources
    if (map_operations) {
      spdlog::info("[SessionWiringService] Step 6: Updating "
                   "MapOperationHandler existing resources");
      map_operations->setExistingResources(
          ctx_.version_manager->getClientData(),
          ctx_.version_manager->getSpriteManager());
    }
  } else {
    // Second map load - reusing existing client_data/sprite_manager/renderer
    spdlog::info(
        "[SessionWiringService] REUSING existing resources (second map):");
    spdlog::info("  - Existing client_data: {}",
                 ctx_.version_manager->getClientData() ? "valid" : "null");
    spdlog::info("  - Existing sprite_manager: {}",
                 ctx_.version_manager->getSpriteManager() ? "valid" : "null");
    spdlog::info("  - Existing renderer: {}",
                 ctx_.rendering_manager->getRenderer() ? "valid" : "null");
  }

  spdlog::info("[SessionWiringService] wireResources() complete - returning "
               "active session");
  return ctx_.tab_manager->getActiveSession();
}

void SessionWiringService::handleTabSessionSwitch(
    AppLogic::EditorSession *old_session,
    AppLogic::EditorSession *new_session,
    Brushes::BrushController *brush_controller,
    Core::ICanvasModeService &mode_service,
    UI::PaletteWindowManager *palette_window_manager,
    Rendering::RenderingManager *rendering_manager,
    Services::ClientDataService *client_data) {
  if (old_session && old_session != new_session) {
    auto &saved = old_session->getMapBrushState();
    saved = {};
    if (palette_window_manager) {
      palette_window_manager->saveMapSessionState(saved);
    }
    if (brush_controller) {
      brush_controller->saveMapScopedBrushState(saved);
    }
    old_session->getPreviewService().clearPreview();
  }

  Domain::ChunkedMap *new_map = new_session ? new_session->getMap() : nullptr;
  Domain::History::HistoryManager *new_history =
      new_session ? &new_session->getHistoryManager() : nullptr;

  if (palette_window_manager) {
    palette_window_manager->setMapSession(new_map, new_history);
    if (new_session) {
      palette_window_manager->refreshAfterCatalogMutation();
      palette_window_manager->restoreMapSessionState(
          new_session->getMapBrushState());
    }
  }

  if (brush_controller) {
    brush_controller->setPreviewService(
        new_session ? &new_session->getPreviewService() : nullptr);
    brush_controller->setSelectionService(
        new_session ? &new_session->getSelectionService() : nullptr);
    brush_controller->initialize(new_map, new_history,
                                 new_session ? client_data : nullptr);
    if (new_session) {
      mode_service.restoreMapScopedBrushState(new_session->getMapBrushState(),
                                              new_map);
    } else {
      mode_service.resetMapScopedBrushState();
    }
  }

  if (rendering_manager) {
    uint32_t active_house_id = 0;
    if (brush_controller && brush_controller->getCurrentBrush()) {
      const auto type = brush_controller->getCurrentBrush()->getType();
      if (type == Brushes::BrushType::House) {
        active_house_id = brush_controller->getHouseBrush()->getHouseId();
      } else if (type == Brushes::BrushType::HouseExit) {
        active_house_id = brush_controller->getHouseExitBrush()->getHouseId();
      }
    }
    rendering_manager->setCurrentHouseId(active_house_id);
  }
}

} // namespace MapEditor
