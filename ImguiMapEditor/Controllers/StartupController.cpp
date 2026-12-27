#include "StartupController.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientSignatureDetector.h"
#include "Services/StoragePaths.h"
#include "UI/Widgets/MapFormatOptionsWidget.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <iomanip>
#include <spdlog/spdlog.h>
#include <sstream>
#include <system_error>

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

bool isOtbmV5OrV6ProtobufItems(uint32_t otbm_version, uint32_t items_major,
                               uint32_t items_minor) noexcept {
  return otbm_version >= Domain::toRawOtbmVersion(Domain::OtbmVersion::V5) &&
         ((items_major == 0u && items_minor == 0u) ||
          (items_major == 4u && items_minor == 4u));
}

const Domain::ClientVersion *
findBestProtobufClient(const Services::ClientVersionRegistry &registry,
                       const std::filesystem::path &data_root) {
  const Domain::ClientVersion *best_valid = nullptr;
  const Domain::ClientVersion *best_any = nullptr;

  auto isBetter = [](const Domain::ClientVersion *candidate,
                     const Domain::ClientVersion *current) {
    if (!current) return true;
    if (candidate->isDefault() != current->isDefault()) {
      return candidate->isDefault();
    }
    if (candidate->getVersion() != current->getVersion()) {
      return candidate->getVersion() > current->getVersion();
    }
    return candidate->getIndex() < current->getIndex();
  };

  for (const auto *cv : registry.getAllVersions()) {
    if (!cv || cv->getDataSource() != Domain::ItemDataSource::Protobuf) {
      continue;
    }
    if (isBetter(cv, best_any)) {
      best_any = cv;
    }
    if (cv->isConfigured() && cv->validateFiles(data_root) &&
        isBetter(cv, best_valid)) {
      best_valid = cv;
    }
  }

  return best_valid ? best_valid : best_any;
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
  cached_client_rows_.clear();
  const auto all_versions = registry_.getAllVersions();
  const uint32_t default_index = registry_.getDefaultVersion();
  const auto data_root = Services::StoragePaths::getBundledDataDir();

  cached_client_rows_.reserve(all_versions.size());
  for (const auto *client : all_versions) {
    if (!client) {
      continue;
    }
    cached_client_rows_.push_back(UI::AvailableClientsPanel::buildRowCache(
        *client, default_index, data_root));
  }
  dialog_.setCachedClients(cached_client_rows_);
}

void StartupController::refreshRecentMapsCache() {
  cached_recent_maps_.clear();
  const auto recent_files = config_.getRecentFiles();
  cached_recent_maps_.reserve(recent_files.size());

  for (const auto &file_path : recent_files) {
    std::filesystem::path path = Utils::toUtf8Path(file_path);

    UI::RecentMapEntry entry;
    entry.path = path;

    std::error_code ec;
    auto status = std::filesystem::status(path, ec);
    const bool is_directory = !ec && std::filesystem::is_directory(status);
    const std::string filename_utf8 = Utils::fromUtf8Path(path.filename());
    if (is_directory) {
      entry.filename = std::format("..\\{}\\sec", filename_utf8);
    } else {
      entry.filename = filename_utf8;
    }
    entry.exists = !ec && std::filesystem::exists(status);

    if (entry.exists) {
      auto ftime = std::filesystem::last_write_time(path, ec);
      if (!ec) {
        auto sctp =
            std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ftime - std::filesystem::file_time_type::clock::now() +
                std::chrono::system_clock::now());
        auto time = std::chrono::system_clock::to_time_t(sctp);
        const auto localTime = toLocalTime(time);

        std::stringstream ss;
        ss << std::put_time(&localTime, "%Y-%m-%d %H:%M");
        entry.last_modified = ss.str();
      } else {
        entry.last_modified = "Unknown";
      }
    } else {
      entry.last_modified = "File not found";
    }

    cached_recent_maps_.push_back(std::move(entry));
  }
}

void StartupController::refreshCaches() {
  refreshRecentMapsCache();
  refreshAfterClientConfigChange();
}

std::vector<uint32_t> StartupController::getRecentClients() const {
  std::vector<uint32_t> clients;

  auto all_versions = registry_.getAllVersions();
  for (const auto *version : all_versions) {
    if (version && version->isConfigured()) {
      clients.push_back(version->getVersion());
    }
  }

  if (clients.size() > 5) {
    clients.resize(5);
  }

  return clients;
}

