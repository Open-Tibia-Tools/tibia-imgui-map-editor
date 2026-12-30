#include "StartupController.h"
#include "Domain/NewMapConfig.h"
#include "Domain/OtbmVersion.h"
#include "Services/Map/MapBackupService.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <format>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace MapEditor {
namespace AppLogic {

StartupController::~StartupController() = default;

StartupController::StartupController(
    UI::StartupDialog &dialog, Core::IStartupMapOperations &map_ops,
    Services::ConfigService &config, Services::ClientVersionRegistry &registry,
    Services::RecentLocationsService &recent_locations,
    Core::IAppStateQuery &state_manager)
    : dialog_(dialog), map_ops_(map_ops), config_(config), registry_(registry),
      recent_locations_(recent_locations), state_manager_(state_manager),
      dashboard_service_(config, registry) {
  refreshClientRowsCache();
  refreshRecentMapsCache();
  spdlog::info("StartupController initialized");
}

void StartupController::update() {
  if (!dialog_.hasResult()) {
    return;
  }

  auto result = dialog_.consumeResult();

  switch (result.action) {
  case UI::StartupDialog::Action::SelectRecentMap:
    handleMapSelection(result.selected_path, result.selected_index);
    break;

  case UI::StartupDialog::Action::SelectClient:
    handleClientSelection(result.selected_client_index);
    break;

  case UI::StartupDialog::Action::BrowseMap:
    handleBrowseMap();
    break;

  case UI::StartupDialog::Action::BrowseSecMap:
    handleBrowseSecMap();
    break;

  case UI::StartupDialog::Action::NewMap:
    handleNewMapFlow();
    break;

  case UI::StartupDialog::Action::NewMapConfirmed:
    handleNewMapConfirmed(result.new_map_config);
    break;

  case UI::StartupDialog::Action::ClientConfiguration:
    handleClientConfiguration();
    break;

  case UI::StartupDialog::Action::Preferences:
    handlePreferences();
    break;

  case UI::StartupDialog::Action::LoadMap:
    handleLoadMap();
    break;

  case UI::StartupDialog::Action::AutoMatchClient:
    handleAutoMatchClient();
    break;

  case UI::StartupDialog::Action::RemoveRecentMap:
    handleRemoveRecentMap(result.selected_path);
    break;

  case UI::StartupDialog::Action::ClearMissingRecentMaps:
    handleClearMissingRecentMaps();
    break;

  case UI::StartupDialog::Action::OpenRecentFolder:
    handleOpenRecentFolder(result.selected_path);
    break;

  case UI::StartupDialog::Action::RefreshClients:
    refreshCaches();
    break;

  case UI::StartupDialog::Action::Exit:
    requestExit();
    break;

  default:
    break;
  }
}

void StartupController::refreshClientRowsCache() {
  dialog_.setCachedClients(dashboard_service_.buildClientRows());
}

void StartupController::refreshRecentMapsCache() {
  dashboard_service_.refreshRecentMapsCache();
}

void StartupController::refreshCaches() {
  refreshRecentMapsCache();
  refreshAfterClientConfigChange();
}

UI::SelectedMapInfo StartupController::buildSelectedMapInfo(
    const std::filesystem::path &path, const IO::OtbmResult &otbm_result,
    const Services::ClientVersionRegistry &registry) {
  return Presentation::StartupDashboardService::buildSelectedMapInfo(
      path, otbm_result, registry);
}

UI::SelectedMapInfo StartupController::peekSelectedMapInfo(
    const std::filesystem::path &path,
    const Services::ClientVersionRegistry &registry) {
  return Presentation::StartupDashboardService::peekSelectedMapInfo(path,
                                                                    registry);
}

void StartupController::applyCompatibility(
    const Presentation::StartupClientCompatibility &compat) {
  dialog_.setClientInfo(compat.client_info);
  dialog_.setClientNotConfigured(compat.client_not_configured);
  dialog_.setSignatureMismatch(compat.signature_mismatch,
                               compat.mismatch_message);
  dialog_.setLoadEnabled(compat.load_enabled);
  dialog_.setStatusMessage(compat.status_message);
}

void StartupController::clearSelectionState() {
  selected_map_path_.clear();
  matched_client_index_ = 0;
  dialog_.setSelectedIndex(-1);
  dialog_.setSelectedMapInfo({});
  dialog_.setClientInfo({});
  dialog_.setSelectedMapMissing(false);
  dialog_.setManualClientOverride(false);
  dialog_.setIgnoreSignatures(false);
  dialog_.setSignatureMismatch(false, "");
  dialog_.setClientNotConfigured(false);
  dialog_.setLoadEnabled(false);
  dialog_.setStatusMessage("");
  dialog_.clearLoadError();
}

void StartupController::reportLoadError(std::string_view message) {
  dialog_.setLoadError(std::string(message));
  dialog_.setStatusMessage(std::string(message));
}

void StartupController::handleMapSelection(const std::filesystem::path &path,
                                           int index) {
  spdlog::info("Map selected: {}", Utils::fromUtf8Path(path));

  selected_map_path_ = path;
  dialog_.setSelectedIndex(index);
  dialog_.setManualClientOverride(false);
  dialog_.setIgnoreSignatures(false);
  dialog_.setStatusMessage("");
  dialog_.clearLoadError();

  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    UI::SelectedMapInfo missing_info;
    missing_info.name = Utils::fromUtf8Path(path.filename());
    missing_info.valid = false;
    missing_info.description = "Selected map file is missing on disk.";
    dialog_.setSelectedMapMissing(true);
    dialog_.setSelectedMapInfo(missing_info);
    matched_client_index_ = 0;
    dialog_.setClientInfo({});
    dialog_.setSignatureMismatch(false, "");
    dialog_.setClientNotConfigured(false);
    dialog_.setLoadEnabled(false);
    dialog_.setStatusMessage("Selected map file is missing on disk");
    return;
  }

