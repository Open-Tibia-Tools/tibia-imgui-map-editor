#include "Application/MapSaveCoordinator.h"

#include "Application/ClientVersionManager.h"
#include "Application/MapLoadingService.h"
#include "Application/MapTabManager.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapBackupService.h"
#include "Services/Map/MapSavingService.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <cstdint>
#include <format>
#include <memory>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <utility>

namespace MapEditor {
namespace AppLogic {

struct MapSaveCoordinator::SaveCompletionGuard {
  std::function<void(bool)> callback;
  bool resolved = false;

  explicit SaveCompletionGuard(std::function<void(bool)> cb)
      : callback(std::move(cb)) {}

  ~SaveCompletionGuard() { resolve(false); }

  SaveCompletionGuard(const SaveCompletionGuard &) = delete;
  SaveCompletionGuard &operator=(const SaveCompletionGuard &) = delete;

  void resolve(bool saved) {
    if (resolved) {
      return;
    }
    resolved = true;
    auto cb = std::exchange(callback, nullptr);
    if (cb) {
      cb(saved);
    }
  }
};

MapSaveCoordinator::MapSaveCoordinator(
    MapTabManager &tab_manager, const MapLoadingService &loading_service,
    Core::UserFeedback::IOperationRunner &operation_runner)
    : tab_manager_(tab_manager), loading_service_(loading_service),
      operation_runner_(operation_runner) {}

bool MapSaveCoordinator::isSaveBusy(
    bool reject_during_close_flow) const noexcept {
  if (save_in_progress_ || operation_runner_.isBlockingUi()) {
    return true;
  }
  return reject_during_close_flow && is_close_flow_active_ &&
         is_close_flow_active_();
}

bool MapSaveCoordinator::checkNotOpenInOtherTab(
    const MapTabManager &tab_manager, SessionID self_session_id,
    const std::filesystem::path &target_path,
    Core::UserFeedback::IFeedbackSink *feedback_sink, std::string_view source,
    std::string_view error_title) {
  const int existing_idx = tab_manager.findSessionByPath(target_path);
  if (existing_idx < 0) {
    return true;
  }
  const auto *existing_session = tab_manager.getSession(existing_idx);
  if (!existing_session ||
      (self_session_id != 0u && existing_session->getID() == self_session_id)) {
    return true;
  }
  Core::UserFeedback::postAlertOrLog(
      feedback_sink, Core::UserFeedback::Severity::Error, std::string(source),
      std::string(error_title),
      std::format("Cannot save to '{}' because that file is already open in "
                  "another tab. Close the other tab or choose a different "
                  "filename.",
                  Utils::fromUtf8Path(target_path.filename())),
      {Utils::fromUtf8Path(target_path)});
  return false;
}

EditorSession *
MapSaveCoordinator::findSessionById(SessionID session_id,
                                    int *out_tab_index) const {
  return tab_manager_.findSessionById(session_id, out_tab_index);
}

std::vector<MapSaveCoordinator::SessionID>
MapSaveCoordinator::collectModifiedSessionIds() const {
  std::vector<SessionID> modified_ids;
  for (int i = 0; i < tab_manager_.getTabCount(); ++i) {
    if (auto *session = tab_manager_.getSession(i);
        session && session->isModified()) {
      modified_ids.push_back(session->getID());
    }
  }
  return modified_ids;
}

void MapSaveCoordinator::saveActiveMap() {
  if (isSaveBusy(/*reject_during_close_flow=*/true)) {
    Core::UserFeedback::postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Warning, "MapSave",
        "Cannot save map while another save or close operation is in progress.");
    return;
  }
  auto *session = tab_manager_.getActiveSession();
  if (!session || !session->getMap()) {
    spdlog::warn("No active map to save");
    return;
  }
  saveSessionAsync(session->getID(), nullptr);
}

bool MapSaveCoordinator::hasExternalDiskModification(
    const EditorSession &session,
    const std::filesystem::path &save_path) noexcept {
  if (save_path.empty() || !session.getDiskMtime().has_value()) {
    return false;
  }
  std::error_code ec;
  const auto disk_mtime = std::filesystem::last_write_time(save_path, ec);
  if (ec) {
    return false;
  }
  return disk_mtime != *session.getDiskMtime();
}

void MapSaveCoordinator::saveSessionAsync(SessionID session_id,
                                          std::function<void(bool)> cb) {
  auto guard = std::make_shared<SaveCompletionGuard>(std::move(cb));
  if (isSaveBusy(/*reject_during_close_flow=*/false)) {
    Core::UserFeedback::postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Warning, "MapSave",
        "Cannot save map while another operation is in progress.");
    guard->resolve(false);
    return;
  }
  auto *session = findSessionById(session_id);
  if (!session || !session->getMap()) {
    spdlog::warn("Target map session {} not found for save", session_id);
    guard->resolve(false);
    return;
  }

