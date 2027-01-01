#include "Presentation/Dialogs/RemoveUnreachableTilesController.h"

#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/IEditorSessionView.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/Map/MapBackupService.h"
#include "UI/Dialogs/RemoveUnreachableTilesDialog.h"
#include "UI/Windows/MinimapWindow.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor::Presentation {
namespace {

using Core::UserFeedback::ButtonEmphasis;
using Core::UserFeedback::ChoiceOption;
using Core::UserFeedback::ChoiceRequest;
using Core::UserFeedback::JobState;
using Core::UserFeedback::Severity;

} // namespace

std::string RemoveUnreachableTilesController::formatCompletionSummary(
    uint64_t tiles_removed, BackupOutcome backup_outcome,
    const std::filesystem::path &backup_path) {
  std::string msg =
      std::format("Removed {} unreachable tile(s).", tiles_removed);
  switch (backup_outcome) {
  case BackupOutcome::Created:
    if (!backup_path.empty()) {
      msg += std::format(" Backup: {}", Utils::fromUtf8Path(backup_path));
    }
    break;
  case BackupOutcome::SkippedUnnamed:
    msg += " Backup skipped (map has not been saved to disk).";
    break;
  case BackupOutcome::FailedProceeded:
    msg += " No backup was created (backup failed; proceeded anyway).";
    break;
  case BackupOutcome::NotRequested:
    break;
  }
  return msg;
}

void RemoveUnreachableTilesController::open(
    UI::RemoveUnreachableTilesDialog &dialog, uint64_t session_id) noexcept {
  if (session_id == 0u) {
    return;
  }
  pending_session_id_ = session_id;
  active_dialog_ = &dialog;
  dialog.open();
}

void RemoveUnreachableTilesController::cancelDialog(
    UI::RemoveUnreachableTilesDialog *dialog) noexcept {
  UI::RemoveUnreachableTilesDialog *target = dialog ? dialog : active_dialog_;
  if (target) {
    target->close();
  }
  pending_session_id_ = 0u;
  active_dialog_ = nullptr;
}

void RemoveUnreachableTilesController::cancelDialogIfSession(
    uint64_t session_id, UI::RemoveUnreachableTilesDialog *dialog) noexcept {
  if (pending_session_id_ == session_id) {
    cancelDialog(dialog);
  }
}

void RemoveUnreachableTilesController::cancelPending() noexcept {
  owner_.cancelPending();
  cancelDialog();
}

void RemoveUnreachableTilesController::processFrame(
    UI::RemoveUnreachableTilesDialog &dialog, const Context &ctx,
    bool read_only) {
  if (!dialog.isOpen()) {
    return;
  }

  auto *active = ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  const uint64_t active_id = active ? active->getID() : 0u;

  if (!read_only && (!active || !active->getMap() ||
                     (pending_session_id_ != 0u &&
                      active_id != pending_session_id_))) {
    cancelDialog(&dialog);
    return;
  }

  const UI::RemoveUnreachableTilesDialog::Result result = dialog.render();
  if (result == UI::RemoveUnreachableTilesDialog::Result::None) {
    return;
  }

  const uint64_t target_session_id = std::exchange(pending_session_id_, 0u);
  active_dialog_ = nullptr;

  if (read_only ||
      result != UI::RemoveUnreachableTilesDialog::Result::Confirmed ||
      target_session_id == 0u || active_id != target_session_id || !active ||
      !active->getMap()) {
    return;
  }

  startAnalysis(target_session_id, dialog.getSettings(), ctx);
}

