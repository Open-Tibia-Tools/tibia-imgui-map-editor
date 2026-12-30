#include "Presentation/Dialogs/ImportMapController.h"

#include "Brushes/BrushRegistry.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/IEditorSessionView.h"
#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "IO/MapFormatDetector.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClientDataService.h"
#include "Services/CreatureImportService.h"
#include "Services/Map/MapBackupService.h"
#include "Services/Map/MapOtbmLoadService.h"
#include "Services/Map/MapSidecarLoader.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <optional>
#include <spdlog/spdlog.h>
#include <utility>
#include <vector>

namespace MapEditor::Presentation {

namespace {

using Core::UserFeedback::ButtonEmphasis;
using Core::UserFeedback::ChoiceOption;
using Core::UserFeedback::ChoiceRequest;
using Core::UserFeedback::ModalPriority;
using Core::UserFeedback::Severity;

void reportHardIdSpaceBlock(const ImportMapController::Context &ctx,
                            uint64_t session_id,
                            const std::filesystem::path &source_path,
                            const std::string &summary) {
  spdlog::error("Import blocked (ID-space mismatch): {}", summary);
  if (ctx.dialog && ctx.dialog->isOpen()) {
    ctx.dialog->setInlineError(summary);
    return;
  }
  if (ctx.feedback) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Severity::Error, "ImportMap", "ID-Space Format Mismatch",
        summary,
        {std::format("Source file: {}", Utils::fromUtf8Path(source_path))},
        ModalPriority::Front, session_id);
  }
}

} // namespace

struct ImportMapController::PendingImport {
  uint64_t session_id = 0;
  UI::ImportMapDialog::ImportOptions options;
  std::optional<Domain::ClientVersion> client_version;
  Domain::MapFormatProfile pre_merge_format_profile{};
  Services::OtbmMapLoadResult loaded;
  Context ctx;
};

ImportMapController::IdSpaceMismatchInfo
ImportMapController::detectIdSpaceMismatch(
    const Domain::ChunkedMap &target_map,
    const Services::ClientDataService *client_data,
    const std::filesystem::path &source_path,
    const IO::OtbmResult &source_header,
    const IO::ZoneCodecRegistry *zone_codecs) {
  IdSpaceMismatchInfo info;

  const bool target_is_protobuf =
      client_data ? client_data->usesClientIdAsItemId()
                  : Domain::familyUsesClientIds(
                        target_map.getFormatProfile().server_family);
  info.target_is_protobuf = target_is_protobuf;

  std::optional<IO::ZoneCodecRegistry> default_codecs;
  const IO::ZoneCodecRegistry &codecs =
      IO::resolveZoneCodecRegistry(zone_codecs, default_codecs);

  IO::FormatDetectionInput file_only_input;
  file_only_input.otbm_path = source_path;
  file_only_input.header = source_header;
  const auto file_det = IO::MapFormatDetector::detect(file_only_input, codecs);
  const auto file_profile = file_det.toProfile();
  const bool src_is_protobuf =
      Domain::isProtobufServerFamily(file_profile.server_family);
  info.source_is_protobuf = src_is_protobuf;

  const bool src_has_explicit_otb_header =
      !src_is_protobuf &&
      (file_profile.source == Domain::FormatDetectionSource::DetectedFromFile ||
       source_header.saw_tfs_tile_zones ||
       (source_header.version.client_version_major > 0u &&
        source_header.version.client_version_major <= 3u));

  if (!target_is_protobuf && src_is_protobuf) {
    info.mismatch = true;
    info.summary =
        "Cannot import a Canary/Protobuf (Client ID) map into an OTB/SRV "
        "(Server ID) map. Convert the map format first so both maps use the "
        "same item ID space.";
  } else if (target_is_protobuf && src_has_explicit_otb_header) {
    info.mismatch = true;
    info.summary =
        "Cannot import an OTB (Server ID) map into a Canary/Protobuf "
        "(Client ID) map. Convert the map format first so both maps use the "
        "same item ID space.";
  }
  return info;
}