UI::SelectedMapInfo StartupController::buildSelectedMapInfo(
    const std::filesystem::path &path, const IO::OtbmResult &otbm_result,
    const Services::ClientVersionRegistry &registry) {
  UI::SelectedMapInfo map_info;
  map_info.name = Utils::fromUtf8Path(path.stem());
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
  const Domain::ClientVersion *matched_client =
      registry.findBestMatch(client_version_id, ver.client_version_major);
  if (!matched_client &&
      isOtbmV5OrV6ProtobufItems(ver.otbm_version, ver.client_version_major,
                                ver.client_version_minor)) {
    matched_client = findBestProtobufClient(
        registry, Services::StoragePaths::getBundledDataDir());
  }
  if (matched_client) {
    map_info.client_version = matched_client->getVersion();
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

  // Populate 3-axis MapFormatProfile summary from MapFormatDetector
  IO::FormatDetectionInput det_in;
  det_in.otbm_path = path;
  det_in.header = otbm_result;
  if (matched_client) {
    det_in.client_data_source = matched_client->getDataSource();
  }
  const auto zone_codecs = IO::ZoneCodecRegistry::createDefault();
  const auto detected = IO::MapFormatDetector::detect(det_in, zone_codecs);
  map_info.server_family = detected.server_family;
  map_info.use_attribute_map = detected.use_attribute_map;
  map_info.spawn_mode = detected.spawn_mode;
  map_info.zone_system_id = detected.zone_system_id;
  map_info.format_summary = UI::MapFormatOptionsWidget::formatConciseSummary(
      detected.toProfile(), /*is_sec=*/false);
  return map_info;
}

UI::SelectedMapInfo StartupController::peekSelectedMapInfo(
    const std::filesystem::path &path,
    const Services::ClientVersionRegistry &registry) {
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    UI::SelectedMapInfo info;
    info.name = Utils::fromUtf8Path(path.filename());
    info.description = "Selected map file is missing on disk.";
    return info;
  }
  if (std::filesystem::is_directory(path, ec)) {
    UI::SelectedMapInfo info;
    info.name = std::format("..\\{}\\sec", Utils::fromUtf8Path(path.filename()));
    info.description = ".SEC map file folder.";
    info.is_sec = true;
    info.valid = true;
    info.server_family = Domain::ServerFamily::Srv;
    info.use_attribute_map = false;
    info.spawn_mode = Domain::SpawnStorageMode::Unified;
    info.format_summary = UI::MapFormatOptionsWidget::formatConciseSummary(
        info.resolveFormatProfile(), /*is_sec=*/true);
    return info;
  }
  return buildSelectedMapInfo(path, IO::OtbmReader::readHeader(path), registry);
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
  spdlog::info("Attempting client auto-match for: {}", Utils::fromUtf8Path(map_path));

  const Domain::ClientVersion *matched_version = nullptr;
  matched_client_index_ = 0;
  std::error_code ec;
  const bool is_sec = std::filesystem::is_directory(map_path, ec);
  const auto &map_info = dialog_.getSelectedMapInfo();
  const auto data_root = Services::StoragePaths::getBundledDataDir();

  const bool is_v5_proto =
      map_info.valid && !is_sec &&
      isOtbmV5OrV6ProtobufItems(map_info.otbm_version,
                                map_info.items_major_version,
                                map_info.items_minor_version);

  if (map_info.valid && !is_sec &&
      (map_info.items_minor_version > 0 || map_info.items_major_version > 0)) {
    matched_version = registry_.findBestMatch(map_info.items_minor_version,
                                              map_info.items_major_version);
  }

  // OTBM V5 maps (items 0.0 or 4.4) prefer validated Protobuf clients
  if (is_v5_proto &&
      (!matched_version ||
       matched_version->getDataSource() != Domain::ItemDataSource::Protobuf ||
       !matched_version->validateFiles(data_root))) {
    if (const auto *proto = findBestProtobufClient(registry_, data_root)) {
      matched_version = proto;
    }
  }

  // SEC map: find best validated SRV client
  if (!matched_version && is_sec) {
    for (const auto *cv : registry_.getAllVersions()) {
      if (cv && cv->getDataSource() == Domain::ItemDataSource::SRV &&
          cv->isConfigured() && cv->validateFiles(data_root)) {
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
