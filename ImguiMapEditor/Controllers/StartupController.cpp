#include "StartupController.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Domain/NewMapConfig.h"
#include "Domain/OtbmVersion.h"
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

namespace {
[[nodiscard]] bool isConfirmedMissingError(const std::error_code &ec) noexcept {
  return !ec || ec == std::errc::no_such_file_or_directory ||
         ec == std::errc::not_a_directory;
}
} // namespace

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
    if (!result.selected_path.empty() &&
        result.selected_path != selected_map_path_) {
      handleMapSelection(result.selected_path, result.selected_index);
    }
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
}

void StartupController::reportLoadError(std::string_view message) {
  if (!selected_map_path_.empty() &&
      dashboard_service_.evictStagedBrowsedMap(selected_map_path_)) {
    clearSelectionState();
  }
  dialog_.setStatusMessage(std::string(message), true);
}

void StartupController::handleMapSelection(const std::filesystem::path &path,
                                           int index) {
  spdlog::info("Map selected: {}", Utils::fromUtf8Path(path));

  selected_map_path_ = path;
  dialog_.setSelectedIndex(index);
  dialog_.setManualClientOverride(false);
  dialog_.setIgnoreSignatures(false);
  dialog_.setStatusMessage("");

  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    const bool confirmed_missing = isConfirmedMissingError(ec);
    const std::string err_desc =
        confirmed_missing
            ? std::string("Selected map file is missing on disk.")
            : std::format("Cannot access map file: {}",
                          Utils::formatErrorCode(ec));
    UI::SelectedMapInfo err_info;
    err_info.name = Utils::fromUtf8Path(path.filename());
    err_info.valid = false;
    err_info.description = err_desc;
    dialog_.setSelectedMapMissing(confirmed_missing);
    dialog_.setSelectedMapInfo(err_info);
    matched_client_index_ = 0;
    dialog_.setClientInfo({});
    dialog_.setSignatureMismatch(false, "");
    dialog_.setClientNotConfigured(false);
    dialog_.setLoadEnabled(false);
    dialog_.setStatusMessage(
        confirmed_missing ? std::string("Selected map file is missing on disk")
                          : err_desc,
        true);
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
    dialog_.setStatusMessage(map_info.description.empty()
                                 ? "Failed to read OTBM header"
                                 : map_info.description,
                             true);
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
  dialog_.setStatusMessage("");
  evaluateClientCompatibility(selected_version);
}

void StartupController::handleAutoMatchClient() {
  dialog_.setManualClientOverride(false);
  dialog_.setIgnoreSignatures(false);
  dialog_.setStatusMessage("");
  if (!selected_map_path_.empty()) {
    handleClientAutoMatch(selected_map_path_);
  }
}

void StartupController::handleBrowseMap() {
  spdlog::info("Opening file dialog for map selection");
  if (!file_dialog_service_) {
    const std::string msg = "File dialog service is unavailable.";
    dialog_.setStatusMessage(msg, true);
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
          dialog_.setStatusMessage(err, true);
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

        std::error_code ec;
        const bool exists = std::filesystem::exists(path, ec) && !ec;
        const UI::SelectedMapInfo map_info =
            exists ? peekSelectedMapInfo(path, registry_)
                   : UI::SelectedMapInfo{};
        if (!exists || !map_info.valid) {
          const std::string filename = Utils::fromUtf8Path(path.filename());
          const bool confirmed_missing = isConfirmedMissingError(ec);
          const std::string reason =
              !exists
                  ? (confirmed_missing
                         ? std::string(
                               "Selected map file does not exist on disk.")
                         : std::format("Cannot access map file: {}",
                                       Utils::formatErrorCode(ec)))
                  : (map_info.description.empty()
                         ? std::string("Failed to read OTBM map header.")
                         : map_info.description);
          clearSelectionState();
          dialog_.setStatusMessage(reason, true);
          Core::UserFeedback::postAlertOrLog(
              feedback_sink_, Core::UserFeedback::Severity::Error, "Startup",
              "Invalid Map File",
              std::format("Cannot open '{}': {}",
                          filename.empty() ? Utils::fromUtf8Path(path)
                                           : filename,
                          reason),
              {Utils::fromUtf8Path(path)});
          return;
        }

        const int staged_index = dashboard_service_.stageBrowsedMap(path);
        handleMapSelection(path, staged_index);
      });
}

void StartupController::handleBrowseSecMap() {
  spdlog::info("Opening folder dialog for .sec map selection");
  if (!file_dialog_service_) {
    const std::string msg = "File dialog service is unavailable.";
    dialog_.setStatusMessage(msg, true);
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
          dialog_.setStatusMessage(err, true);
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
          const int staged_index = dashboard_service_.stageBrowsedMap(path);
          dialog_.setSelectedIndex(staged_index);
          dialog_.setSelectedMapMissing(false);
          dialog_.setManualClientOverride(false);
          dialog_.setIgnoreSignatures(false);
          dialog_.setStatusMessage("");
          selectSECMapFolder(path);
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
          dialog_.setStatusMessage(probe.map_info.description, true);

          const std::string folder_name = Utils::fromUtf8Path(path.filename());
          Core::UserFeedback::postAlertOrLog(
              feedback_sink_, Core::UserFeedback::Severity::Error, "Startup",
              "Invalid SEC Map Folder",
              std::format("Cannot open '{}': {}",
                          folder_name.empty() ? Utils::fromUtf8Path(path)
                                              : folder_name,
                          probe.map_info.description),
              {Utils::fromUtf8Path(path)});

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

  dialog_.setDetectedFluidMapping(map_ops_.getDetectedFluidMapping());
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
          dialog_.setStatusMessage(err, true);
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
          const int new_index = dashboard_service_.stageBrowsedMap(save_path);
          handleMapSelection(save_path, new_index);
          if (selected_client_index != 0u) {
            handleClientSelection(selected_client_index);
          }
        }
      });
}

