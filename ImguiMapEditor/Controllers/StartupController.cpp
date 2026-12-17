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

namespace {

std::tm toLocalTime(std::time_t value) {
  std::tm localTime{};
#ifdef _WIN32
  localtime_s(&localTime, &value);
#else
  localtime_r(&value, &localTime);
#endif
  return localTime;
}

} // namespace

StartupController::~StartupController() = default;

StartupController::StartupController(
    UI::StartupDialog &dialog, MapOperationHandler &map_ops,
    Services::ConfigService &config, Services::ClientVersionRegistry &registry,
    Services::RecentLocationsService &recent_locations,
    AppStateManager &state_manager)
    : dialog_(dialog), map_ops_(map_ops), config_(config), registry_(registry),
      recent_locations_(recent_locations), state_manager_(state_manager) {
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

  case UI::StartupDialog::Action::Exit:
    requestExit();
    break;

  default:
    break;
  }
}

std::vector<UI::RecentMapEntry> StartupController::getRecentMaps() const {
  std::vector<UI::RecentMapEntry> entries;

  auto recent_files = config_.getRecentFiles();

  for (const auto &file_path : recent_files) {
    std::filesystem::path path(file_path);

    UI::RecentMapEntry entry;
    entry.path = path;

    std::error_code ec;
    auto status = std::filesystem::status(path, ec);
    bool is_directory = std::filesystem::is_directory(status);
    if (is_directory) {
      entry.filename = std::format("..\\{}\\sec", path.filename().string());
    } else {
      entry.filename = path.filename().string();
    }
    entry.exists = std::filesystem::exists(status);

    // Get last modified time
    if (entry.exists) {
      try {
        auto ftime = std::filesystem::last_write_time(path);
        auto sctp =
            std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ftime - std::filesystem::file_time_type::clock::now() +
                std::chrono::system_clock::now());
        auto time = std::chrono::system_clock::to_time_t(sctp);
        const auto localTime = toLocalTime(time);

        std::stringstream ss;
        ss << std::put_time(&localTime, "%Y-%m-%d %H:%M");
        entry.last_modified = ss.str();
      } catch (...) {
        entry.last_modified = "Unknown";
      }
    } else {
      entry.last_modified = "File not found";
    }

    entries.push_back(entry);
  }

  return entries;
}

std::vector<uint32_t> StartupController::getRecentClients() const {
  std::vector<uint32_t> clients;

  // Get configured client versions
  auto all_versions = registry_.getAllVersions();
  for (const auto *version : all_versions) {
    if (!version->getClientPath().empty()) {
      clients.push_back(version->getVersion());
    }
  }

  // Limit to recent/commonly used (first 5)
  if (clients.size() > 5) {
    clients.resize(5);
  }

  return clients;
}

UI::SelectedMapInfo StartupController::buildSelectedMapInfo(
    const std::filesystem::path &path, const IO::OtbmResult &otbm_result,
    const Services::ClientVersionRegistry &registry) {
  UI::SelectedMapInfo map_info;
  map_info.name = path.stem().string();
  if (!otbm_result.success) {
    map_info.valid = false;
    map_info.description = otbm_result.error;
    return map_info;
  }

  const auto &ver = otbm_result.version;
  map_info.valid = true;
  map_info.description = ver.description;
  map_info.width = ver.width;
  map_info.height = ver.height;

  const uint32_t client_version_id = ver.client_version_minor;
  if (auto *client_ver =
          registry.findBestMatch(client_version_id, ver.client_version_major)) {
    map_info.client_version = client_ver->getVersion();
  } else if (client_version_id >= 700) {
    map_info.client_version = client_version_id;
  } else {
    map_info.client_version = 0;
  }

  map_info.house_file = !otbm_result.house_file.empty() ? otbm_result.house_file
                                                        : ver.house_file;
  map_info.spawn_file = !otbm_result.spawn_file.empty() ? otbm_result.spawn_file
                                                        : ver.spawn_file;
  map_info.monster_file = !otbm_result.monster_file.empty()
                              ? otbm_result.monster_file
                              : ver.monster_file;
  map_info.npc_file =
      !otbm_result.npc_file.empty() ? otbm_result.npc_file : ver.npc_file;
  map_info.zone_file =
      !otbm_result.zone_file.empty() ? otbm_result.zone_file : ver.zone_file;
  map_info.is_compressed = otbm_result.is_compressed || ver.is_compressed;
  map_info.otbm_version = ver.otbm_version;
  map_info.items_major_version = ver.client_version_major;
  map_info.items_minor_version = ver.client_version_minor;
  map_info.is_sec = false;
  return map_info;
}