ChoiceRequest ImportMapController::buildOutOfBoundsChoiceRequest(
    uint16_t target_width, uint16_t target_height,
    const Services::MapMergeService::BoundsAnalysis &bounds,
    std::function<void()> on_expand, std::function<void()> on_skip,
    std::function<void()> on_cancel) {
  ChoiceRequest req;
  req.severity = Severity::Warning;
  req.priority = ModalPriority::Front;
  req.title = "Imported Tiles Out of Bounds";
  req.source = "ImportMap";
  req.message = std::format(
      "{} of {} imported tile(s) fall outside the current {}x{} map bounds.\n\n"
      "Expand the map to {}x{} to keep them, or skip out-of-bounds tiles?",
      bounds.oob_xy_expandable_tiles, bounds.total_tiles, target_width,
      target_height, bounds.required_width, bounds.required_height);
  if (bounds.oob_unrecoverable_tiles > 0u) {
    req.details.push_back(std::format(
        "{} tile(s) have negative coordinates, invalid floors, or exceed 65535 "
        "and will always be skipped.",
        bounds.oob_unrecoverable_tiles));
  }
  req.options.push_back(ChoiceOption{
      .label = "Expand Map",
      .icon = ICON_FA_EXPAND,
      .tooltip = "Resize target map to fit imported tiles",
      .emphasis = ButtonEmphasis::PrimaryAccent,
      .on_selected = std::move(on_expand),
  });
  req.options.push_back(ChoiceOption{
      .label = "Skip Out-of-Bounds",
      .icon = ICON_FA_FILTER,
      .tooltip = "Import only tiles inside current map dimensions",
      .emphasis = ButtonEmphasis::SecondaryNeutral,
      .on_selected = std::move(on_skip),
  });
  req.options.push_back(ChoiceOption{
      .label = "Cancel",
      .icon = ICON_FA_XMARK,
      .tooltip = "Abort import without modifying the active map",
      .emphasis = ButtonEmphasis::SubtleDismiss,
      .on_selected = on_cancel,
  });
  req.on_escape = std::move(on_cancel);
  return req;
}

ChoiceRequest ImportMapController::buildOverUndoBudgetChoiceRequest(
    size_t planned_tiles, size_t max_undo_tiles,
    std::function<void()> on_backup_and_import,
    std::function<void()> on_import_without_undo,
    std::function<void()> on_cancel) {
  ChoiceRequest req;
  req.severity = Severity::Warning;
  req.priority = ModalPriority::Front;
  req.title = "Import Exceeds Undo Budget";
  req.source = "ImportMap";
  req.message = std::format(
      "This import affects {} tile(s), which exceeds the {}-tile undo budget.\n\n"
      "Proceeding will clear your existing undo history and cannot be undone "
      "or cancelled mid-merge.",
      planned_tiles, max_undo_tiles);
  req.options.push_back(ChoiceOption{
      .label = "Backup & Import",
      .icon = ICON_FA_FLOPPY_DISK,
      .tooltip =
          "Write a safety backup snapshot first, then import without undo",
      .emphasis = ButtonEmphasis::PrimaryAccent,
      .on_selected = std::move(on_backup_and_import),
  });
  req.options.push_back(ChoiceOption{
      .label = "Import Without Undo",
      .icon = ICON_FA_TRIANGLE_EXCLAMATION,
      .tooltip =
          "Import directly without creating a safety backup (clears undo history)",
      .emphasis = ButtonEmphasis::DestructiveAccent,
      .on_selected = std::move(on_import_without_undo),
  });
  req.options.push_back(ChoiceOption{
      .label = "Cancel",
      .icon = ICON_FA_XMARK,
      .tooltip = "Abort import without modifying the active map or undo history",
      .emphasis = ButtonEmphasis::SubtleDismiss,
      .on_selected = on_cancel,
  });
  req.on_escape = std::move(on_cancel);
  return req;
}