void StartupController::handleLoadMap() {
  if (!dialog_.canLoadNow()) {
    if (selected_map_path_.empty()) {
      Core::UserFeedback::postAlertOrLog(
          feedback_sink_, Core::UserFeedback::Severity::Info, "Startup",
          "Load Map", "Select a map before loading.");
      return;
    }
    const std::string filename =
        Utils::fromUtf8Path(selected_map_path_.filename());
    const std::string display_name =
        filename.empty() ? Utils::fromUtf8Path(selected_map_path_) : filename;
    if (dialog_.isSelectedMapMissing()) {
      Core::UserFeedback::postAlertOrLog(
          feedback_sink_, Core::UserFeedback::Severity::Error, "Startup",
          "Map File Not Found",
          std::format("Cannot open '{}': Selected map file does not exist on "
                      "disk.",
                      display_name),
          {Utils::fromUtf8Path(selected_map_path_)});
      return;
    }
    if (!dialog_.getSelectedMapInfo().valid) {
      const std::string reason =
          dialog_.getSelectedMapInfo().description.empty()
              ? "Failed to read OTBM map header."
              : dialog_.getSelectedMapInfo().description;
      Core::UserFeedback::postAlertOrLog(
          feedback_sink_, Core::UserFeedback::Severity::Error, "Startup",
          "Invalid Map File",
          std::format("Cannot open '{}': {}", display_name, reason),
          {Utils::fromUtf8Path(selected_map_path_)});
      return;
    }
    if (dialog_.isClientNotConfigured()) {
      Core::UserFeedback::postAlertOrLog(
          feedback_sink_, Core::UserFeedback::Severity::Warning, "Startup",
          "Client Not Configured",
          "Select or configure a ready client profile before loading.");
      return;
    }
    if (dialog_.isSignatureMismatch()) {
      const bool is_sec = dialog_.getSelectedMapInfo().is_sec;
      Core::UserFeedback::postAlertOrLog(
          feedback_sink_, Core::UserFeedback::Severity::Warning, "Startup",
          "Client Mismatch",
          is_sec ? "SEC maps require an SRV client. Select an SRV client "
                   "profile before loading."
                 : "The selected client does not match the map items version. "
                   "Enable 'Force Load' to load anyway.");
      return;
    }
    Core::UserFeedback::postAlertOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Warning, "Startup",
        "Load Map",
        "Unable to load the selected map with the current configuration.");
    return;
  }

  if (Utils::isConfirmedMissingPath(selected_map_path_)) {
    const std::filesystem::path missing_path = selected_map_path_;
    const std::string filename = Utils::fromUtf8Path(missing_path.filename());
    const std::string display_name =
        filename.empty() ? Utils::fromUtf8Path(missing_path) : filename;
    const int target_idx = dashboard_service_.stageBrowsedMap(missing_path);
    if (target_idx < 0) {
      clearSelectionState();
      dialog_.setStatusMessage("Selected map file is missing on disk", true);
    } else {
      handleMapSelection(missing_path, target_idx);
    }
    Core::UserFeedback::postAlertOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Error, "Startup",
        "Map File Not Found",
        std::format("Cannot open '{}': Selected map file does not exist on "
                    "disk.",
                    display_name),
        {Utils::fromUtf8Path(missing_path)});
    return;
  }

  if (const int target_idx =
          dashboard_service_.stageBrowsedMap(selected_map_path_);
      target_idx >= 0) {
    dialog_.setSelectedIndex(target_idx);
  }

  dialog_.setStatusMessage("");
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
  if (recent_locations_.removeRecentMap(path)) {
    recent_locations_.saveToConfig(config_);
    config_.save();
  }
}

void StartupController::handleClearMissingRecentMaps() {
  const auto clear_result =
      dashboard_service_.clearMissingRecentMaps(selected_map_path_);
  if (recent_locations_.removeMissingRecentMaps() > 0u) {
    recent_locations_.saveToConfig(config_);
    config_.save();
  }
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
    dialog_.setStatusMessage(msg, true);
    if (feedback_sink_) {
      feedback_sink_->postAlert({
          .severity = Core::UserFeedback::Severity::Error,
          .title = "Cannot Open Folder",
          .summary = msg,
          .source = "Startup",
      });
    } else {
      spdlog::warn("{}", msg);
    }
    return;
  }
  if (!system_launcher_) {
    spdlog::warn("System launcher not configured");
    return;
  }
  if (!system_launcher_->openDirectory(dir)) {
    const std::string msg =
        "Could not open folder in file manager: " + Utils::fromUtf8Path(dir);
    dialog_.setStatusMessage(msg, true);
    if (feedback_sink_) {
      feedback_sink_->postAlert({
          .severity = Core::UserFeedback::Severity::Error,
          .title = "Cannot Open Folder",
          .summary = msg,
          .source = "Startup",
      });
    } else {
      spdlog::warn("{}", msg);
    }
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