UI::SelectedMapInfo StartupController::peekSelectedMapInfo(
    const std::filesystem::path &path,
    const Services::ClientVersionRegistry &registry) {
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    UI::SelectedMapInfo info;
    info.name = path.filename().string();
    info.description = "Selected map file is missing on disk.";
    return info;
  }
  if (std::filesystem::is_directory(path, ec)) {
    UI::SelectedMapInfo info;
    info.name = std::format("..\\{}\\sec", path.filename().string());
    info.description = ".SEC map file folder.";
    info.is_sec = true;
    info.valid = true;
    return info;
  }
  return buildSelectedMapInfo(path, IO::OtbmReader::readHeader(path), registry);
}

void StartupController::handleMapSelection(const std::filesystem::path &path,
                                           int index) {
  spdlog::info("Map selected: {}", path.string());

  selected_map_path_ = path;
  dialog_.setSelectedIndex(index);
  dialog_.setManualClientOverride(false);
  dialog_.setIgnoreSignatures(false);
  dialog_.setStatusMessage("");

  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    UI::SelectedMapInfo missing_info;
    missing_info.name = path.filename().string();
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
  UI::SelectedMapInfo map_info = peekSelectedMapInfo(path, registry_);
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
    spdlog::info("OTBM header: {}x{}, client ver {}, OTBM v{} (raw {}), OTB {}.{}, gz={}",
                 map_info.width, map_info.height, map_info.client_version,
                 map_info.displayOtbmVersion(), map_info.otbm_version,
                 map_info.items_major_version, map_info.items_minor_version,
                 map_info.is_compressed);
  }

  handleClientAutoMatch(path);
}

void StartupController::handleClientAutoMatch(
    const std::filesystem::path &map_path) {
  spdlog::info("Attempting client auto-match for: {}", map_path.string());

  const Domain::ClientVersion *matched_version = nullptr;
  matched_client_index_ = 0;
  const bool is_sec = std::filesystem::is_directory(map_path);
  const auto &map_info = dialog_.getSelectedMapInfo();

  if (map_info.valid && !is_sec &&
      (map_info.items_minor_version > 0 || map_info.items_major_version > 0)) {
    matched_version = registry_.findBestMatch(map_info.items_minor_version,
                                              map_info.items_major_version);
  }

  // SEC map: find best validated SRV client
  if (!matched_version && is_sec) {
    for (const auto *cv : registry_.getAllVersions()) {
      if (cv->getDataSource() == Domain::ItemDataSource::SRV &&
          !cv->getClientPath().empty() && cv->validateFiles()) {
        if (!matched_version || cv->getIndex() < matched_version->getIndex()) {
          matched_version = cv;
        }
      }
    }
  }

  // Fallback: signature detection (skip for SEC — not applicable)
  if (!matched_version && !is_sec) {
    const auto parent_path = map_path.parent_path();
    matched_version = Services::ClientSignatureDetector::detectBestProfile(
        parent_path, registry_.getVersionsMap(), map_info.items_minor_version,
        map_info.items_major_version, true);
  }

  if (matched_version) {
    matched_client_index_ = matched_version->getIndex();
  }

  evaluateClientCompatibility(matched_version);
}

} // namespace AppLogic
} // namespace MapEditor
