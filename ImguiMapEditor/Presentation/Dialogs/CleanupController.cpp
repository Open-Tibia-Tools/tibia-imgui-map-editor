#include "CleanupController.h"
#include "../NotificationHelper.h"
#include "Brushes/BrushSystem.h"
#include "Rendering/Frame/RenderState.h"
#include "Services/Map/MapBorderizeService.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Presentation {

void CleanupController::requestCleanup(CleanupType type,
                                       UI::ConfirmationDialog *dialog) {
  if (!dialog)
    return;

  pending_ = type;

  const char *title = nullptr;
  const char *message = nullptr;

  switch (type) {
  case CleanupType::InvalidItems:
    title = "Remove Invalid Items";
    message = "This will remove all items with IDs that don't exist in the "
              "client data.\n\n"
              "WARNING: This action CANNOT be undone!";
    break;

  case CleanupType::HouseItems:
    title = "Remove House Items";
    message = "This will remove all moveable items from tiles that belong to "
              "houses.\n\n"
              "WARNING: This action CANNOT be undone!";
    break;

  case CleanupType::InvalidZones:
    title = "Cleanup Invalid Zones";
    message = "This will remove preserved invalid tile flags, opaque OTBM tile "
              "fragments, and special zone flags on groundless tiles.\n\n"
              "WARNING: This action CANNOT be undone!";
    break;

  case CleanupType::InvalidHouses:
    title = "Clear Invalid Houses";
    message = "This will clear orphan house tile IDs, stale house exit "
              "references, and invalid house tile list entries.\n"
              "Houses with No Town (town ID 0) will be preserved.\n\n"
              "WARNING: This action CANNOT be undone!";
    break;

  case CleanupType::BorderizeMap:
    title = "Borderize Map";
    message = "This will recalculate ground borders across the entire map.\n\n"
              "This operation can be undone in a single Undo step.";
    break;

  case CleanupType::RandomizeMap:
    title = "Randomize Map";
    message = "This will randomize multi-variant ground tiles across the "
              "entire map.\n\n"
              "This operation can be undone in a single Undo step.";
    break;

  case CleanupType::None:
    return;
  }

  if (title && message) {
    const char *btn = "Remove Items";
    bool destructive = true;
    if (type == CleanupType::InvalidZones) {
      btn = "Clean Zones";
    } else if (type == CleanupType::InvalidHouses) {
      btn = "Clear Houses";
    } else if (type == CleanupType::BorderizeMap) {
      btn = "Borderize";
      destructive = false;
    } else if (type == CleanupType::RandomizeMap) {
      btn = "Randomize";
      destructive = false;
    }
    dialog->show(title, message, btn, destructive);
  }
}

