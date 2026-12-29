#include "StartupController.h"
#include "Domain/FormatRules.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/ClientSignatureDetector.h"
#include "Services/StoragePaths.h"
#include "UI/Dialogs/Startup/StartupUiHelpers.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <spdlog/spdlog.h>
#include <sstream>
#include <system_error>

namespace MapEditor {
namespace AppLogic {

namespace {

bool pathsEqual(const std::filesystem::path &a, const std::filesystem::path &b) {
  std::error_code ec;
  if (std::filesystem::equivalent(a, b, ec)) {
    return true;
  }
  return a.lexically_normal() == b.lexically_normal();
}

} // namespace

void StartupController::evaluateClientCompatibility(
    const Domain::ClientVersion *client) {
  UI::ClientInfo client_info;
  const auto &map_info = dialog_.getSelectedMapInfo();

  if (!client) {
    client_info.version = 0;
    client_info.version_string = "Unknown";
    client_info.signatures_match = false;
    client_info.status = "Not Found";
    dialog_.setClientInfo(client_info);
    dialog_.setClientNotConfigured(true);
    dialog_.setSignatureMismatch(false, "");
    dialog_.setLoadEnabled(false);
    dialog_.setStatusMessage("No matching client found. Select or configure a client.");
    return;
  }

  const uint32_t version_num = client->getVersion();
  client_info.version = version_num;
  client_info.version_string =
      std::format("Tibia {}.{:02}", version_num / 100, version_num % 100);

  std::ostringstream dat_ss, spr_ss;
  dat_ss << std::uppercase << std::hex << client->getDatSignature();
  spr_ss << std::uppercase << std::hex << client->getSprSignature();
  client_info.dat_signature = dat_ss.str();
  client_info.spr_signature = spr_ss.str();

  client_info.otbm_version = client->getOtbmVersion();
  client_info.supported_otbm_versions = UI::formatSupportedOtbmVersions(
      client->getMapVersionsSupported(), client->getOtbmVersion());
  client_info.otbm_matches = false;
  client_info.items_major_version = client->getOtbMajor();
  client_info.items_minor_version = client->getOtbVersion();
  client_info.config_type =
      UI::AvailableClientsPanel::dataSourceBadge(client->getDataSource());
  client_info.client_name = client->getName();
  client_info.data_directory = client->getDataDirectory();
  client_info.description = client->getDescription();

  const auto data_root = Services::StoragePaths::getBundledDataDir();
  const bool configured = client->isConfigured() && client->validateFiles(data_root);
  dialog_.setClientNotConfigured(!configured);
  dialog_.setStatusMessage("");

  if (!map_info.valid) {
    client_info.signatures_match = configured;
    client_info.status = configured ? "Ready" : "Not Configured";
    dialog_.setClientInfo(client_info);
    dialog_.setSignatureMismatch(false, "");
    dialog_.setLoadEnabled(false);
    return;
  }

  if (map_info.is_sec) {
    const bool is_srv = (client->getDataSource() == Domain::ItemDataSource::SRV);
    client_info.otbm_matches = is_srv;
    client_info.signatures_match = is_srv;
    client_info.status = is_srv ? "Compatible (SEC)" : "Requires SRV Client";
    dialog_.setClientInfo(client_info);
    dialog_.setSignatureMismatch(!is_srv,
                                 is_srv ? "" : "SEC maps require an SRV client.");
    dialog_.setLoadEnabled(is_srv);
    return;
  }

  const auto &supported = client->getMapVersionsSupported();
  const bool otbm_match =
      (client_info.otbm_version == map_info.otbm_version) ||
      (std::find(supported.begin(), supported.end(), map_info.otbm_version) !=
       supported.end());
  client_info.otbm_matches = otbm_match;
  if (otbm_match) {
    client_info.otbm_version = map_info.otbm_version;
  }

  const bool is_otbm_v5_or_v6 =
      (map_info.otbm_version >=
       Domain::toRawOtbmVersion(Domain::OtbmVersion::V5));
  const bool protobuf_v5_compat =
      is_otbm_v5_or_v6 &&
      client->getDataSource() == Domain::ItemDataSource::Protobuf &&
      ((map_info.items_major_version == 0u &&
        map_info.items_minor_version == 0u) ||
       (map_info.items_major_version == 4u &&
        map_info.items_minor_version == 4u));
  const bool items_compatible =
      protobuf_v5_compat ||
      ((client_info.items_major_version == map_info.items_major_version) &&
       (client_info.items_minor_version == map_info.items_minor_version));

  if (items_compatible) {
    client_info.signatures_match = true;
    client_info.status =
        otbm_match ? "Compatible" : "Compatible (OTBM format differs)";
    dialog_.setClientInfo(client_info);
    dialog_.setSignatureMismatch(false, "");
    dialog_.setLoadEnabled(true);
  } else {
    client_info.signatures_match = false;
    client_info.status = "Items Version Mismatch";
    dialog_.setClientInfo(client_info);
    dialog_.setSignatureMismatch(
        true,
        std::format("Items version mismatch! Map requires Items {}.{} but client provides {}.{}. Enable 'Force Load' to load anyway.",
                    map_info.items_major_version, map_info.items_minor_version,
                    client_info.items_major_version, client_info.items_minor_version));
    dialog_.setLoadEnabled(false);
  }
}

void StartupController::handleClientSelection(uint32_t index) {
  spdlog::info("Manual client selection: index {}", index);

  auto *selected_version = registry_.getVersion(index);
  if (!selected_version) {
    spdlog::warn("Selected client index {} not found in registry", index);
    return;
  }

  matched_client_index_ = index;
  dialog_.setManualClientOverride(true);
  dialog_.setIgnoreSignatures(false);
  evaluateClientCompatibility(selected_version);
}

void StartupController::handleAutoMatchClient() {
  dialog_.setManualClientOverride(false);
  dialog_.setIgnoreSignatures(false);
  if (!selected_map_path_.empty()) {
    handleClientAutoMatch(selected_map_path_);
  }
}

void StartupController::handleBrowseMap() {
  spdlog::info("Opening file dialog for map selection");
  if (!file_dialog_service_) {
    spdlog::warn("File dialog service not configured");
    return;
  }

  Core::OpenFileDialogOptions opts;
  opts.filters = {{"Map Files", "otbm;map"}};
  file_dialog_service_->showOpenFileDialog(
      opts, file_dialog_owner_.token(),
      [this](const Core::FileDialogResult &res) {
        if (!res.isSelected() ||
            !state_manager_.isInState(AppStateManager::State::Startup)) {
          return;
        }
        const std::filesystem::path &path = res.firstPath();

        // Add to recent files
        config_.addRecentFile(Utils::fromUtf8Path(path));
        refreshRecentMapsCache();

        // Select the map
        handleMapSelection(path, 0);
        recent_locations_.addRecentMap(path, matched_client_index_);
      });
}

void StartupController::handleBrowseSecMap() {
  spdlog::info("Opening folder dialog for .sec map selection");
  if (!file_dialog_service_) {
    spdlog::warn("File dialog service not configured");
    return;
  }

  file_dialog_service_->showOpenFolderDialog(
      {}, file_dialog_owner_.token(),
      [this](const Core::FileDialogResult &res) {
        if (!res.isSelected() ||
            !state_manager_.isInState(AppStateManager::State::Startup)) {
          return;
        }
        const std::filesystem::path &path = res.firstPath();

        // Validate .sec folder (should contain .sec files - case-insensitive)
        bool has_sec_files = false;
        std::error_code ec;
        for (const auto &entry : std::filesystem::directory_iterator(path, ec)) {
          if (Utils::equalsIgnoreCaseAscii(
                  Utils::fromUtf8Path(entry.path().extension()), ".sec")) {
            has_sec_files = true;
            break;
          }
        }

        if (ec) {
          spdlog::error("Failed to read SEC folder: {}", ec.message());

          UI::SelectedMapInfo map_info;
          map_info.name = Utils::fromUtf8Path(path.filename());
          map_info.valid = false;
          map_info.description = std::format("Folder unreadable: {}", ec.message());
          dialog_.setSelectedMapInfo(map_info);
        } else if (has_sec_files) {
          // Add to recent files
          config_.addRecentFile(Utils::fromUtf8Path(path));
          refreshRecentMapsCache();

          // Select and set SEC-specific info
          selectSECMapFolder(path);
          recent_locations_.addRecentMap(path, matched_client_index_);
        } else {
          spdlog::warn("Selected folder does not contain .sec files: {}",
                       Utils::fromUtf8Path(path));

          UI::SelectedMapInfo map_info;
          map_info.name = Utils::fromUtf8Path(path.filename());
          map_info.valid = false;
          map_info.description = "No .sec files found in this folder.";
          dialog_.setSelectedMapInfo(map_info);
        }
      });
}

void StartupController::selectSECMapFolder(const std::filesystem::path &folder) {
  selected_map_path_ = folder;

  UI::SelectedMapInfo map_info;
  map_info.name = std::format("..\\{}\\sec", Utils::fromUtf8Path(folder.filename()));
  map_info.valid = true;
  map_info.is_sec = true;
  map_info.width = 0;
  map_info.height = 0;
  map_info.client_version = 0;
  map_info.description = ".SEC map file folder.";
  map_info.otbm_version = 0;
  map_info.items_major_version = 0;
  map_info.items_minor_version = 0;
  map_info.created = "";
  map_info.spawn_mode = Domain::SpawnStorageMode::Unified;

  dialog_.setSelectedMapInfo(map_info);

  // Attempt client auto-match for SRV clients only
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

void StartupController::handleNewMapConfirmed(const UI::NewMapPanel::State& config) {
  spdlog::info("Creating new map: {} ({}x{})", config.map_name, 
               config.map_width, config.map_height);
  
  // Build NewMapConfig from the dialog state
  AppLogic::NewMapConfig map_config;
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

  // Open save dialog asynchronously to pick file location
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
        if (!res.isSelected() ||
            !state_manager_.isInState(AppStateManager::State::Startup)) {
          return;
        }
        const std::filesystem::path &save_path = res.firstPath();
        if (map_ops_.createAndSaveNewMap(map_config, save_path)) {
          refreshRecentMapsCache();
          handleMapSelection(save_path,
                             static_cast<int>(selected_client_index));
        }
      });
}

void StartupController::handleLoadMap() {
  spdlog::info("Loading map: {} (ignore_signatures={})",
               Utils::fromUtf8Path(selected_map_path_), dialog_.isIgnoreSignatures());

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

void StartupController::handleRemoveRecentMap(const std::filesystem::path &path) {
  auto files = config_.getRecentFiles();
  std::erase_if(files, [&](const std::string &p) {
    return pathsEqual(std::filesystem::path(p), path);
  });
  config_.set("recent_files", files);
  config_.save();
  refreshRecentMapsCache();

  if (!selected_map_path_.empty() && pathsEqual(selected_map_path_, path)) {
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
}

void StartupController::handleClearMissingRecentMaps() {
  auto files = config_.getRecentFiles();
  std::erase_if(files, [](const std::string &p) {
    std::error_code ec;
    return !std::filesystem::exists(std::filesystem::path(p), ec);
  });
  config_.set("recent_files", files);
  config_.save();
  refreshRecentMapsCache();

  if (!selected_map_path_.empty()) {
    std::error_code ec;
    if (!std::filesystem::exists(selected_map_path_, ec)) {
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
    } else {
      int new_idx = -1;
      for (size_t i = 0; i < files.size(); ++i) {
        if (pathsEqual(std::filesystem::path(files[i]), selected_map_path_)) {
          new_idx = static_cast<int>(i);
          break;
        }
      }
      dialog_.setSelectedIndex(new_idx);
    }
  }
}

void StartupController::handleOpenRecentFolder(const std::filesystem::path &path) {
  std::error_code ec;
  const std::filesystem::path dir =
      std::filesystem::is_directory(path, ec) ? path : path.parent_path();
  if (dir.empty() || !std::filesystem::exists(dir, ec)) {
    spdlog::warn("Containing folder does not exist: {}", Utils::fromUtf8Path(dir));
    return;
  }
  if (!system_launcher_) {
    spdlog::warn("System launcher not configured");
    return;
  }
  (void)system_launcher_->openDirectory(dir);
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
  exit_requested_ = true;
}

} // namespace AppLogic
} // namespace MapEditor