std::string ImportMapController::formatSummaryMessage(
    const Services::MapMergeService::MergeResult &result) {
  if (!result.success) {
    return std::format("Import failed: {}", result.error);
  }
  if (!result.hasMutations()) {
    if (result.tiles_skipped > 0) {
      return std::format(
          "No tiles imported ({} tile(s) skipped out of bounds)",
          result.tiles_skipped);
    }
    return "No tiles or entities imported (source map is empty)";
  }

  std::string msg = std::format("Imported {} tile(s)", result.tiles_merged);
  std::vector<std::string> extras;
  if (result.tiles_skipped > 0) {
    extras.push_back(std::format("{} skipped", result.tiles_skipped));
  }
  if (result.towns_merged > 0) {
    extras.push_back(std::format("{} town(s)", result.towns_merged));
  }
  if (result.houses_merged > 0) {
    extras.push_back(std::format("{} house(s)", result.houses_merged));
  }
  if (result.spawns_merged > 0) {
    extras.push_back(std::format("{} spawn(s)", result.spawns_merged));
  }
  if (result.creatures_merged > 0) {
    extras.push_back(std::format("{} creature(s)", result.creatures_merged));
  }
  if (result.waypoints_merged > 0) {
    extras.push_back(std::format("{} waypoint(s)", result.waypoints_merged));
  }
  if (result.zones_merged > 0) {
    extras.push_back(std::format("{} zoned tile(s)", result.zones_merged));
  }
  if (!extras.empty()) {
    msg += " (";
    for (size_t i = 0; i < extras.size(); ++i) {
      if (i > 0u) {
        msg += ", ";
      }
      msg += extras[i];
    }
    msg += ")";
  }

  if (result.has_imported_bounds) {
    msg += std::format(" | Bounds ({},{},{})..({},{},{})",
                       result.imported_min.x, result.imported_min.y,
                       result.imported_min.z, result.imported_max.x,
                       result.imported_max.y, result.imported_max.z);
  }
  if (result.expanded) {
    msg += std::format(" | Resized to {}x{}", result.expanded_width,
                       result.expanded_height);
  }
  if (result.history_cleared) {
    msg += " | Undo history cleared (exceeded undo tile budget)";
  }
  return msg;
}

void ImportMapController::processResult(const Context &ctx) {
  if (!ctx.dialog || !ctx.tab_manager) {
    return;
  }

  const auto result = ctx.dialog->render();
  if (result != UI::ImportMapDialog::Result::Confirmed) {
    return;
  }

  startImport(ctx, ctx.dialog->getOptions());
}