void CleanupController::processResult(const Context &ctx) {
  if (!ctx.dialog || !ctx.tab_manager)
    return;

  auto result = ctx.dialog->render();

  if (result == UI::ConfirmationDialog::Result::Cancelled) {
    pending_ = CleanupType::None;
    return;
  }

  if (result != UI::ConfirmationDialog::Result::Confirmed)
    return;

  auto *session = ctx.tab_manager->getActiveSession();
  spdlog::info("Cleanup confirmed, session={}, map={}", (void *)session,
               session ? (void *)session->getMap() : nullptr);

  if (!session || !session->getMap()) {
    pending_ = CleanupType::None;
    return;
  }

  const bool isBorderizeOrRandomize =
      (pending_ == CleanupType::BorderizeMap ||
       pending_ == CleanupType::RandomizeMap);
  const bool needsClientData =
      (pending_ != CleanupType::InvalidZones &&
       pending_ != CleanupType::InvalidHouses && !isBorderizeOrRandomize);
  if (needsClientData && !ctx.client_data) {
    spdlog::error("No client_data_service for cleanup operation");
    pending_ = CleanupType::None;
    return;
  }
  if (isBorderizeOrRandomize && !ctx.brush_system) {
    spdlog::error("No brush_system for map borderize/randomize operation");
    pending_ = CleanupType::None;
    return;
  }

  Services::CleanupResult cleanup_result;
  size_t map_mutated_tiles = 0;

  switch (pending_) {
  case CleanupType::InvalidItems:
    spdlog::info("Running cleanInvalidItems...");
    cleanup_result = Services::MapCleanupService::cleanInvalidItems(
        *session->getMap(), *ctx.client_data);
    spdlog::info("cleanInvalidItems: processed {} tiles, removed {} items",
                 cleanup_result.tiles_processed, cleanup_result.items_removed);
    showSuccess("Removed " + std::to_string(cleanup_result.items_removed) +
                " invalid items from " +
                std::to_string(cleanup_result.tiles_processed) + " tiles");
    break;

  case CleanupType::HouseItems:
    spdlog::info("Running cleanHouseItems...");
    cleanup_result = Services::MapCleanupService::cleanHouseItems(
        *session->getMap(), *ctx.client_data);
    spdlog::info("cleanHouseItems: removed {} items",
                 cleanup_result.items_removed);
    showSuccess("Removed " + std::to_string(cleanup_result.items_removed) +
                " moveable items from house tiles");
    break;

  case CleanupType::InvalidZones:
    spdlog::info("Running cleanInvalidZones...");
    cleanup_result =
        Services::MapCleanupService::cleanInvalidZones(*session->getMap());
    spdlog::info("cleanInvalidZones: cleaned {} invalid zone entries",
                 cleanup_result.items_removed);
    showSuccess("Cleaned " + std::to_string(cleanup_result.items_removed) +
                " invalid zone entries");
    break;

  case CleanupType::InvalidHouses:
    spdlog::info("Running clearInvalidHouses...");
    cleanup_result =
        Services::MapCleanupService::clearInvalidHouses(*session->getMap());
    spdlog::info("clearInvalidHouses: cleaned {} invalid house references",
                 cleanup_result.items_removed);
    showSuccess("Cleaned " + std::to_string(cleanup_result.items_removed) +
                " invalid house references");
    break;

  case CleanupType::BorderizeMap:
    spdlog::info("Running borderizeMap...");
    map_mutated_tiles = Services::MapBorderizeService::borderizeMap(
        *session->getMap(), session->getHistoryManager(),
        ctx.brush_system->getRegistry(), ctx.client_data,
        &ctx.brush_system->getSettingsService());
    spdlog::info("borderizeMap: modified {} tiles", map_mutated_tiles);
    showSuccess(map_mutated_tiles > 0
                    ? "Borderized " + std::to_string(map_mutated_tiles) + " tiles"
                    : "Map borders are already up to date");
    break;

  case CleanupType::RandomizeMap:
    spdlog::info("Running randomizeMap...");
    map_mutated_tiles = Services::MapBorderizeService::randomizeMap(
        *session->getMap(), session->getHistoryManager(),
        ctx.brush_system->getRegistry(), ctx.client_data);
    spdlog::info("randomizeMap: modified {} ground tiles", map_mutated_tiles);
    showSuccess(map_mutated_tiles > 0
                    ? "Randomized " + std::to_string(map_mutated_tiles) +
                          " ground tiles"
                    : "No multi-variant ground tiles were modified");
    break;

  case CleanupType::None:
    spdlog::warn("No pending cleanup operation");
    break;
  }

  if (cleanup_result.items_removed > 0 || cleanup_result.tiles_removed > 0 ||
      map_mutated_tiles > 0) {
    session->getMap()->markChanged();
    session->setModified(true);
    if (map_mutated_tiles > 0) {
      session->getSelectionService().clear();
    }
    session->reconcileTrackedSearchResults();
    session->invalidateUniquenessIndex();
    if (ctx.rendering_manager) {
      if (auto *state =
              ctx.rendering_manager->getRenderState(session->getID())) {
        state->invalidateAll();
      }
    }
  }

  pending_ = CleanupType::None;
}

} // namespace MapEditor::Presentation