  dialog_.setSelectedMapMissing(false);
  const UI::SelectedMapInfo map_info = peekSelectedMapInfo(path, registry_);
  dialog_.setSelectedMapInfo(map_info);

  if (!map_info.valid) {
    matched_client_index_ = 0;
    dialog_.setClientInfo({});
    dialog_.setSignatureMismatch(false, "");
    dialog_.setClientNotConfigured(false);
    dialog_.setLoadEnabled(false);
    dialog_.setStatusMessage("Failed to read OTBM header");
    spdlog::warn("Failed to read map header: {}", map_info.description);
    return;
  }

  if (!map_info.is_sec) {
    spdlog::info(
        "OTBM header: {}x{}, client ver {}, OTBM v{} (raw {}), OTB {}.{}, gz={}",
        map_info.width, map_info.height, map_info.client_version,
        map_info.displayOtbmVersion(), map_info.otbm_version,
        map_info.items_major_version, map_info.items_minor_version,
        map_info.is_compressed);
  }

  handleClientAutoMatch(path);
}

void StartupController::handleClientAutoMatch(
    const std::filesystem::path &map_path) {
  spdlog::info("Attempting client auto-match for: {}",
               Utils::fromUtf8Path(map_path));

  matched_client_index_ = 0;
  const Domain::ClientVersion *matched_version =
      dashboard_service_.autoMatchClient(map_path,
                                         dialog_.getSelectedMapInfo());
  if (matched_version) {
    matched_client_index_ = matched_version->getIndex();
  }

  evaluateClientCompatibility(matched_version);
}

void StartupController::evaluateClientCompatibility(
    const Domain::ClientVersion *client) {
  applyCompatibility(Presentation::StartupDashboardService::evaluateCompatibility(
      client, dialog_.getSelectedMapInfo(),
      registry_.getStoragePaths().getBundledDataDir()));
}

void StartupController::handleClientSelection(uint32_t index) {
  spdlog::info("Manual client selection: index {}", index);

  const auto *selected_version = registry_.getVersion(index);
  if (!selected_version) {
    spdlog::warn("Selected client index {} not found in registry", index);
    return;
  }

  matched_client_index_ = index;
  dialog_.setManualClientOverride(true);
  dialog_.setIgnoreSignatures(false);
  dialog_.clearLoadError();
  evaluateClientCompatibility(selected_version);
}