void RemoveUnreachableTilesController::startAnalysis(
    uint64_t session_id, const Services::UnreachableTilesSettings &settings,
    const Context &ctx) {
  auto *live = ctx.tab_manager ? ctx.tab_manager->findSessionById(session_id)
                               : nullptr;
  if (!live || !live->getMap()) {
    return;
  }
  if (!ctx.operation_runner) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Severity::Error, "UnreachableTiles",
        "Remove Unreachable Tiles Failed", "Operation runner is unavailable.",
        {}, Core::UserFeedback::ModalPriority::Normal, session_id);
    return;
  }

  auto analysis_res =
      std::make_shared<Services::UnreachableTilesAnalysisResult>();
  auto task = Services::UnreachableTilesService::createFindTask({
      .map = live->getMap(),
      .client_data = ctx.client_data,
      .settings = settings,
      .result = analysis_res,
  });

  const bool started = ctx.operation_runner->startTimeSlicedTask(
      Core::UserFeedback::TimeSlicedJobSpec{
          .task = std::move(task),
          .title = {},
          .cancellable = std::nullopt,
          .modal_open_delay = std::nullopt,
          .session_id = session_id,
          .owner_token = owner_.token(),
          .feedback_sink = ctx.feedback,
          .feedback_source = "UnreachableTiles",
          .on_complete =
              [this, session_id, settings, exec_ctx = ctx, analysis_res](
                  JobState final_state, const std::string &err,
                  const std::vector<std::string> &) {
                if (final_state == JobState::Cancelled) {
                  Core::UserFeedback::postStatusOrLog(
                      exec_ctx.feedback, Severity::Info, "UnreachableTiles",
                      "Unreachable tile scan cancelled.");
                  return;
                }
                if (final_state == JobState::Failed) {
                  if (!exec_ctx.feedback) {
                    spdlog::error("Unreachable tile scan failed: {}",
                                  err.empty() ? "Unknown error." : err);
                  }
                  return;
                }

                if (analysis_res->positions_to_remove.empty()) {
                  Core::UserFeedback::postAlertOrLog(
                      exec_ctx.feedback, Severity::Info, "UnreachableTiles",
                      "Remove Unreachable Tiles",
                      "No unreachable tiles were found on the map.", {},
                      Core::UserFeedback::ModalPriority::Normal, session_id);
                  return;
                }

                auto *current =
                    exec_ctx.tab_manager
                        ? exec_ctx.tab_manager->findSessionById(session_id)
                        : nullptr;
                if (!current || !current->getMap()) {
                  return;
                }

                const bool has_disk_path =
                    !current->getMap()->getFilename().empty();
                std::string message = std::format(
                    "Found {} unreachable tile(s) that are never visible from "
                    "any walkable player viewpoint.\n\n",
                    analysis_res->positions_to_remove.size());
                if (settings.create_backup) {
                  if (has_disk_path) {
                    message +=
                        "A timestamped backup snapshot will be created before "
                        "removing tiles.\n\n";
                  } else {
                    message +=
                        "Note: Backup will be skipped because this map has not "
                        "been saved to disk yet.\n\n";
                  }
                }
                message +=
                    "You can revert this operation using Undo. Proceed with "
                    "removing these tiles?";

                auto positions =
                    std::make_shared<std::vector<Domain::Position>>(
                        std::move(analysis_res->positions_to_remove));

                if (!exec_ctx.feedback) {
                  spdlog::error(
                      "Remove unreachable tiles aborted: feedback sink is "
                      "unavailable for destructive confirmation.");
                  return;
                }

                ChoiceRequest req{};
                req.severity = Severity::Warning;
                req.title = "Remove Unreachable Tiles";
                req.message = std::move(message);
                req.source = "UnreachableTiles";
                req.scope_session_id = session_id;
                req.owner_token = owner_.token();
                req.options.push_back(ChoiceOption{
                    .label = "Remove Tiles",
                    .icon = ICON_FA_TRASH,
                    .tooltip = "Remove all listed unreachable tiles (undoable).",
                    .emphasis = ButtonEmphasis::DestructiveAccent,
                    .on_selected =
                        [this, session_id, settings, positions, exec_ctx]() {
                          startBackupOrRemoval(session_id, settings,
                                               std::move(*positions), exec_ctx);
                        },
                });
                req.options.push_back(ChoiceOption{
                    .label = "Cancel",
                    .icon = ICON_FA_XMARK,
                    .tooltip = "Keep all tiles unchanged (Esc).",
                    .emphasis = ButtonEmphasis::SubtleDismiss,
                    .on_selected = {},
                });
                exec_ctx.feedback->requestChoice(std::move(req));
              },
      });

  if (!started) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Severity::Warning, "UnreachableTiles",
        "Cannot analyze unreachable tiles while another operation is in "
        "progress.");
  }
}