  const std::filesystem::path save_path =
      Utils::toUtf8Path(session->getMap()->getFilename());
  if (save_path.empty()) {
    saveSessionAsAsync(session_id, std::move(guard), /*is_save_as=*/false);
    return;
  }

  if (hasExternalDiskModification(*session, save_path) && feedback_sink_) {
    mtime_prompt_owner_.cancelPending();
    const auto tok = mtime_prompt_owner_.token();
    const std::string filename = Utils::fromUtf8Path(save_path.filename());

    Core::UserFeedback::ChoiceRequest req;
    req.severity = Core::UserFeedback::Severity::Warning;
    req.priority = Core::UserFeedback::ModalPriority::Front;
    req.title = "File Changed on Disk";
    req.message = std::format(
        "The file \"{}\" has been modified on disk by another program since "
        "it was loaded or last saved.\n\nOverwriting will replace the "
        "external changes.",
        filename);
    req.details.push_back(Utils::fromUtf8Path(save_path));
    req.source = "MapSave";
    req.scope_session_id = session_id;
    req.owner_token = tok;
    req.options.push_back(Core::UserFeedback::ChoiceOption{
        .label = "Overwrite Disk File",
        .icon = ICON_FA_FLOPPY_DISK,
        .emphasis = Core::UserFeedback::ButtonEmphasis::DestructiveAccent,
        .on_selected =
            [this, session_id, save_path, tok, guard]() {
              if (!tok.isAlive()) {
                guard->resolve(false);
                return;
              }
              performSaveAsync(session_id, save_path, false, guard);
            },
    });
    req.options.push_back(Core::UserFeedback::ChoiceOption{
        .label = "Save As...",
        .icon = ICON_FA_FILE_EXPORT,
        .emphasis = Core::UserFeedback::ButtonEmphasis::PrimaryAccent,
        .on_selected =
            [this, session_id, tok, guard]() {
              if (!tok.isAlive()) {
                guard->resolve(false);
                return;
              }
              saveSessionAsAsync(session_id, guard, /*is_save_as=*/true);
            },
    });
    req.options.push_back(Core::UserFeedback::ChoiceOption{
        .label = "Cancel",
        .icon = ICON_FA_XMARK,
        .emphasis = Core::UserFeedback::ButtonEmphasis::SubtleDismiss,
        .on_selected = [guard]() { guard->resolve(false); },
    });
    req.on_escape = [guard]() { guard->resolve(false); };
    feedback_sink_->requestChoice(std::move(req));
    return;
  }

  performSaveAsync(session_id, save_path, false, std::move(guard));
}

void MapSaveCoordinator::saveSessionAsAsync(
    SessionID session_id, std::shared_ptr<SaveCompletionGuard> guard,
    bool is_save_as) {
  auto *session = findSessionById(session_id);
  if (!session || !session->getMap()) {
    guard->resolve(false);
    return;
  }
  if (!file_dialog_service_) {
    Core::UserFeedback::postAlertOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Error, "MapSave",
        is_save_as ? "Save As Failed" : "Save Map Failed",
        "File dialog service is unavailable.");
    guard->resolve(false);
    return;
  }

  auto *map = session->getMap();
  std::string default_name = "untitled.otbm";
  const std::filesystem::path current_path =
      Utils::toUtf8Path(map->getFilename());
  if (!current_path.empty()) {
    default_name = Utils::fromUtf8Path(current_path.filename());
  }

  Core::SaveFileDialogOptions opts;
  opts.filters = {{"OTBM Maps", "otbm"}};
  opts.default_directory = current_path.parent_path();
  opts.default_filename = std::move(default_name);

  file_dialog_service_->showSaveFileDialog(
      opts, file_dialog_owner_.token(),
      [this, session_id, is_save_as,
       guard = std::move(guard)](const Core::FileDialogResult &res) {
        if (res.outcome == Core::FileDialogOutcome::Error) {
          Core::UserFeedback::postAlertOrLog(
              feedback_sink_, Core::UserFeedback::Severity::Error, "MapSave",
              is_save_as ? "Save As Dialog Failed" : "Save Dialog Failed",
              res.error.empty() ? "Failed to open save dialog." : res.error);
          guard->resolve(false);
          return;
        }
        if (!res.isSelected()) {
          guard->resolve(false);
          return;
        }
        auto *target = findSessionById(session_id);
        if (!target || !target->getMap()) {
          spdlog::warn("Target map session {} closed before save completed",
                       session_id);
          guard->resolve(false);
          return;
        }
        const std::filesystem::path chosen_path = res.firstPath();
        if (!checkNotOpenInOtherTab(
                tab_manager_, session_id, chosen_path, feedback_sink_,
                "MapSave", is_save_as ? "Save As Failed" : "Save Map Failed")) {
          guard->resolve(false);
          return;
        }
        performSaveAsync(session_id, chosen_path, is_save_as, guard);
      });
}