void StartupController::handleAutoMatchClient() {
  dialog_.setManualClientOverride(false);
  dialog_.setIgnoreSignatures(false);
  dialog_.clearLoadError();
  if (!selected_map_path_.empty()) {
    handleClientAutoMatch(selected_map_path_);
  }
}

void StartupController::handleBrowseMap() {
  spdlog::info("Opening file dialog for map selection");
  if (!file_dialog_service_) {
    const std::string msg = "File dialog service is unavailable.";
    dialog_.setLoadError(msg);
    if (feedback_sink_) {
      feedback_sink_->postAlert({
          .severity = Core::UserFeedback::Severity::Error,
          .title = "File Dialog Error",
          .summary = msg,
          .source = "Startup",
      });
    } else {
      spdlog::warn("File dialog service not configured");
    }
    return;
  }

  Core::OpenFileDialogOptions opts;
  opts.filters = {{"Map Files", "otbm;map"}};
  file_dialog_service_->showOpenFileDialog(
      opts, file_dialog_owner_.token(),
      [this](const Core::FileDialogResult &res) {
        if (!state_manager_.isInStartupState()) {
          return;
        }
        if (res.outcome == Core::FileDialogOutcome::Error) {
          const std::string err =
              res.error.empty() ? "Failed to open file dialog." : res.error;
          dialog_.setLoadError(err);
          if (feedback_sink_) {
            feedback_sink_->postAlert({
                .severity = Core::UserFeedback::Severity::Error,
                .title = "Browse Map Failed",
                .summary = err,
                .source = "Startup",
            });
          } else {
            spdlog::error("Browse map dialog failed: {}", err);
          }
          return;
        }
        if (!res.isSelected()) {
          return;
        }
        const std::filesystem::path &path = res.firstPath();

        config_.addRecentFile(Utils::fromUtf8Path(path));
        refreshRecentMapsCache();

        handleMapSelection(path, 0);
        recent_locations_.addRecentMap(path, matched_client_index_);
      });
}

void StartupController::handleBrowseSecMap() {
  spdlog::info("Opening folder dialog for .sec map selection");
  if (!file_dialog_service_) {
    const std::string msg = "File dialog service is unavailable.";
    dialog_.setLoadError(msg);
    if (feedback_sink_) {
      feedback_sink_->postAlert({
          .severity = Core::UserFeedback::Severity::Error,
          .title = "File Dialog Error",
          .summary = msg,
          .source = "Startup",
      });
    } else {
      spdlog::warn("File dialog service not configured");
    }
    return;
  }

  file_dialog_service_->showOpenFolderDialog(
      {}, file_dialog_owner_.token(),
      [this](const Core::FileDialogResult &res) {
        if (!state_manager_.isInStartupState()) {
          return;
        }
        if (res.outcome == Core::FileDialogOutcome::Error) {
          const std::string err =
              res.error.empty() ? "Failed to open folder dialog." : res.error;
          dialog_.setLoadError(err);
          if (feedback_sink_) {
            feedback_sink_->postAlert({
                .severity = Core::UserFeedback::Severity::Error,
                .title = "Browse SEC Folder Failed",
                .summary = err,
                .source = "Startup",
            });
          } else {
            spdlog::error("Browse SEC folder dialog failed: {}", err);
          }
          return;
        }
        if (!res.isSelected()) {
          return;
        }
        const std::filesystem::path &path = res.firstPath();
        const auto probe =
            Presentation::StartupDashboardService::probeSecMapFolder(path);

        if (probe.status ==
            Presentation::SecFolderProbeResult::Status::Valid) {
          dialog_.clearLoadError();
          dialog_.setStatusMessage("");
          config_.addRecentFile(Utils::fromUtf8Path(path));
          refreshRecentMapsCache();

          selectSECMapFolder(path);
          recent_locations_.addRecentMap(path, matched_client_index_);
        } else {
          // Clear stale selection & footer state so prior map's status never
          // leaks onto an invalid or unreadable SEC folder.
          selected_map_path_.clear();
          matched_client_index_ = 0;
          dialog_.setSelectedIndex(-1);
          dialog_.setSelectedMapMissing(false);
          dialog_.setSelectedMapInfo(probe.map_info);
          dialog_.setClientInfo({});
          dialog_.setManualClientOverride(false);
          dialog_.setIgnoreSignatures(false);
          dialog_.setSignatureMismatch(false, "");
          dialog_.setClientNotConfigured(false);
          dialog_.setLoadEnabled(false);
          dialog_.setStatusMessage(probe.map_info.description);
          dialog_.setLoadError(probe.map_info.description);

          if (probe.status ==
              Presentation::SecFolderProbeResult::Status::Unreadable) {
            spdlog::error("Failed to read SEC folder: {}", probe.error_message);
          } else {
            spdlog::warn("Selected folder does not contain .sec files: {}",
                         Utils::fromUtf8Path(path));
          }
        }
      });
}

