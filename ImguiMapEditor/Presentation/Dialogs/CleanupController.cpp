#include "CleanupController.h"
#include "Brushes/BrushSystem.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/IEditorSessionView.h"
#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Rendering/Frame/RenderState.h"
#include "Services/Map/MapBorderizeService.h"
#include "Services/Selection/SelectionService.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <format>
#include <memory>
#include <span>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>

namespace MapEditor::Presentation {
namespace {

using Core::UserFeedback::JobState;
using Core::UserFeedback::Severity;

[[nodiscard]] std::string formatCompletionSummary(
    CleanupController::CleanupType type,
    const Services::CleanupResult &cleanup_res,
    const Services::MapBorderizeTaskResult &brush_res) {
  switch (type) {
  case CleanupController::CleanupType::InvalidItems:
    return std::format("Removed {} invalid item(s) across {} tile(s).",
                       cleanup_res.items_removed, cleanup_res.tiles_processed);
  case CleanupController::CleanupType::HouseItems:
    return std::format("Removed {} house item(s).", cleanup_res.items_removed);
  case CleanupController::CleanupType::InvalidZones:
    return std::format("Cleaned {} invalid zone entry/entries.",
                       cleanup_res.items_removed);
  case CleanupController::CleanupType::InvalidHouses:
    return std::format("Cleaned {} invalid house reference(s).",
                       cleanup_res.items_removed);
  case CleanupController::CleanupType::BorderizeMap:
    return std::format("Borderized map ({} tile(s) updated).",
                       brush_res.mutated_tiles);
  case CleanupController::CleanupType::RandomizeMap:
    return std::format("Randomized map ({} ground tile(s) updated).",
                       brush_res.mutated_tiles);
  case CleanupController::CleanupType::None:
    return {};
  }
  return {};
}

[[nodiscard]] const char *
formatCancelSummary(CleanupController::CleanupType type) noexcept {
  switch (type) {
  case CleanupController::CleanupType::InvalidItems:
    return "Remove invalid items cancelled.";
  case CleanupController::CleanupType::HouseItems:
    return "Remove house items cancelled.";
  case CleanupController::CleanupType::InvalidZones:
    return "Cleanup invalid zones cancelled.";
  case CleanupController::CleanupType::InvalidHouses:
    return "Clear invalid houses cancelled.";
  case CleanupController::CleanupType::BorderizeMap:
    return "Borderize map cancelled; all changes rolled back.";
  case CleanupController::CleanupType::RandomizeMap:
    return "Randomize map cancelled; all changes rolled back.";
  case CleanupController::CleanupType::None:
    return "Map cleanup cancelled.";
  }
  return "Map cleanup cancelled.";
}

} // namespace

void CleanupController::requestCleanup(CleanupType type, const Context &ctx) {
  if (!ctx.feedback || !ctx.tab_manager) {
    return;
  }
  auto *session = ctx.tab_manager->getActiveSession();
  if (!session || !session->getMap()) {
    return;
  }

  const char *title = nullptr;
  const char *message = nullptr;

  switch (type) {
  case CleanupType::InvalidItems:
    title = "Remove Invalid Items";
    message = "This will remove all items with IDs that don't exist in the "
              "client data.\n\n"
              "WARNING: This action cannot be undone. Undo history will be "
              "cleared.";
    break;

  case CleanupType::HouseItems:
    title = "Remove House Items";
    message = "This will remove all moveable items from tiles that belong to "
              "houses.\n\n"
              "WARNING: This action cannot be undone. Undo history will be "
              "cleared.";
    break;

  case CleanupType::InvalidZones:
    title = "Cleanup Invalid Zones";
    message = "This will remove preserved invalid tile flags, opaque OTBM tile "
              "fragments, and special zone flags on groundless tiles.\n\n"
              "WARNING: This action cannot be undone. Undo history will be "
              "cleared.";
    break;

  case CleanupType::InvalidHouses:
    title = "Clear Invalid Houses";
    message = "This will clear orphan house tile IDs, stale house exit "
              "references, and invalid house tile list entries.\n"
              "Houses with No Town (town ID 0) will be preserved.\n\n"
              "WARNING: This action cannot be undone. Undo history will be "
              "cleared.";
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

  if (!title || !message) {
    return;
  }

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

  const uint64_t session_id = session->getID();
  Core::UserFeedback::requestConfirmChoice(
      *ctx.feedback,
      Core::UserFeedback::ConfirmChoiceSpec{
          .severity = destructive ? Severity::Warning : Severity::Info,
          .title = title,
          .message = message,
          .source = "Cleanup",
          .scope_session_id = session_id,
          .owner_token = owner_.token(),
          .confirm_label = btn,
          .confirm_icon = destructive ? ICON_FA_TRASH : ICON_FA_CHECK,
          .confirm_emphasis =
              destructive
                  ? Core::UserFeedback::ButtonEmphasis::DestructiveAccent
                  : Core::UserFeedback::ButtonEmphasis::PrimaryAccent,
          .on_confirm =
              [this, type, session_id, exec_ctx = ctx]() {
                executeCleanup(type, session_id, exec_ctx);
              },
          .cancel_icon = ICON_FA_XMARK,
      });
}

void CleanupController::executeCleanup(CleanupType type, uint64_t session_id,
                                       const Context &ctx) {
  if (!ctx.tab_manager || type == CleanupType::None) {
    return;
  }

  auto *session = ctx.tab_manager->findSessionById(session_id);
  spdlog::info("Cleanup confirmed, session={}, map={}",
               static_cast<const void *>(session),
               session ? static_cast<const void *>(session->getMap())
                       : nullptr);

  if (!session || !session->getMap()) {
    return;
  }

  Services::ClientDataService *client_data =
      ctx.resolve_client_data ? ctx.resolve_client_data() : ctx.client_data;

  const bool is_borderize_or_randomize =
      (type == CleanupType::BorderizeMap || type == CleanupType::RandomizeMap);
  const bool needs_client_data =
      (type != CleanupType::InvalidZones &&
       type != CleanupType::InvalidHouses && !is_borderize_or_randomize);
  if (needs_client_data && !client_data) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Severity::Error, "Cleanup", "Cleanup Failed",
        "Client data is not loaded for this cleanup operation.");
    return;
  }
  if (is_borderize_or_randomize && !ctx.brush_system) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Severity::Error, "Cleanup", "Map Operation Failed",
        "Brush system is unavailable for map borderize/randomize.");
    return;
  }

  auto cleanup_res = std::make_shared<Services::CleanupResult>();
  auto brush_res = std::make_shared<Services::MapBorderizeTaskResult>();

  auto invalidate_positions =
      [tabs = ctx.tab_manager, rm = ctx.rendering_manager, session_id](
          std::span<const Domain::Position> positions) {
        if (positions.empty()) {
          return;
        }
        if (auto *live = tabs ? tabs->findSessionById(session_id) : nullptr) {
          live->notifyTilesVisualRollback(positions);
        } else if (rm) {
          if (auto *state = rm->getRenderState(session_id)) {
            state->invalidateAll();
          }
        }
      };

  std::unique_ptr<Core::Jobs::ITimeSlicedTask> task;
  switch (type) {
  case CleanupType::InvalidItems:
    task = Services::MapCleanupService::createCleanupTask({
        .kind = Services::MapCleanupKind::InvalidItems,
        .map = session->getMap(),
        .client_data = client_data,
        .history = &session->getHistoryManager(),
        .result = cleanup_res,
    });
    break;
  case CleanupType::HouseItems:
    task = Services::MapCleanupService::createCleanupTask({
        .kind = Services::MapCleanupKind::HouseItems,
        .map = session->getMap(),
        .client_data = client_data,
        .history = &session->getHistoryManager(),
        .result = cleanup_res,
    });
    break;
  case CleanupType::InvalidZones:
    task = Services::MapCleanupService::createCleanupTask({
        .kind = Services::MapCleanupKind::InvalidZones,
        .map = session->getMap(),
        .history = &session->getHistoryManager(),
        .result = cleanup_res,
    });
    break;
  case CleanupType::InvalidHouses:
    task = Services::MapCleanupService::createCleanupTask({
        .kind = Services::MapCleanupKind::InvalidHouses,
        .map = session->getMap(),
        .history = &session->getHistoryManager(),
        .result = cleanup_res,
    });
    break;
  case CleanupType::BorderizeMap:
    task = Services::MapBorderizeService::createBorderizeMapTask({
        .map = session->getMap(),
        .history = &session->getHistoryManager(),
        .registry = &ctx.brush_system->getRegistry(),
        .client_data = client_data,
        .brush_settings = &ctx.brush_system->getSettingsService(),
        .result = brush_res,
        .on_positions_invalidated = invalidate_positions,
    });
    break;
  case CleanupType::RandomizeMap:
    task = Services::MapBorderizeService::createRandomizeMapTask({
        .map = session->getMap(),
        .history = &session->getHistoryManager(),
        .registry = &ctx.brush_system->getRegistry(),
        .client_data = client_data,
        .result = brush_res,
        .on_positions_invalidated = invalidate_positions,
    });
    break;
  case CleanupType::None:
    return;
  }

  auto *runner = ctx.operation_runner ? ctx.operation_runner : operation_runner_;
  if (!runner) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Severity::Error, "Cleanup", "Cleanup Failed",
        "Operation runner is unavailable.", {},
        Core::UserFeedback::ModalPriority::Normal, session_id);
    return;
  }

  auto on_finish = [tabs = ctx.tab_manager, rm = ctx.rendering_manager,
                    feedback = ctx.feedback, session_id, type,
                    is_borderize_or_randomize, cleanup_res,
                    brush_res](JobState final_state, const std::string &err,
                               const std::vector<std::string> &) {
    auto *live = tabs ? tabs->findSessionById(session_id) : nullptr;
    if (final_state == JobState::Cancelled) {
      if (rm && (!is_borderize_or_randomize || !live)) {
        if (auto *state = rm->getRenderState(session_id)) {
          state->invalidateAll();
        }
      }
      Core::UserFeedback::postStatusOrLog(feedback, Severity::Info, "Cleanup",
                                          formatCancelSummary(type));
      return;
    }

    if (final_state == JobState::Failed) {
      if (!feedback) {
        spdlog::error("Map cleanup failed: {}",
                      err.empty() ? "Unknown error." : err);
      }
      return;
    }

    const bool changed = (cleanup_res->items_removed > 0u ||
                          cleanup_res->tiles_removed > 0u ||
                          brush_res->mutated_tiles > 0u);
    if (changed && live && live->getMap()) {
      live->setModified(true);
      if (brush_res->mutated_tiles > 0u) {
        live->getSelectionService().clear();
      }
      live->reconcileTrackedSearchResults();
      live->invalidateUniquenessIndex();
      if (rm) {
        if (auto *state = rm->getRenderState(session_id)) {
          state->invalidateAll();
        }
      }
    }

    std::string summary =
        formatCompletionSummary(type, *cleanup_res, *brush_res);
    if (!summary.empty()) {
      Core::UserFeedback::postStatusOrLog(
          feedback, changed ? Severity::Success : Severity::Info, "Cleanup",
          std::move(summary));
    }
  };

  const bool started = runner->startTimeSlicedTask(
      Core::UserFeedback::TimeSlicedJobSpec{
          .task = std::move(task),
          .lock_session_id = session_id,
          .owner_token = owner_.token(),
          .feedback_sink = ctx.feedback,
          .feedback_source = "Cleanup",
          .on_complete = std::move(on_finish),
      });
  if (!started) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Severity::Warning, "Cleanup",
        "Cannot run map cleanup while another operation is in progress.");
  }
}

} // namespace MapEditor::Presentation