void MapSaveCoordinator::saveActiveMapAs() {
  if (isSaveBusy(/*reject_during_close_flow=*/true)) {
    Core::UserFeedback::postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Warning, "MapSave",
        "Cannot save map while another save or close operation is in progress.");
    return;
  }
  auto *session = tab_manager_.getActiveSession();
  if (!session || !session->getMap()) {
    Core::UserFeedback::postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Warning, "MapSave",
        "No active map to save.");
    return;
  }
  saveSessionAsAsync(session->getID(),
                     std::make_shared<SaveCompletionGuard>(nullptr),
                     /*is_save_as=*/true);
}

bool MapSaveCoordinator::createAndSaveNewMap(
    const Domain::NewMapConfig &config, const std::filesystem::path &save_path,
    const Domain::ClientVersion *selected_client,
    Domain::MapFormatProfile *out_profile) const {
  const std::string save_path_utf8 = Utils::fromUtf8Path(save_path);
  spdlog::info("Creating and saving new map: {} to {}", config.map_name,
               save_path_utf8);

  Domain::MapFormatProfile profile;
  const bool explicit_profile = config.format_profile.has_value();
  if (explicit_profile) {
    profile = *config.format_profile;
  } else if (selected_client) {
    profile = Domain::resolveDefaultMapFormatProfile(*selected_client);
  }
  profile.container_format = Domain::MapContainerFormat::Otbm;
  profile.otbm_version = Domain::otbmVersionFromRaw(config.otbm_version);
  if (profile.spawn_codec_id.empty()) {
    profile.spawn_codec_id = std::string(
        profile.usesSplitSpawns() ? Domain::SpawnCodecs::kCanarySplit
                                  : Domain::SpawnCodecs::kTfsUnified);
  }
  if ((!explicit_profile ||
       profile.source == Domain::FormatDetectionSource::InferredFromClient) &&
      client_data_ && client_data_->getDetectedFluidMapping().has_value()) {
    profile.fluid_mapping = *client_data_->getDetectedFluidMapping();
  }

  const Domain::EffectiveFormatRules rules =
      Domain::resolveFormatRules(profile, selected_client);
  const bool has_custom_items_ver =
      (config.items_major != 0u || config.items_minor != 0u);
  const uint32_t eff_items_major =
      has_custom_items_ver ? config.items_major : rules.default_items_major;
  const uint32_t eff_items_minor =
      has_custom_items_ver ? config.items_minor : rules.default_items_minor;
  const uint32_t eff_client_ver =
      selected_client ? selected_client->getVersion() : 0u;

  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(config.map_width, config.map_height, eff_client_ver,
                 Domain::toRawOtbmVersion(profile.otbm_version),
                 eff_items_major, eff_items_minor, config.description);
  map->setName(config.map_name);
  map->setFilename(save_path_utf8);
  map->setFormatProfile(profile);
  if (profile.hasZones()) {
    map->setZoneStore(
        loading_service_.zoneCodecs().createEmptyStore(profile.zone_system_id));
  } else {
    map->setZoneStore(nullptr);
  }

  // Emit explicit EXT_* headers and valid empty XML sidecars on new maps so
  // servers never fall back to broken CWD relative paths.
  Services::MapSavingService saving_service(nullptr,
                                            &loading_service_.zoneCodecs());
  saving_service.setSaveHouses(true);
  saving_service.setSaveSpawns(true);

  const std::filesystem::path user_config_dir = storage_paths_.getUserConfigDir();
  const std::filesystem::path crash_marker_path =
      user_config_dir.empty()
          ? std::filesystem::path{}
          : Services::MapBackupService::allocateCrashMarkerPath(user_config_dir);

  const auto save_result = saving_service.save(
      save_path, *map,
      Services::MapSaveOptions{
          .client_version = selected_client,
          .derive_fresh_sidecar_names = true,
          .emit_empty_sidecars = true,
          .crash_marker_path = crash_marker_path,
          .progress =
              [](int percent, const std::string &) {
                if (percent == 100 || percent % 10 == 0) {
                  spdlog::debug("Save progress: {}%", percent);
                }
              },
      });

  if (!save_result.success) {
    Core::UserFeedback::postAlertOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Error, "MapSave",
        "Failed to Create Map",
        save_result.error.empty() ? "Failed to save new map."
                                  : save_result.error);
    return false;
  }

  if (out_profile) {
    *out_profile = std::move(profile);
  }
  return true;
}