void StartupController::selectSECMapFolder(const std::filesystem::path &folder) {
  selected_map_path_ = folder;
  dialog_.setSelectedMapInfo(
      Presentation::StartupDashboardService::makeSecMapInfo(folder));
  handleClientAutoMatch(folder);
}

void StartupController::handleNewMapFlow() {
  spdlog::info("Opening new map modal");

  const auto detected_fluid =
      detected_fluid_mapping_provider_ ? detected_fluid_mapping_provider_()
                                       : map_ops_.getDetectedFluidMapping();
  dialog_.setDetectedFluidMapping(detected_fluid);
  dialog_.showNewMapModal();
}

void StartupController::handleNewMapConfirmed(
    const UI::NewMapPanel::State &config) {
  spdlog::info("Creating new map: {} ({}x{})", config.map_name,
               config.map_width, config.map_height);

  Domain::NewMapConfig map_config;
  map_config.map_name = config.map_name;
  map_config.map_width = config.map_width;
  map_config.map_height = config.map_height;
  map_config.otbm_version = config.otbm_version;
  map_config.items_major = config.items_major;
  map_config.items_minor = config.items_minor;
  map_config.client_index = config.selected_client_index;
  map_config.description = config.description;
  map_config.format_profile = config.format_profile;
  map_config.format_profile->otbm_version =
      Domain::otbmVersionFromRaw(config.otbm_version);

  if (!file_dialog_service_) {
    spdlog::warn("File dialog service not configured");
    return;
  }

  std::string default_name = config.map_name;
  if (!Utils::endsWithInsensitive(default_name, ".otbm")) {
    default_name += ".otbm";
  }

  Core::SaveFileDialogOptions opts;
  opts.filters = {{"OTBM Maps", "otbm"}};
  opts.default_filename = std::move(default_name);

  file_dialog_service_->showSaveFileDialog(
      opts, file_dialog_owner_.token(),
      [this, map_config, selected_client_index = config.selected_client_index](
          const Core::FileDialogResult &res) {
        if (!state_manager_.isInStartupState()) {
          return;
        }
        if (res.outcome == Core::FileDialogOutcome::Error) {
          const std::string err =
              res.error.empty() ? "Failed to open save dialog." : res.error;
          dialog_.setLoadError(err);
          if (feedback_sink_) {
            feedback_sink_->postAlert({
                .severity = Core::UserFeedback::Severity::Error,
                .title = "Save Dialog Failed",
                .summary = err,
                .source = "Startup",
            });
          } else {
            spdlog::error("New map save dialog failed: {}", err);
          }
          return;
        }
        if (!res.isSelected()) {
          return;
        }
        const std::filesystem::path &save_path = res.firstPath();
        if (map_ops_.createAndSaveNewMap(map_config, save_path)) {
          refreshRecentMapsCache();
          handleMapSelection(save_path, 0);
          if (selected_client_index != 0u) {
            handleClientSelection(selected_client_index);
          }
        }
      });
}

void StartupController::handleLoadMap() {
  dialog_.clearLoadError();
  spdlog::info("Loading map: {} (ignore_signatures={})",
               Utils::fromUtf8Path(selected_map_path_),
               dialog_.isIgnoreSignatures());

  map_ops_.handleOpenRecentMap(selected_map_path_, matched_client_index_,
                               dialog_.isIgnoreSignatures());
}