void ImportMapController::startImport(
    const Context &ctx, const UI::ImportMapDialog::ImportOptions &options) {
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  if (!session || !session->getMap()) {
    const std::string err = "No active map session to import into.";
    if (ctx.dialog) {
      ctx.dialog->setInlineError(err);
    } else if (ctx.feedback) {
      Core::UserFeedback::postAlertOrLog(
          ctx.feedback, Severity::Error, "ImportMap", "Import Map Failed", err);
    }
    return;
  }

  const uint64_t target_session_id = session->getID();

  if (!ctx.operation_runner) {
    const std::string err = "Operation runner is unavailable.";
    if (ctx.dialog) {
      ctx.dialog->setInlineError(err);
    } else {
      Core::UserFeedback::postAlertOrLog(
          ctx.feedback, Severity::Error, "ImportMap", "Import Map Failed", err);
    }
    return;
  }

  // Fast-probe OTBM header & hard-block OTB <-> Protobuf mismatches BEFORE
  // launching a full OTBM + sidecar read.
  const IO::OtbmResult header = IO::OtbmReader::readHeader(options.source_path);
  if (!header.success) {
    const std::string err = header.error.empty()
                                ? "Failed to read source OTBM map header."
                                : header.error;
    spdlog::error("Failed to read source map header '{}': {}",
                  Utils::fromUtf8Path(options.source_path), err);
    if (ctx.dialog && ctx.dialog->isOpen()) {
      ctx.dialog->setInlineError(err);
    } else if (ctx.feedback) {
      Core::UserFeedback::postAlertOrLog(
          ctx.feedback, Severity::Error, "ImportMap", "Import Map Failed", err,
          {}, ModalPriority::Normal, target_session_id);
    }
    return;
  }

  const auto pre_mismatch = detectIdSpaceMismatch(
      *session->getMap(), ctx.client_data, options.source_path, header,
      ctx.zone_codecs);
  if (pre_mismatch.mismatch) {
    reportHardIdSpaceBlock(ctx, target_session_id, options.source_path,
                           pre_mismatch.summary);
    return;
  }

  auto pending = std::make_shared<PendingImport>();
  pending->session_id = target_session_id;
  pending->options = options;
  if (ctx.client_version) {
    pending->client_version = *ctx.client_version;
  }
  pending->ctx = ctx;
  pending->ctx.client_version = nullptr; // Own value copy across async turns.

  const std::optional<Domain::ClientVersion> client_ver_copy =
      pending->client_version;
  const Services::ClientDataService *const_client_data = ctx.client_data;
  const IO::ZoneCodecRegistry *zone_codecs = ctx.zone_codecs;
  const uint32_t map_client_ver =
      ctx.client_data ? ctx.client_data->getClientVersion() : 0u;

  auto shared_loaded = std::make_shared<Services::OtbmMapLoadResult>();
  const bool started = ctx.operation_runner->startAsync(
      Core::UserFeedback::AsyncOperationSpec{
          .title = "Importing Map",
          .initial_stage = "Reading source OTBM map...",
          .cancellable = true,
          .determinate = true,
          .cancel_overrides_completion = true,
          .lock_session_id = target_session_id,
          .owner_token = feedback_owner_.token(),
          .worker =
              [source_path = options.source_path, header, const_client_data,
               client_ver_copy, zone_codecs, map_client_ver, shared_loaded](
                  Core::UserFeedback::IProgressReporter &reporter)
              -> Core::UserFeedback::JobState {
            Services::OtbmMapLoadRequest load_req;
            load_req.path = source_path;
            load_req.preloaded_header = header;
            load_req.client_data = const_client_data;
            load_req.client_version =
                client_ver_copy ? &*client_ver_copy : nullptr;
            load_req.zone_codecs = zone_codecs;
            // BrushRegistry is main-thread only; reconstructed on commit.
            load_req.brush_registry = nullptr;
            load_req.map_client_version = map_client_ver;
            load_req.scan_map_local_creatures = true;
            load_req.detect_format_from_file_only = true;
            load_req.progress =
                Core::UserFeedback::makeScaledIntProgress(reporter, 0.0f, 1.0f);
            load_req.is_cancelled =
                Core::UserFeedback::makeCancelPredicate(reporter);

            *shared_loaded = Services::MapOtbmLoadService::load(load_req);
            if (shared_loaded->cancelled || reporter.isCancelled()) {
              return Core::UserFeedback::JobState::Cancelled;
            }
            return (shared_loaded->success && shared_loaded->map)
                       ? Core::UserFeedback::JobState::Completed
                       : Core::UserFeedback::JobState::Failed;
          },
          .on_complete =
              [this, pending,
               shared_loaded](Core::UserFeedback::JobState final_state) {
                if (final_state == Core::UserFeedback::JobState::Cancelled ||
                    shared_loaded->cancelled) {
                  if (pending->ctx.feedback) {
                    Core::UserFeedback::postStatusOrLog(
                        pending->ctx.feedback, Severity::Info, "ImportMap",
                        "Map import cancelled.");
                  }
                  return;
                }
                if (shared_loaded->success && shared_loaded->map &&
                    pending->ctx.brush_registry) {
                  (void)Services::MapOtbmLoadService::
                      reconstructOptionalBorderFlags(
                          *shared_loaded->map, *pending->ctx.brush_registry);
                }
                pending->loaded = std::move(*shared_loaded);
                beginMergeAfterLoad(pending);
              },
      });
  if (!started) {
    const std::string busy =
        "Cannot import map while another operation is in progress.";
    if (ctx.dialog && ctx.dialog->isOpen()) {
      ctx.dialog->setInlineError(busy);
    } else {
      Core::UserFeedback::postStatusOrLog(ctx.feedback, Severity::Warning,
                                          "ImportMap", busy);
    }
    return;
  }
  // Keep ImportMapDialog open (disabled behind ProgressModal) during Phase 1
  // so read/validation errors surface inline with user options intact.
}