void RemoveUnreachableTilesController::startBackupOrRemoval(
    uint64_t session_id, const Services::UnreachableTilesSettings &settings,
    std::vector<Domain::Position> positions_to_remove, const Context &ctx) {
  auto *live = ctx.tab_manager ? ctx.tab_manager->findSessionById(session_id)
                               : nullptr;
  if (!live || !live->getMap()) {
    return;
  }

  if (settings.create_backup) {
    const std::string &filename = live->getMap()->getFilename();
    if (filename.empty()) {
      startRemoval(session_id, std::move(positions_to_remove),
                   BackupOutcome::SkippedUnnamed, {}, ctx);
      return;
    }
    startBackup(session_id, Utils::toUtf8Path(filename),
                std::move(positions_to_remove), ctx);
    return;
  }

  startRemoval(session_id, std::move(positions_to_remove),
               BackupOutcome::NotRequested, {}, ctx);
}

void RemoveUnreachableTilesController::startBackup(
    uint64_t session_id, const std::filesystem::path &source_path,
    std::vector<Domain::Position> positions_to_remove, const Context &ctx) {
  auto *live = ctx.tab_manager ? ctx.tab_manager->findSessionById(session_id)
                               : nullptr;
  if (!live || !live->getMap() || !ctx.operation_runner) {
    return;
  }

  const Domain::ChunkedMap *const_map = live->getMap();
  auto snap_res = std::make_shared<Services::SnapshotResult>();
  auto positions = std::make_shared<std::vector<Domain::Position>>(
      std::move(positions_to_remove));

  const bool started = ctx.operation_runner->startAsync(
      Core::UserFeedback::AsyncOperationSpec{
          .title = "Creating Map Backup",
          .initial_stage = "Saving timestamped backup snapshot...",
          .cancellable = true,
          .determinate = false,
          .cancel_overrides_completion = true,
          .modal_open_delay = std::nullopt,
          .session_id = session_id,
          .owner_token = owner_.token(),
          .worker =
              [const_map, source_path, client_data = ctx.client_data,
               client_version = ctx.client_version,
               zone_codecs = ctx.zone_codecs,
               snap_res](Core::UserFeedback::IProgressReporter &reporter)
              -> JobState {
            *snap_res = Services::MapBackupService::createSnapshot(
                *const_map,
                Services::SnapshotOptions{
                    .source_path = source_path,
                    .operation_tag = "unreachable_clean",
                    .client_data = client_data,
                    .client_version = client_version,
                    .zone_codecs = zone_codecs,
                    .is_cancelled =
                        Core::UserFeedback::makeCancelPredicate(reporter),
                });
            if (snap_res->cancelled || reporter.isCancelled()) {
              return JobState::Cancelled;
            }
            return snap_res->success ? JobState::Completed : JobState::Failed;
          },
          .on_complete =
              [this, session_id, positions, snap_res,
               exec_ctx = ctx](JobState final_state) {
                if (final_state == JobState::Cancelled) {
                  Core::UserFeedback::postStatusOrLog(
                      exec_ctx.feedback, Severity::Info, "UnreachableTiles",
                      "Backup cancelled; no tiles were removed.");
                  return;
                }
                if (final_state == JobState::Completed && snap_res->success) {
                  startRemoval(session_id, std::move(*positions),
                               BackupOutcome::Created, snap_res->backup_path,
                               exec_ctx);
                  return;
                }

                const std::string err =
                    snap_res->error.empty()
                        ? "Failed to create map backup snapshot."
                        : snap_res->error;
                if (!exec_ctx.feedback) {
                  spdlog::warn("UnreachableTiles backup failed: {}", err);
                  return;
                }

                ChoiceRequest req{};
                req.severity = Severity::Warning;
                req.title = "Backup Failed";
                req.message = std::format(
                    "Failed to create map backup snapshot:\n{}\n\n"
                    "Do you want to proceed with removing {} unreachable "
                    "tile(s) without a backup?",
                    err, positions->size());
                req.source = "UnreachableTiles";
                req.scope_session_id = session_id;
                req.owner_token = owner_.token();
                req.options.push_back(ChoiceOption{
                    .label = "Remove Anyway",
                    .icon = ICON_FA_TRASH,
                    .tooltip = "Proceed with undoable tile removal without "
                               "saving a backup copy.",
                    .emphasis = ButtonEmphasis::DestructiveAccent,
                    .on_selected =
                        [this, session_id, positions, exec_ctx]() {
                          startRemoval(session_id, std::move(*positions),
                                       BackupOutcome::FailedProceeded, {},
                                       exec_ctx);
                        },
                });
                req.options.push_back(ChoiceOption{
                    .label = "Cancel",
                    .icon = ICON_FA_XMARK,
                    .tooltip = "Abort without modifying the map (Esc).",
                    .emphasis = ButtonEmphasis::SubtleDismiss,
                    .on_selected = {},
                });
                exec_ctx.feedback->requestChoice(std::move(req));
              },
      });

  if (!started) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Severity::Warning, "UnreachableTiles",
        "Cannot create backup while another operation is in progress.");
  }
}