void StartupController::handleClientConfiguration() {
  spdlog::info("Opening client configuration dialog");

  if (on_open_client_config_) {
    on_open_client_config_();
  } else {
    spdlog::warn("Client configuration callback not set");
  }
}

void StartupController::selectClientForSwitch(uint32_t client_index) {
  if (client_index == 0) {
    return;
  }
  if (registry_.getVersion(client_index) != nullptr) {
    handleClientSelection(client_index);
  }
}

void StartupController::refreshAfterClientConfigChange() {
  refreshClientRowsCache();

  if (!selected_map_path_.empty()) {
    if (dialog_.isManualClientOverride() &&
        registry_.getVersion(matched_client_index_) != nullptr) {
      evaluateClientCompatibility(registry_.getVersion(matched_client_index_));
    } else {
      handleClientAutoMatch(selected_map_path_);
    }
    return;
  }

  if (matched_client_index_ != 0 &&
      registry_.getVersion(matched_client_index_) != nullptr) {
    evaluateClientCompatibility(registry_.getVersion(matched_client_index_));
  } else {
    matched_client_index_ = 0;
    dialog_.setClientInfo({});
    dialog_.setClientNotConfigured(false);
    dialog_.setSignatureMismatch(false, "");
    dialog_.setLoadEnabled(false);
  }
}

void StartupController::handleRemoveRecentMap(
    const std::filesystem::path &path) {
  if (dashboard_service_.removeRecentMap(path, selected_map_path_)) {
    clearSelectionState();
  }
}

void StartupController::handleClearMissingRecentMaps() {
  const auto clear_result =
      dashboard_service_.clearMissingRecentMaps(selected_map_path_);
  if (selected_map_path_.empty()) {
    return;
  }

  if (clear_result.selected_was_missing) {
    clearSelectionState();
  } else {
    dialog_.setSelectedIndex(clear_result.updated_selected_index);
  }
}

void StartupController::handleOpenRecentFolder(
    const std::filesystem::path &path) {
  std::error_code ec;
  const std::filesystem::path dir =
      std::filesystem::is_directory(path, ec) ? path : path.parent_path();
  if (dir.empty() || !std::filesystem::exists(dir, ec)) {
    const std::string msg =
        "Containing folder does not exist: " + Utils::fromUtf8Path(dir);
    dialog_.setLoadError(msg);
    spdlog::warn("{}", msg);
    return;
  }
  if (!system_launcher_) {
    spdlog::warn("System launcher not configured");
    return;
  }
  if (!system_launcher_->openDirectory(dir)) {
    const std::string msg =
        "Could not open folder in file manager: " + Utils::fromUtf8Path(dir);
    dialog_.setLoadError(msg);
    spdlog::warn("{}", msg);
  }
}

void StartupController::handlePreferences() {
  spdlog::info("Opening preferences dialog");

  if (on_open_preferences_) {
    on_open_preferences_();
  } else {
    spdlog::warn("Preferences callback not set");
  }
}