void ImportMapController::beginMergeAfterLoad(
    std::shared_ptr<PendingImport> pending) {
  if (!pending) {
    return;
  }
  const auto &ctx = pending->ctx;
  const auto &options = pending->options;
  if (!pending->loaded.success || !pending->loaded.map) {
    const std::string err = pending->loaded.error.empty()
                                ? "Failed to read source OTBM map."
                                : pending->loaded.error;
    spdlog::error("Failed to read source map '{}': {}",
                  Utils::fromUtf8Path(options.source_path), err);
    if (ctx.dialog && ctx.dialog->isOpen()) {
      ctx.dialog->setInlineError(err);
    } else if (ctx.feedback) {
      Core::UserFeedback::postAlertOrLog(
          ctx.feedback, Severity::Error, "ImportMap", "Import Map Failed", err,
          {}, ModalPriority::Normal, pending->session_id);
    }
    return;
  }

  auto *session =
      ctx.tab_manager ? ctx.tab_manager->findSessionById(pending->session_id)
                      : nullptr;
  if (!session || !session->getMap()) {
    return;
  }

  // Re-check ID-space mismatch with post-read tile-scanned zone flags.
  const auto post_mismatch = detectIdSpaceMismatch(
      *session->getMap(), ctx.client_data, options.source_path,
      pending->loaded.header, ctx.zone_codecs);
  if (post_mismatch.mismatch) {
    reportHardIdSpaceBlock(ctx, pending->session_id, options.source_path,
                           post_mismatch.summary);
    return;
  }

  if (pending->ctx.dialog) {
    pending->ctx.dialog->close();
    pending->ctx.dialog = nullptr;
  }

  continueAfterFormatGuard(std::move(pending));
}

void ImportMapController::continueAfterFormatGuard(
    std::shared_ptr<PendingImport> pending) {
  if (!pending || !pending->loaded.map) {
    return;
  }
  auto *session =
      pending->ctx.tab_manager
          ? pending->ctx.tab_manager->findSessionById(pending->session_id)
          : nullptr;
  if (!session || !session->getMap()) {
    return;
  }

  const auto *target_map = session->getMap();
  const auto bounds = Services::MapMergeService::analyzeBounds(
      *target_map, *pending->loaded.map, pending->options.offset);

  if (bounds.oob_xy_expandable_tiles > 0u && bounds.can_expand_to_fit &&
      pending->ctx.feedback) {
    ChoiceRequest req = buildOutOfBoundsChoiceRequest(
        target_map->getWidth(), target_map->getHeight(), bounds,
        [this, pending]() {
          continueAfterBoundsDecision(pending, /*expand_to_fit=*/true);
        },
        [this, pending]() {
          continueAfterBoundsDecision(pending, /*expand_to_fit=*/false);
        },
        []() {});
    req.scope_session_id = pending->session_id;
    req.owner_token = feedback_owner_.token();
    pending->ctx.feedback->requestChoice(std::move(req));
    return;
  }

  continueAfterBoundsDecision(std::move(pending), /*expand_to_fit=*/false);
}

void ImportMapController::continueAfterBoundsDecision(
    std::shared_ptr<PendingImport> pending, bool expand_to_fit) {
  if (!pending || !pending->loaded.map) {
    return;
  }
  auto *session =
      pending->ctx.tab_manager
          ? pending->ctx.tab_manager->findSessionById(pending->session_id)
          : nullptr;
  if (!session || !session->getMap()) {
    return;
  }

  const auto bounds = Services::MapMergeService::analyzeBounds(
      *session->getMap(), *pending->loaded.map, pending->options.offset);
  const size_t planned_tiles =
      expand_to_fit
          ? (bounds.in_bounds_tiles + bounds.oob_xy_expandable_tiles)
          : bounds.in_bounds_tiles;

  // All source tiles are out of bounds: skip snapshot, undo prompt, and catalog
  // commit cleanly.
  if (bounds.total_tiles > 0u && planned_tiles == 0u) {
    Services::MapMergeService::MergeResult noop_result;
    noop_result.success = true;
    noop_result.tiles_skipped = static_cast<int>(bounds.total_tiles);
    finalizeImportResult(pending, noop_result,
                         Core::UserFeedback::JobState::Completed);
    return;
  }

  const size_t max_undo = pending->ctx.max_undo_tiles;
  if (planned_tiles > max_undo && pending->ctx.feedback) {
    ChoiceRequest req = buildOverUndoBudgetChoiceRequest(
        planned_tiles, max_undo,
        [this, pending, expand_to_fit]() {
          executeImport(pending, expand_to_fit,
                        /*create_backup_snapshot=*/true);
        },
        [this, pending, expand_to_fit]() {
          executeImport(pending, expand_to_fit,
                        /*create_backup_snapshot=*/false);
        },
        []() {});
    req.scope_session_id = pending->session_id;
    req.owner_token = feedback_owner_.token();
    pending->ctx.feedback->requestChoice(std::move(req));
    return;
  }

  executeImport(pending, expand_to_fit, pending->options.create_backup_snapshot);
}

