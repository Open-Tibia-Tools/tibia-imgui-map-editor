#include "StartupController.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/ClientSignatureDetector.h"
#include <algorithm>
#include <chrono>
#include <cctype>
#include <iomanip>
#include <nfd.hpp>
#include <spdlog/spdlog.h>
#include <sstream>

namespace MapEditor {
namespace AppLogic {

void StartupController::handleClientSelection(uint32_t index) {
  spdlog::info("Manual client selection: index {}", index);

  auto *selected_version = registry_.getVersion(index);
  if (!selected_version) {
    spdlog::warn("Selected client index {} not found in registry", index);
    return;
  }

  matched_client_index_ = index;

  // Populate ClientInfo from selected version
  UI::ClientInfo client_info;
  client_info.version = selected_version->getVersion();
  client_info.version_string = "Tibia " + std::to_string(selected_version->getVersion() / 100) + "." +
                               std::to_string(selected_version->getVersion() % 100);

  // Format signatures as hex strings
  std::ostringstream dat_ss, spr_ss;
  dat_ss << std::uppercase << std::hex << selected_version->getDatSignature();
  spr_ss << std::uppercase << std::hex << selected_version->getSprSignature();
  client_info.dat_signature = dat_ss.str();
  client_info.spr_signature = spr_ss.str();

  // Populate version comparison fields
  client_info.otbm_version = selected_version->getOtbmVersion();
  client_info.items_major_version = selected_version->getOtbMajor();
  client_info.items_minor_version = selected_version->getOtbVersion();

  // Populate new fields
  client_info.client_name = selected_version->getName();
  client_info.data_directory = selected_version->getDataDirectory();
  client_info.description = selected_version->getDescription();

  // Determine match status with currently selected map (if any)
  const auto &map_info = dialog_.getSelectedMapInfo();
  if (map_info.valid) {
    bool major_match =
        (client_info.items_major_version == map_info.items_major_version);
    bool minor_match =
        (client_info.items_minor_version == map_info.items_minor_version);
    bool items_compatible = major_match && minor_match;

    if (items_compatible) {
      client_info.signatures_match = true;
      client_info.status = "Compatible";
      dialog_.setSignatureMismatch(false, "");
      dialog_.setLoadEnabled(true);
    } else {
      client_info.signatures_match = false;
      client_info.status = "Items Version Mismatch";
      dialog_.setSignatureMismatch(true,
                                   "Items version mismatch with selected map. "
                                   "Toggle 'Ignore signatures' to force load.");
      dialog_.setLoadEnabled(false);
    }
  } else {
    // No map selected yet
    client_info.signatures_match = true;
    client_info.status = "Ready";
    dialog_.setSignatureMismatch(false, "");
    dialog_.setLoadEnabled(false); // Can't load without a map
  }

  dialog_.setClientInfo(client_info);
  dialog_.setClientNotConfigured(selected_version->getClientPath().empty());
  spdlog::info("Client {} selected, status: {}", selected_version->getVersion(), client_info.status);
}

void StartupController::handleBrowseMap() {
  spdlog::info("Opening file dialog for map selection");

  NFD::UniquePath outPath;
  nfdfilteritem_t filterItem[1] = {{"Map Files", "otbm,map"}};
  nfdresult_t result = NFD::OpenDialog(outPath, filterItem, 1);

  if (result == NFD_OKAY) {
    std::filesystem::path path(outPath.get());

    // Add to recent files
    config_.addRecentFile(path.string());

    // Select the map
    handleMapSelection(path, 0);
    recent_locations_.addRecentMap(path, matched_client_index_);
  }
}

void StartupController::handleBrowseSecMap() {
  spdlog::info("Opening folder dialog for .sec map selection");

  NFD::UniquePath outPath;
  nfdresult_t result = NFD::PickFolder(outPath);

  if (result == NFD_OKAY) {
    std::filesystem::path path(outPath.get());

    // Validate .sec folder (should contain .sec files — case-insensitive)
    bool has_sec_files = false;
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(path, ec)) {
      std::string ext = entry.path().extension().string();
      for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (ext == ".sec") {
        has_sec_files = true;
        break;
      }
    }

    if (ec) {
      spdlog::error("Failed to read SEC folder: {}", ec.message());

      UI::SelectedMapInfo map_info;
      map_info.name = path.filename().string();
      map_info.valid = false;
      map_info.description = std::format("Folder unreadable: {}", ec.message());
      dialog_.setSelectedMapInfo(map_info);
    } else if (has_sec_files) {
      // Add to recent files
      config_.addRecentFile(path.string());

      // Select and set SEC-specific info
      selectSECMapFolder(path);
      recent_locations_.addRecentMap(path, matched_client_index_);
    } else {
      spdlog::warn("Selected folder does not contain .sec files: {}",
                   path.string());

      UI::SelectedMapInfo map_info;
      map_info.name = path.filename().string();
      map_info.valid = false;
      map_info.description = "No .sec files found in this folder.";
      dialog_.setSelectedMapInfo(map_info);
    }
  }
}

void StartupController::selectSECMapFolder(const std::filesystem::path &folder) {
  selected_map_path_ = folder;

  UI::SelectedMapInfo map_info;
  map_info.name = std::format("..\\{}\\sec", folder.filename().string());
  map_info.valid = true;
  map_info.width = 0;
  map_info.height = 0;
  map_info.client_version = 0;
  map_info.description = ".SEC map file folder.";
  map_info.otbm_version = 0;
  map_info.items_major_version = 0;
  map_info.items_minor_version = 0;
  map_info.created = "";

  dialog_.setSelectedMapInfo(map_info);

  // Attempt client auto-match for SRV clients only
  handleClientAutoMatch(folder);
}

void StartupController::handleNewMapFlow() {
  spdlog::info("Opening new map modal");
  
  // Just show the modal in StartupDialog - no state transition needed
  dialog_.showNewMapModal();
}

void StartupController::handleNewMapConfirmed(const UI::NewMapPanel::State& config) {
  spdlog::info("Creating new map: {} ({}x{})", config.map_name, 
               config.map_width, config.map_height);
  
  // Build NewMapConfig from the dialog state
  Services::NewMapConfig map_config;
  map_config.map_name = config.map_name;
  map_config.map_width = config.map_width;
  map_config.map_height = config.map_height;
  map_config.otbm_version = config.otbm_version;
  map_config.items_major = config.items_major;
  map_config.items_minor = config.items_minor;
  map_config.description = config.description;

  // Open save dialog to pick file location
  NFD::UniquePath outPath;
  nfdfilteritem_t filters[1] = {{"OTBM Maps", "otbm"}};
  std::string default_name = config.map_name;
  {
    std::string lower = default_name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    if (lower.size() < 5 || lower.compare(lower.size() - 5, 5, ".otbm") != 0)
      default_name += ".otbm";
  }
  nfdresult_t result =
      NFD::SaveDialog(outPath, filters, 1, nullptr, default_name.c_str());

  if (result != NFD_OKAY) {
    return; // User cancelled save dialog
  }

  std::filesystem::path save_path = outPath.get();

  // Create and save the map to disk
  if (map_ops_.createAndSaveNewMap(map_config, save_path)) {
    handleMapSelection(save_path, 0);
  }
}

void StartupController::handleLoadMap() {
  spdlog::info("Loading map: {}", selected_map_path_.string());

  map_ops_.handleOpenRecentMap(selected_map_path_, matched_client_index_);
}

void StartupController::handleClientConfiguration() {
  spdlog::info("Opening client configuration dialog");

  client_config_ctrl_ = std::make_unique<Presentation::ClientConfigurationController>();
  dialog_.getClientConfigDialog().open(*client_config_ctrl_, registry_, config_);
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