void StartupController::checkCrashRecovery(
    const std::filesystem::path &user_config_dir_override) {
  if (!feedback_sink_) {
    return;
  }
  const std::filesystem::path config_dir =
      user_config_dir_override.empty()
          ? registry_.getStoragePaths().getUserConfigDir()
          : user_config_dir_override;
  if (config_dir.empty()) {
    return;
  }

  const auto records = Services::MapBackupService::scanCrashMarkers(config_dir);
  for (const auto &record : records) {
    const std::string target_name =
        record.target_otbm.empty()
            ? std::string("an open map")
            : Utils::fromUtf8Path(record.target_otbm.filename());
    std::vector<std::string> details;
    details.reserve(record.backup_paths.size());
    for (const auto &bp : record.backup_paths) {
      details.push_back(Utils::fromUtf8Path(bp));
    }

    const auto tok = feedback_owner_.token();
    Core::UserFeedback::ChoiceRequest req;
    req.severity = Core::UserFeedback::Severity::Warning;
    req.title = "Editor Crashed";
    req.message = std::format(
        "The editor did not finish saving \"{}\". Backup files were found on "
        "disk.\n\nWould you like to recover the previous map files?",
        target_name);
    req.details = std::move(details);
    req.source = "CrashRecovery";
    req.owner_token = tok;
    req.options.push_back(Core::UserFeedback::ChoiceOption{
        .label = "Recover Map",
        .icon = ICON_FA_ROTATE_LEFT,
        .emphasis = Core::UserFeedback::ButtonEmphasis::PrimaryAccent,
        .on_selected =
            [this, record, target_name, tok]() {
              if (!tok.isAlive()) {
                return;
              }
              const auto res =
                  Services::MapBackupService::recoverFromBackups(record);
              if (res.success) {
                std::string del_err;
                const bool marker_deleted =
                    Services::MapBackupService::deleteCrashMarker(
                        record.marker_path, &del_err);
                refreshRecentMapsCache();
                if (feedback_sink_) {
                  feedback_sink_->postStatus({
                      .severity = Core::UserFeedback::Severity::Success,
                      .summary = std::format(
                          "Recovered {} backup file(s) for {}.",
                          res.restored_count, target_name),
                      .source = "CrashRecovery",
                      .record_in_log = true,
                  });
                  if (!marker_deleted) {
                    feedback_sink_->postAlert({
                        .severity = Core::UserFeedback::Severity::Warning,
                        .priority = Core::UserFeedback::ModalPriority::Front,
                        .title = "Crash Marker Cleanup Failed",
                        .summary =
                            del_err.empty()
                                ? "Recovered map files, but failed to delete the crash recovery marker."
                                : del_err,
                        .source = "CrashRecovery",
                    });
                  }
                }
                return;
              }
              std::vector<std::string> failed_details;
              failed_details.reserve(res.failed_paths.size());
              for (const auto &fp : res.failed_paths) {
                failed_details.push_back(Utils::fromUtf8Path(fp));
              }
              if (feedback_sink_) {
                feedback_sink_->postAlert({
                    .severity = Core::UserFeedback::Severity::Error,
                    .priority = Core::UserFeedback::ModalPriority::Front,
                    .title = "Map Recovery Failed",
                    .summary = res.error.empty()
                                   ? "Failed to restore one or more backup files."
                                   : res.error,
                    .details = std::move(failed_details),
                    .source = "CrashRecovery",
                });
              }
            },
    });
    req.options.push_back(Core::UserFeedback::ChoiceOption{
        .label = "Ignore",
        .icon = ICON_FA_XMARK,
        .emphasis = Core::UserFeedback::ButtonEmphasis::SubtleDismiss,
        .on_selected =
            [this, record, tok]() {
              if (!tok.isAlive()) {
                return;
              }
              std::string del_err;
              if (!Services::MapBackupService::deleteCrashMarker(
                      record.marker_path, &del_err)) {
                if (feedback_sink_) {
                  feedback_sink_->postAlert({
                      .severity = Core::UserFeedback::Severity::Error,
                      .priority = Core::UserFeedback::ModalPriority::Front,
                      .title = "Failed to Dismiss Crash Marker",
                      .summary = del_err.empty()
                                     ? "Failed to delete crash recovery marker file."
                                     : del_err,
                      .source = "CrashRecovery",
                  });
                }
                return;
              }
              if (feedback_sink_) {
                feedback_sink_->postStatus({
                    .severity = Core::UserFeedback::Severity::Info,
                    .summary = "Ignored crash recovery backup files.",
                    .source = "CrashRecovery",
                });
              }
            },
    });
    // Pressing Esc dismisses without deleting the marker so backups are never
    // silently discarded without an explicit user choice.
    req.on_escape = []() {};

    feedback_sink_->requestChoice(std::move(req));
  }
}

void StartupController::requestExit() {
  spdlog::info("Exit requested");
  if (on_exit_) {
    on_exit_();
  } else {
    spdlog::warn("Exit callback not set");
  }
}

} // namespace AppLogic
} // namespace MapEditor