void ImportMapController::executeImport(
    const std::shared_ptr<PendingImport> &pending, bool expand_to_fit,
    bool create_backup_snapshot) {
  if (!pending || !pending->loaded.map) {
    return;
  }
  auto *session =
      pending->ctx.tab_manager
          ? pending->ctx.tab_manager->findSessionById(pending->session_id)
          : nullptr;
  if (!session || !session->getMap()) {
    return;
  }

  const auto &ctx = pending->ctx;
  if (!ctx.operation_runner) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Severity::Error, "ImportMap", "Import Map Failed",
        "Operation runner is unavailable.", {}, ModalPriority::Normal,
        pending->session_id);
    return;
  }

  if (!create_backup_snapshot) {
    launchMergeTask(pending, expand_to_fit);
    return;
  }

  // Track A2 async safety backup snapshot chained into Track B MapMergeTask.
  const Domain::ChunkedMap *const_target_map = session->getMap();
  const Services::ClientDataService *const_client_data = ctx.client_data;
  const std::optional<Domain::ClientVersion> client_ver_copy =
      pending->client_version;
  const IO::ZoneCodecRegistry *zone_codecs = ctx.zone_codecs;
  const std::filesystem::path fallback_dir = ctx.backup_fallback_dir;
  auto shared_snap = std::make_shared<Services::MapBackupSnapshotResult>();

  const bool started = ctx.operation_runner->startAsync(
      Core::UserFeedback::AsyncOperationSpec{
          .title = "Creating Safety Backup",
          .initial_stage = "Creating pre-import safety backup snapshot...",
          .cancellable = true,
          .determinate = true,
          .cancel_overrides_completion = true,
          .lock_session_id = pending->session_id,
          .owner_token = feedback_owner_.token(),
          .worker =
              [const_target_map, fallback_dir, const_client_data,
               client_ver_copy, zone_codecs, shared_snap](
                  Core::UserFeedback::IProgressReporter &reporter)
              -> Core::UserFeedback::JobState {
            *shared_snap = Services::MapBackupService::createSnapshot(
                *const_target_map,
                Services::MapBackupSnapshotOptions{
                    .tag = "import_map",
                    .fallback_dir = fallback_dir,
                    .client_data = const_client_data,
                    .client_version =
                        client_ver_copy ? &*client_ver_copy : nullptr,
                    .zone_codecs = zone_codecs,
                    .is_cancelled =
                        Core::UserFeedback::makeCancelPredicate(reporter),
                    .progress = Core::UserFeedback::makeScaledIntProgress(
                        reporter, 0.0f, 1.0f),
                });
            if (shared_snap->cancelled || reporter.isCancelled()) {
              return Core::UserFeedback::JobState::Cancelled;
            }
            return shared_snap->success
                       ? Core::UserFeedback::JobState::Completed
                       : Core::UserFeedback::JobState::Failed;
          },
          .on_complete =
              [this, pending, expand_to_fit,
               shared_snap](Core::UserFeedback::JobState final_state) {
                if (final_state == Core::UserFeedback::JobState::Cancelled ||
                    shared_snap->cancelled) {
                  if (pending->ctx.feedback) {
                    Core::UserFeedback::postStatusOrLog(
                        pending->ctx.feedback, Severity::Info, "ImportMap",
                        "Map import cancelled.");
                  }
                  return;
                }
                if (final_state == Core::UserFeedback::JobState::Failed ||
                    !shared_snap->success) {
                  const std::string err =
                      shared_snap->error.empty()
                          ? "Failed to create pre-import safety backup snapshot."
                          : shared_snap->error;
                  spdlog::error("Import aborted: {}", err);
                  if (pending->ctx.feedback) {
                    Core::UserFeedback::postAlertOrLog(
                        pending->ctx.feedback, Severity::Error, "ImportMap",
                        "Safety Backup Failed",
                        "Import was aborted because the safety backup "
                        "snapshot could not be created.",
                        {err}, ModalPriority::Normal, pending->session_id);
                  }
                  return;
                }
                spdlog::info("Created pre-import safety backup snapshot: {}",
                             Utils::fromUtf8Path(shared_snap->snapshot_path));
                launchMergeTask(pending, expand_to_fit);
              },
      });
  if (!started) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Severity::Warning, "ImportMap",
        "Cannot create safety backup while another operation is in progress.");
  }
}