bool MapSaveCoordinator::finalizeSaveResult(
    EditorSession *session, const std::filesystem::path &save_path,
    const Services::MapSaveResult &save_result) const {
  if (save_result.success && session && session->getMap()) {
    auto *map = session->getMap();
    const std::string filename = Utils::fromUtf8Path(save_path.filename());
    map->setFilename(Utils::fromUtf8Path(save_path));
    session->setFilePath(save_path);
    session->refreshDiskMtimeFromPath();
    spdlog::info("Map saved successfully. {} tiles, {} items",
                 save_result.tiles_saved, save_result.items_saved);
    session->setModified(false);

    if (!save_result.warnings.empty()) {
      if (feedback_sink_) {
        feedback_sink_->postWarnings({
            .title = "Map Save Warnings",
            .summary = std::format("Saved '{}' with {} warning(s).", filename,
                                   save_result.warnings.size()),
            .warnings = save_result.warnings,
            .source = "MapSave",
            .respect_suppress_preference = true,
        });
      } else {
        for (const auto &w : save_result.warnings) {
          spdlog::warn("Map save warning: {}", w);
        }
      }
    }

    Core::UserFeedback::postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Success, "MapSave",
        std::format("Saved {} ({} tiles)", filename, save_result.tiles_saved));
    return true;
  }

  std::vector<std::string> err_details;
  if (!save_result.failed_restores.empty()) {
    err_details.push_back(
        "Backup files could not be automatically restored and were preserved for recovery:");
    for (const auto &bp : save_result.failed_restores) {
      err_details.push_back(Utils::fromUtf8Path(bp));
    }
  }
  Core::UserFeedback::postAlertOrLog(
      feedback_sink_, Core::UserFeedback::Severity::Error, "MapSave",
      "Failed to Save Map",
      save_result.error.empty() ? "Failed to save map." : save_result.error,
      std::move(err_details));
  return false;
}