void RemoveUnreachableTilesController::startRemoval(
    uint64_t session_id, std::vector<Domain::Position> positions_to_remove,
    BackupOutcome backup_outcome, const std::filesystem::path &backup_path,
    const Context &ctx) {
  auto *live = ctx.tab_manager ? ctx.tab_manager->findSessionById(session_id)
                               : nullptr;
  if (!live || !live->getMap() || !ctx.operation_runner) {
    return;
  }

  auto remove_res = std::make_shared<Services::UnreachableTilesRemoveResult>();
  auto invalidate_positions =
      [tabs = ctx.tab_manager, rm = ctx.rendering_manager, session_id](
          std::span<const Domain::Position> positions) {
        if (positions.empty()) {
          return;
        }
        if (auto *target = tabs ? tabs->findSessionById(session_id) : nullptr) {
          target->notifyTilesVisualRollback(positions);
        } else if (rm) {
          if (auto *state = rm->getRenderState(session_id)) {
            state->invalidateAll();
          }
        }
      };

  auto task = Services::UnreachableTilesService::createRemoveTask({
      .map = live->getMap(),
      .history = &live->getHistoryManager(),
      .selection = &live->getSelectionService(),
      .client_data = ctx.client_data,
      .positions_to_remove = std::move(positions_to_remove),
      .result = remove_res,
      .on_positions_invalidated = invalidate_positions,
  });

  const bool started = ctx.operation_runner->startTimeSlicedTask(
      Core::UserFeedback::TimeSlicedJobSpec{
          .task = std::move(task),
          .title = {},
          .cancellable = std::nullopt,
          .modal_open_delay = std::nullopt,
          .session_id = session_id,
          .owner_token = owner_.token(),
          .feedback_sink = ctx.feedback,
          .feedback_source = "UnreachableTiles",
          .on_complete =
              [tabs = ctx.tab_manager, rm = ctx.rendering_manager,
               mm = ctx.minimap_window, feedback = ctx.feedback, session_id,
               backup_outcome, backup_path, remove_res](
                  JobState final_state, const std::string &err,
                  const std::vector<std::string> &) {
                if (final_state == JobState::Cancelled) {
                  Core::UserFeedback::postStatusOrLog(
                      feedback, Severity::Info, "UnreachableTiles",
                      "Remove unreachable tiles cancelled; all changes rolled "
                      "back.");
                  return;
                }
                if (final_state == JobState::Failed) {
                  if (!feedback) {
                    spdlog::error("Remove unreachable tiles failed: {}",
                                  err.empty() ? "Unknown error." : err);
                  }
                  return;
                }

                const bool changed = (remove_res->tiles_removed > 0u);
                if (changed) {
                  if (auto *target =
                          tabs ? tabs->findSessionById(session_id) : nullptr;
                      target && target->getMap()) {
                    target->setModified(true);
                    target->reconcileTrackedSearchResults();
                    target->invalidateUniquenessIndex();
                  }
                  if (rm) {
                    if (auto *state = rm->getRenderState(session_id)) {
                      state->invalidateAll();
                    }
                  }
                  if (mm) {
                    mm->forceRefresh();
                  }
                }

                Core::UserFeedback::postStatusOrLog(
                    feedback, changed ? Severity::Success : Severity::Info,
                    "UnreachableTiles",
                    formatCompletionSummary(remove_res->tiles_removed,
                                            backup_outcome, backup_path));
              },
      });

  if (!started) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Severity::Warning, "UnreachableTiles",
        "Cannot remove unreachable tiles while another operation is in "
        "progress.");
  }
}

} // namespace MapEditor::Presentation