void ImportMapController::launchMergeTask(
    const std::shared_ptr<PendingImport> &pending, bool expand_to_fit) {
  if (!pending || !pending->loaded.map) {
    return;
  }
  auto *session =
      pending->ctx.tab_manager
          ? pending->ctx.tab_manager->findSessionById(pending->session_id)
          : nullptr;
  if (!session || !session->getMap()) {
    return;
  }

  const auto &ctx = pending->ctx;
  const auto &options = pending->options;
  if (!ctx.operation_runner) {
    return;
  }

  Services::MapMergeService::MergeOptions merge_opts;
  merge_opts.offset = options.offset;
  merge_opts.overwrite_existing = options.overwrite_existing;
  merge_opts.house_mode = options.house_mode;
  merge_opts.town_mode = options.town_mode;
  merge_opts.spawn_mode = options.spawn_mode;
  merge_opts.expand_to_fit = expand_to_fit;
  merge_opts.translate_fluids = true;
  merge_opts.max_undo_tiles = ctx.max_undo_tiles;

  pending->pre_merge_format_profile = session->getMap()->getFormatProfile();

  auto shared_result =
      std::make_shared<Services::MapMergeService::MergeResult>();
  std::shared_ptr<const Domain::ChunkedMap> shared_source(
      pending, pending->loaded.map.get());

  auto merge_task = Services::MapMergeService::createMergeTask({
      .target = session,
      .source = std::move(shared_source),
      .options = merge_opts,
      .history = &session->getHistoryManager(),
      .item_store = ctx.client_data
                        ? &ctx.client_data->getItemDefinitionStore()
                        : nullptr,
      .result = shared_result,
      .on_rollback_positions =
          [tab_manager = ctx.tab_manager,
           sid = pending->session_id](std::span<const Domain::Position> positions) {
            if (auto *live = tab_manager ? tab_manager->findSessionById(sid)
                                         : nullptr) {
              live->notifyTilesVisualRollback(positions);
            }
          },
      .zone_codecs = ctx.zone_codecs,
  });

  const bool started = ctx.operation_runner->startTimeSlicedTask(
      Core::UserFeedback::TimeSlicedJobSpec{
          .task = std::move(merge_task),
          .title = "Importing Map",
          .initial_stage = "Merging map tiles...",
          .lock_session_id = pending->session_id,
          .owner_token = feedback_owner_.token(),
          .feedback_sink = ctx.feedback,
          .feedback_source = "ImportMap",
          .on_complete =
              [this, pending, shared_result](
                  Core::UserFeedback::JobState final_state,
                  const std::string &, const std::vector<std::string> &) {
                finalizeImportResult(pending, *shared_result, final_state);
              },
      });
  if (!started) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Severity::Warning, "ImportMap",
        "Cannot merge imported map while another operation is in progress.");
  }
}