void MapSaveCoordinator::performSaveAsync(
    SessionID session_id, const std::filesystem::path &save_path,
    bool is_save_as, std::shared_ptr<SaveCompletionGuard> guard) {
  if (isSaveBusy(/*reject_during_close_flow=*/false)) {
    Core::UserFeedback::postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Warning, "MapSave",
        "Cannot save map while another operation is in progress.");
    guard->resolve(false);
    return;
  }
  auto *session = findSessionById(session_id);
  if (!session || !session->getMap()) {
    guard->resolve(false);
    return;
  }

  const Domain::ChunkedMap *const_map = session->getMap();
  const std::string prev_filename = const_map->getFilename();
  const std::filesystem::path prev_path = Utils::toUtf8Path(prev_filename);
  bool same_path_as_current = false;
  if (!prev_path.empty()) {
    std::error_code eq_ec;
    same_path_as_current =
        (std::filesystem::equivalent(prev_path, save_path, eq_ec) && !eq_ec) ||
        Utils::pathComparisonKey(prev_path) ==
            Utils::pathComparisonKey(save_path);
  }
  const bool effective_is_save_as = is_save_as && !same_path_as_current;
  const bool stem_changed =
      effective_is_save_as &&
      (prev_path.empty() || prev_path.stem() != save_path.stem());
  const bool emit_empty_sidecars = effective_is_save_as || prev_path.empty();
  const bool always_make_backup =
      app_settings_ && app_settings_->alwaysMakeBackup;

  const std::filesystem::path user_config_dir = storage_paths_.getUserConfigDir();
  const std::filesystem::path crash_marker_path =
      user_config_dir.empty()
          ? std::filesystem::path{}
          : Services::MapBackupService::allocateCrashMarkerPath(user_config_dir);

  std::optional<Domain::ClientVersion> loaded_cv_copy;
  if (version_manager_) {
    if (const auto *cv = version_manager_->getLoadedClientSnapshot()) {
      loaded_cv_copy = *cv;
    }
  }

  const Services::ClientDataService *client_data = client_data_;
  const IO::ZoneCodecRegistry *zone_codecs = &loading_service_.zoneCodecs();
  auto shared_result = std::make_shared<Services::MapSaveResult>();

  spdlog::info("Starting async map save to: {}", Utils::fromUtf8Path(save_path));

  save_in_progress_ = true;
  const bool started = operation_runner_.startAsync(
      Core::UserFeedback::AsyncOperationSpec{
          .title = "Saving Map",
          .initial_stage = "Saving map...",
          .cancellable = true,
          .determinate = true,
          .lock_session_id = session_id,
          .owner_token = async_save_owner_.token(),
          .worker =
              [const_map, save_path, client_data, zone_codecs, loaded_cv_copy,
               stem_changed, emit_empty_sidecars, always_make_backup,
               effective_is_save_as, crash_marker_path, shared_result](
                  Core::UserFeedback::IProgressReporter &reporter)
              -> Core::UserFeedback::JobState {
            Services::MapSavingService saving_service(client_data, zone_codecs);
            saving_service.setSaveHouses(true);
            saving_service.setSaveSpawns(true);

            const Services::MapSaveOptions opts{
                .client_version =
                    loaded_cv_copy ? &*loaded_cv_copy : nullptr,
                .derive_fresh_sidecar_names = stem_changed,
                .emit_empty_sidecars = emit_empty_sidecars,
                .always_make_backup = always_make_backup,
                .is_save_as = effective_is_save_as,
                .crash_marker_path = crash_marker_path,
                .is_cancelled =
                    Core::UserFeedback::makeCancelPredicate(reporter),
                .progress = Core::UserFeedback::makeScaledIntProgress(
                    reporter, 0.0f, 1.0f),
            };
            // Strictly uses const ChunkedMap& overload under Read-Freeze lock!
            *shared_result = saving_service.save(save_path, *const_map, opts);
            if (shared_result->success) {
              return Core::UserFeedback::JobState::Completed;
            }
            if (shared_result->cancelled || reporter.isCancelled()) {
              return Core::UserFeedback::JobState::Cancelled;
            }
            return Core::UserFeedback::JobState::Failed;
          },
          .on_complete =
              [this, session_id, save_path, stem_changed, shared_result,
               guard](Core::UserFeedback::JobState final_state) {
                save_in_progress_ = false;
                if (!shared_result->success &&
                    (final_state == Core::UserFeedback::JobState::Cancelled ||
                     shared_result->cancelled)) {
                  Core::UserFeedback::postStatusOrLog(
                      feedback_sink_, Core::UserFeedback::Severity::Info,
                      "MapSave", "Map save cancelled.");
                  guard->resolve(false);
                  return;
                }

                auto *live = findSessionById(session_id);
                if (shared_result->success && live && live->getMap()) {
                  Services::MapSavingService::applyPlannedSidecarsToMap(
                      *live->getMap(), shared_result->planned_sidecars,
                      stem_changed);
                }
                const bool ok =
                    finalizeSaveResult(live, save_path, *shared_result);
                guard->resolve(ok);
              },
      });

  if (!started) {
    save_in_progress_ = false;
    Core::UserFeedback::postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Warning, "MapSave",
        "Cannot save map while another operation is in progress.");
    guard->resolve(false);
  }
}

void MapSaveCoordinator::saveAllModifiedAsync(std::function<void(bool)> cb) {
  auto guard = std::make_shared<SaveCompletionGuard>(std::move(cb));
  if (isSaveBusy(/*reject_during_close_flow=*/true)) {
    Core::UserFeedback::postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Warning, "MapSave",
        "Cannot save maps while another save or close operation is in progress.");
    guard->resolve(false);
    return;
  }
  saveModifiedQueueStep(collectModifiedSessionIds(), 0, std::move(guard));
}

void MapSaveCoordinator::saveModifiedQueueStep(
    std::vector<SessionID> modified_ids, size_t index,
    std::shared_ptr<SaveCompletionGuard> guard) {
  while (index < modified_ids.size()) {
    const SessionID target_id = modified_ids[index];
    int tab_idx = -1;
    EditorSession *session = findSessionById(target_id, &tab_idx);
    if (!session || !session->getMap() || !session->isModified()) {
      ++index;
      continue;
    }
    if (tab_idx >= 0) {
      tab_manager_.setActiveTab(tab_idx);
    }
    saveSessionAsync(
        target_id, [this, modified_ids = std::move(modified_ids), index,
                    guard](bool saved) mutable {
          if (!saved) {
            guard->resolve(false);
            return;
          }
          saveModifiedQueueStep(std::move(modified_ids), index + 1,
                                std::move(guard));
        });
    return;
  }
  guard->resolve(true);
}

} // namespace AppLogic
} // namespace MapEditor