void ImportMapController::finalizeImportResult(
    const std::shared_ptr<PendingImport> &pending,
    const Services::MapMergeService::MergeResult &merge_result,
    Core::UserFeedback::JobState final_state) {
  if (!pending) {
    return;
  }
  const auto &ctx = pending->ctx;
  const auto &options = pending->options;
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->findSessionById(pending->session_id)
                      : nullptr;
  Domain::ChunkedMap *target_map = session ? session->getMap() : nullptr;

  if (final_state == Core::UserFeedback::JobState::Cancelled) {
    if (session && target_map &&
        target_map->getFormatProfile() != pending->pre_merge_format_profile) {
      session->notifyFormatProfileChanged();
    }
    if (target_map && ctx.map_panel) {
      ctx.map_panel->setMapBounds(target_map->getWidth(),
                                  target_map->getHeight());
    }
    if (ctx.minimap_window) {
      ctx.minimap_window->forceRefresh();
    }
    if (ctx.rendering_manager) {
      if (auto *state =
              ctx.rendering_manager->getRenderState(pending->session_id)) {
        state->invalidateAll();
      }
    }
    if (ctx.feedback) {
      Core::UserFeedback::postStatusOrLog(
          ctx.feedback, Severity::Info, "ImportMap",
          "Map import cancelled; all changes rolled back.");
    }
    return;
  }

  if (final_state == Core::UserFeedback::JobState::Failed ||
      !merge_result.success) {
    const std::string err =
        merge_result.error.empty() ? "Map merge failed." : merge_result.error;
    spdlog::error("Import failed: {}", err);
    if (final_state != Core::UserFeedback::JobState::Failed && ctx.feedback) {
      Core::UserFeedback::postAlertOrLog(
          ctx.feedback, Severity::Error, "ImportMap", "Import Map Failed", err,
          {}, ModalPriority::Normal, pending->session_id);
    }
    return;
  }

  // Deferred catalog commit: runs strictly AFTER MapMergeTask succeeds so mid-
  // merge cancel, DontImport, and 0-tile OOB never mutate shared catalogs.
  // Scoped strictly to merged creature positions without overwriting existing
  // catalog entries or scanning untouched target tiles.
  bool catalog_mutated = false;
  if (target_map && ctx.client_data && merge_result.hasMutations() &&
      options.spawn_mode != Services::SpawnImportBehavior::DontImport &&
      !merge_result.merged_creature_positions.empty()) {
    const auto commit = Services::MapSidecarLoader::applyImportedCreatureCommit(
        *target_map, *ctx.client_data, pending->loaded.sidecars,
        merge_result.merged_creature_positions);
    catalog_mutated = commit.catalog_mutated;
    if (catalog_mutated) {
      Services::CreatureImportService::syncCreatureBrushesAndTilesets(
          *ctx.client_data, ctx.brush_registry, ctx.tileset_service);
    }
  }

  if (session && target_map && merge_result.hasMutations()) {
    if (target_map->getFormatProfile() != pending->pre_merge_format_profile) {
      session->notifyFormatProfileChanged();
    }
    session->getSelectionService().clear();
    session->reconcileTrackedSearchResults();
    session->invalidateUniquenessIndex();

    if (merge_result.expanded && ctx.map_panel) {
      ctx.map_panel->setMapBounds(target_map->getWidth(),
                                  target_map->getHeight());
    }
    if (ctx.palette_window_manager) {
      ctx.palette_window_manager->refreshAfterCatalogMutation();
    }
    if (ctx.minimap_window) {
      ctx.minimap_window->forceRefresh();
    }
    if (ctx.rendering_manager) {
      if (auto *state =
              ctx.rendering_manager->getRenderState(session->getID())) {
        state->invalidateAll();
      }
    }
  } else if (catalog_mutated && ctx.palette_window_manager) {
    ctx.palette_window_manager->refreshAfterCatalogMutation();
  }

  if (ctx.feedback) {
    std::vector<std::string> combined_warnings = pending->loaded.warnings;
    Utils::appendUniqueStrings(combined_warnings, merge_result.warnings);
    if (!combined_warnings.empty()) {
      ctx.feedback->postWarnings({
          .title = "Import Map Warnings",
          .summary = std::format(
              "Imported '{}' with {} warning(s).",
              Utils::fromUtf8Path(options.source_path.filename()),
              combined_warnings.size()),
          .warnings = std::move(combined_warnings),
          .source = "ImportMap",
          .respect_suppress_preference = true,
      });
    }
  }

  Severity status_sev = Severity::Info;
  if (merge_result.history_cleared) {
    status_sev = Severity::Warning;
  } else if (merge_result.hasMutations()) {
    status_sev = Severity::Success;
  } else if (merge_result.tiles_skipped > 0) {
    status_sev = Severity::Warning;
  }

  Core::UserFeedback::postStatusOrLog(
      ctx.feedback, status_sev, "ImportMap", formatSummaryMessage(merge_result),
      true,
      std::chrono::milliseconds{merge_result.history_cleared ? 8000 : 5000},
      merge_result.hasMutations() || merge_result.tiles_skipped > 0 ||
          merge_result.history_cleared);
}

} // namespace MapEditor::Presentation
