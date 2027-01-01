#include "Presentation/Dialogs/StartupDashboardService.h"
#include "Core/Config.h"
#include "Domain/ClientVersion.h"
#include "Domain/OtbmVersion.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientConfig/ClientReadinessEvaluator.h"
#include "Services/ClientSignatureDetector.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/StoragePaths.h"
#include "UI/Dialogs/Startup/StartupUiHelpers.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <iomanip>
#include <sstream>
#include <system_error>
#include <utility>

namespace MapEditor::Presentation {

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

bool pathsEqual(const std::filesystem::path &a,
                const std::filesystem::path &b) {
  if (a.empty() || b.empty()) {
    return a.empty() && b.empty();
  }
  std::error_code ec;
  if (std::filesystem::equivalent(a, b, ec) && !ec) {
    return true;
  }
  return Utils::pathComparisonKey(a) == Utils::pathComparisonKey(b);
}

std::string normalizeSidecarDisplayName(std::string_view raw) {
  return Utils::normalizeLegacyBytesToUtf8(raw);
}

bool isClientValidForStartup(const Domain::ClientVersion &cv,
                             const std::filesystem::path &data_root) {
  return Services::ClientConfig::ClientReadinessEvaluator::
      validateClientFilesForLoad(cv, data_root);
}

const Domain::ClientVersion *
findBestProtobufClient(const Services::ClientVersionRegistry &registry,
                       const std::filesystem::path &data_root) {
  const Domain::ClientVersion *best_valid = nullptr;
  const Domain::ClientVersion *best_any = nullptr;

  auto isBetter = [](const Domain::ClientVersion *candidate,
                     const Domain::ClientVersion *current) {
    if (!current) {
      return true;
    }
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
    if (isClientValidForStartup(*cv, data_root) &&
        isBetter(cv, best_valid)) {
      best_valid = cv;
    }
  }

  return best_valid ? best_valid : best_any;
}

} // namespace

StartupDashboardService::StartupDashboardService(
    Services::ConfigService &config, Services::ClientVersionRegistry &registry)
    : config_(config), registry_(registry) {}

UI::RecentMapEntry
StartupDashboardService::buildRecentMapEntry(const std::filesystem::path &path,
                                             bool ephemeral) {
  UI::RecentMapEntry entry;
  entry.path = path;
  entry.ephemeral = ephemeral;

  std::error_code ec;
  const auto status = std::filesystem::status(path, ec);
  const bool is_directory = !ec && std::filesystem::is_directory(status);
  const std::string filename_utf8 = Utils::fromUtf8Path(path.filename());
  if (is_directory) {
    entry.filename = Utils::fromUtf8Path(
        std::filesystem::path("..") / path.filename() / "sec");
  } else {
    entry.filename = filename_utf8;
  }
  entry.exists = !ec && std::filesystem::exists(status);

  if (entry.exists) {
    const auto ftime = std::filesystem::last_write_time(path, ec);
    if (!ec) {
      const auto sctp =
          std::chrono::time_point_cast<std::chrono::system_clock::duration>(
              ftime - std::filesystem::file_time_type::clock::now() +
              std::chrono::system_clock::now());
      const auto time = std::chrono::system_clock::to_time_t(sctp);
      const auto local_time = toLocalTime(time);

      std::stringstream ss;
      ss << std::put_time(&local_time, "%Y-%m-%d %H:%M");
      entry.last_modified = ss.str();
    } else {
      entry.last_modified = "Unknown";
    }
  } else {
    entry.last_modified = "File not found";
  }

  return entry;
}

void StartupDashboardService::refreshRecentMapsCache() {
  cached_recent_maps_.clear();
  const auto recent_files = config_.getRecentFiles();
  cached_recent_maps_.reserve(recent_files.size() + 1u);

  for (const auto &file_path : recent_files) {
    cached_recent_maps_.push_back(
        buildRecentMapEntry(Utils::toUtf8Path(file_path), false));
  }

  if (staged_browsed_path_.has_value()) {
    const bool already_persisted = std::any_of(
        cached_recent_maps_.begin(), cached_recent_maps_.end(),
        [&](const UI::RecentMapEntry &e) {
          return pathsEqual(e.path, *staged_browsed_path_);
        });
    if (already_persisted ||
        Utils::isConfirmedMissingPath(*staged_browsed_path_)) {
      staged_browsed_path_.reset();
    } else {
      cached_recent_maps_.insert(
          cached_recent_maps_.begin(),
          buildRecentMapEntry(*staged_browsed_path_, true));
      if (cached_recent_maps_.size() > Config::Data::MAX_RECENT_MAPS) {
        cached_recent_maps_.resize(Config::Data::MAX_RECENT_MAPS);
      }
    }
  }
}

int StartupDashboardService::stageBrowsedMap(
    const std::filesystem::path &path) {
  const auto recent_files = config_.getRecentFiles();
  for (size_t i = 0; i < recent_files.size(); ++i) {
    if (pathsEqual(Utils::toUtf8Path(recent_files[i]), path)) {
      staged_browsed_path_.reset();
      refreshRecentMapsCache();
      return static_cast<int>(i);
    }
  }
  staged_browsed_path_ = path;
  refreshRecentMapsCache();
  return staged_browsed_path_.has_value() ? 0 : -1;
}

bool StartupDashboardService::evictStagedBrowsedMap(
    const std::filesystem::path &path) {
  if (!staged_browsed_path_.has_value() ||
      !pathsEqual(*staged_browsed_path_, path)) {
    return false;
  }
  staged_browsed_path_.reset();
  refreshRecentMapsCache();
  return true;
}

std::vector<UI::ClientRowCache>
StartupDashboardService::buildClientRows() const {
  const auto all_versions = registry_.getAllVersions();
  const uint32_t default_index = registry_.getDefaultVersion();
  const auto data_root = registry_.getStoragePaths().getBundledDataDir();

  std::vector<UI::ClientRowCache> rows;
  rows.reserve(all_versions.size());
  for (const auto *client : all_versions) {
    if (!client) {
      continue;
    }
    rows.push_back(UI::AvailableClientsPanel::buildRowCache(
        *client, default_index, data_root));
  }
  return rows;
}

UI::SelectedMapInfo StartupDashboardService::makeSecMapInfo(
    const std::filesystem::path &folder) {
  UI::SelectedMapInfo info;
  info.name = Utils::fromUtf8Path(
      std::filesystem::path("..") / folder.filename() / "sec");
  info.valid = true;
  info.is_sec = true;
  info.width = 0;
  info.height = 0;
  info.client_version = 0;
  info.description = ".SEC map file folder.";
  info.otbm_version = 0;
  info.items_major_version = 0;
  info.items_minor_version = 0;
  info.created.clear();
  info.spawn_mode = Domain::SpawnStorageMode::Unified;
  return info;
}

SecFolderProbeResult StartupDashboardService::probeSecMapFolder(
    const std::filesystem::path &folder) {
  SecFolderProbeResult result;
  bool has_sec_files = false;
  std::error_code ec;
  for (const auto &entry : std::filesystem::directory_iterator(folder, ec)) {
    if (Utils::equalsIgnoreCaseAscii(
            Utils::fromUtf8Path(entry.path().extension()), ".sec")) {
      has_sec_files = true;
      break;
    }
  }

  if (ec) {
    result.status = SecFolderProbeResult::Status::Unreadable;
    result.error_message = Utils::formatErrorCode(ec);
    result.map_info.name = Utils::fromUtf8Path(folder.filename());
    result.map_info.valid = false;
    result.map_info.description =
        std::format("Folder unreadable: {}", result.error_message);
    return result;
  }

  if (has_sec_files) {
    result.status = SecFolderProbeResult::Status::Valid;
    result.map_info = makeSecMapInfo(folder);
    return result;
  }

  result.status = SecFolderProbeResult::Status::NoSecFiles;
  result.map_info.name = Utils::fromUtf8Path(folder.filename());
  result.map_info.valid = false;
  result.map_info.description = "No .sec files found in this folder.";
  return result;
}

UI::SelectedMapInfo StartupDashboardService::buildSelectedMapInfo(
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
  const auto data_root = registry.getStoragePaths().getBundledDataDir();
  const bool is_proto_map =
      IO::MapFormatDetector::isHeaderProtobufMap(path, otbm_result);
  const Domain::ClientVersion *matched_client = nullptr;
  if (is_proto_map) {
    matched_client = findBestProtobufClient(registry, data_root);
  }
  if (!matched_client) {
    matched_client =
        registry.findBestMatch(client_version_id, ver.client_version_major);
  }
  if (matched_client) {
    map_info.client_version = matched_client->getVersion();
  } else if (client_version_id >= 700) {
    map_info.client_version = client_version_id;
  } else {
    map_info.client_version = 0;
  }

  map_info.house_file = normalizeSidecarDisplayName(
      !otbm_result.house_file.empty() ? otbm_result.house_file
                                      : ver.house_file);
  map_info.spawn_file = normalizeSidecarDisplayName(
      !otbm_result.spawn_file.empty() ? otbm_result.spawn_file
                                      : ver.spawn_file);
  map_info.monster_file = normalizeSidecarDisplayName(
      !otbm_result.monster_file.empty() ? otbm_result.monster_file
                                        : ver.monster_file);
  map_info.npc_file = normalizeSidecarDisplayName(
      !otbm_result.npc_file.empty() ? otbm_result.npc_file : ver.npc_file);
  map_info.zone_file = normalizeSidecarDisplayName(
      !otbm_result.zone_file.empty() ? otbm_result.zone_file : ver.zone_file);
  map_info.is_compressed = otbm_result.is_compressed || ver.is_compressed;
  map_info.otbm_version = ver.otbm_version;
  map_info.items_major_version = ver.client_version_major;
  map_info.items_minor_version = ver.client_version_minor;
  map_info.is_sec = false;

  // Detect spawn layout via MapFormatDetector (respecting stray sidecar rules)
  IO::FormatDetectionInput det_in;
  det_in.otbm_path = path;
  det_in.header = otbm_result;
  if (matched_client) {
    det_in.client_data_source = matched_client->getDataSource();
  }
  const auto zone_codecs = IO::ZoneCodecRegistry::createDefault();
  const auto detected = IO::MapFormatDetector::detect(det_in, zone_codecs);
  map_info.spawn_mode = detected.spawn_mode;
  return map_info;
}

UI::SelectedMapInfo StartupDashboardService::peekSelectedMapInfo(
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
    return probeSecMapFolder(path).map_info;
  }
  return buildSelectedMapInfo(path, IO::OtbmReader::readHeader(path), registry);
}

const Domain::ClientVersion *StartupDashboardService::autoMatchClient(
    const std::filesystem::path &map_path,
    const UI::SelectedMapInfo &map_info) const {
  const Domain::ClientVersion *matched_version = nullptr;
  std::error_code ec;
  const bool is_sec = std::filesystem::is_directory(map_path, ec);
  const auto data_root = registry_.getStoragePaths().getBundledDataDir();

  const bool unambiguous_proto_header =
      map_info.otbm_version >= Domain::toRawOtbmVersion(Domain::OtbmVersion::V5) ||
      map_info.items_major_version >= 4u ||
      (map_info.otbm_version >= Domain::toRawOtbmVersion(Domain::OtbmVersion::V3) &&
       map_info.items_major_version == 0u &&
       map_info.items_minor_version == 0u);
  const bool is_proto_map =
      map_info.valid && !is_sec &&
      (unambiguous_proto_header || !map_info.npc_file.empty() ||
       !map_info.zone_file.empty() ||
       map_info.spawn_mode == Domain::SpawnStorageMode::SplitMonsterNpc);

  if (is_proto_map) {
    matched_version = findBestProtobufClient(registry_, data_root);
  }

  if (!matched_version && map_info.valid && !is_sec &&
      (map_info.items_minor_version > 0 || map_info.items_major_version > 0)) {
    matched_version = registry_.findBestMatch(map_info.items_minor_version,
                                              map_info.items_major_version);
  }

  // Protobuf maps prefer validated Protobuf clients
  if (is_proto_map &&
      (!matched_version ||
       matched_version->getDataSource() != Domain::ItemDataSource::Protobuf ||
       !isClientValidForStartup(*matched_version, data_root))) {
    if (const auto *proto = findBestProtobufClient(registry_, data_root)) {
      matched_version = proto;
    }
  }

  // SEC map: find best validated SRV client
  if (!matched_version && is_sec) {
    for (const auto *cv : registry_.getAllVersions()) {
      if (cv && cv->getDataSource() == Domain::ItemDataSource::SRV &&
          isClientValidForStartup(*cv, data_root)) {
        if (!matched_version || cv->getIndex() < matched_version->getIndex()) {
          matched_version = cv;
        }
      }
    }
  }

  // Fallback: signature detection (skip for SEC - not applicable)
  if (!matched_version && !is_sec) {
    const auto parent_path = map_path.parent_path();
    matched_version = Services::ClientSignatureDetector::detectBestProfile(
        parent_path, registry_.getVersionsMap(), map_info.items_minor_version,
        map_info.items_major_version, true);
  }

  return matched_version;
}

StartupClientCompatibility StartupDashboardService::evaluateCompatibility(
    const Domain::ClientVersion *client, const UI::SelectedMapInfo &map_info,
    const std::filesystem::path &data_root) {
  StartupClientCompatibility result;

  if (!client) {
    result.client_info.version = 0;
    result.client_info.version_string = "Unknown";
    result.client_info.signatures_match = false;
    result.client_info.status = "Not Found";
    result.client_not_configured = true;
    result.signature_mismatch = false;
    result.load_enabled = false;
    result.status_message =
        "No matching client found. Select or configure a client.";
    return result;
  }

  const uint32_t version_num = client->getVersion();
  result.client_info.version = version_num;
  result.client_info.version_string =
      std::format("Tibia {}.{:02}", version_num / 100, version_num % 100);

  std::ostringstream dat_ss;
  std::ostringstream spr_ss;
  dat_ss << std::uppercase << std::hex << client->getDatSignature();
  spr_ss << std::uppercase << std::hex << client->getSprSignature();
  result.client_info.dat_signature = dat_ss.str();
  result.client_info.spr_signature = spr_ss.str();

  result.client_info.otbm_version = client->getOtbmVersion();
  result.client_info.supported_otbm_versions = UI::formatSupportedOtbmVersions(
      client->getMapVersionsSupported(), client->getOtbmVersion());
  result.client_info.otbm_matches = false;
  result.client_info.items_major_version = client->getOtbMajor();
  result.client_info.items_minor_version = client->getOtbVersion();
  result.client_info.config_type =
      UI::AvailableClientsPanel::dataSourceBadge(client->getDataSource());
  result.client_info.client_name = client->getName();
  result.client_info.data_directory = client->getDataDirectory();
  result.client_info.description = client->getDescription();

  const auto resolved_root =
      data_root.empty() ? Services::StoragePaths{}.getBundledDataDir()
                        : data_root;
  const bool configured = isClientValidForStartup(*client, resolved_root);
  result.client_not_configured = !configured;

  if (!map_info.valid) {
    result.client_info.signatures_match = configured;
    result.client_info.status = configured ? "Ready" : "Not Configured";
    result.load_enabled = false;
    return result;
  }

  if (map_info.is_sec) {
    const bool is_srv =
        (client->getDataSource() == Domain::ItemDataSource::SRV);
    result.client_info.otbm_matches = is_srv;
    result.client_info.signatures_match = is_srv;
    result.client_info.status =
        is_srv ? "Compatible (SEC)" : "Requires SRV Client";
    result.signature_mismatch = !is_srv;
    result.mismatch_message = is_srv ? "" : "SEC maps require an SRV client.";
    result.load_enabled = is_srv;
    return result;
  }

  const auto &supported = client->getMapVersionsSupported();
  const bool otbm_match =
      (result.client_info.otbm_version == map_info.otbm_version) ||
      (std::find(supported.begin(), supported.end(), map_info.otbm_version) !=
       supported.end());
  result.client_info.otbm_matches = otbm_match;
  if (otbm_match) {
    result.client_info.otbm_version = map_info.otbm_version;
  }

  const bool protobuf_compat =
      client->getDataSource() == Domain::ItemDataSource::Protobuf &&
      IO::MapFormatDetector::isProtobufCompatibleOtbmHeader(
          map_info.otbm_version, map_info.items_major_version,
          map_info.items_minor_version);
  const bool items_compatible =
      protobuf_compat ||
      ((result.client_info.items_major_version ==
        map_info.items_major_version) &&
       (result.client_info.items_minor_version ==
        map_info.items_minor_version));

  if (items_compatible) {
    result.client_info.signatures_match = true;
    result.client_info.status =
        otbm_match ? "Compatible" : "Compatible (OTBM format differs)";
    result.signature_mismatch = false;
    result.load_enabled = true;
  } else {
    result.client_info.signatures_match = false;
    result.client_info.status = "Items Version Mismatch";
    result.signature_mismatch = true;
    result.mismatch_message = std::format(
        "Items version mismatch! Map requires Items {}.{} but client provides "
        "{}.{}. Enable 'Force Load' to load anyway.",
        map_info.items_major_version, map_info.items_minor_version,
        result.client_info.items_major_version,
        result.client_info.items_minor_version);
    result.load_enabled = false;
  }

  return result;
}

bool StartupDashboardService::removeRecentMap(
    const std::filesystem::path &path,
    const std::filesystem::path &selected_map_path) {
  if (staged_browsed_path_.has_value() &&
      pathsEqual(*staged_browsed_path_, path)) {
    staged_browsed_path_.reset();
  }
  auto files = config_.getRecentFiles();
  const size_t removed = std::erase_if(files, [&](const std::string &p) {
    return pathsEqual(Utils::toUtf8Path(p), path);
  });
  if (removed > 0u) {
    config_.set("general.recent_files", files);
    config_.save();
  }
  refreshRecentMapsCache();

  return !selected_map_path.empty() && pathsEqual(selected_map_path, path);
}

ClearMissingRecentResult StartupDashboardService::clearMissingRecentMaps(
    const std::filesystem::path &selected_map_path) {
  if (staged_browsed_path_.has_value() &&
      Utils::isConfirmedMissingPath(*staged_browsed_path_)) {
    staged_browsed_path_.reset();
  }
  auto files = config_.getRecentFiles();
  const size_t removed = std::erase_if(files, [](const std::string &p) {
    return Utils::isConfirmedMissingPath(Utils::toUtf8Path(p));
  });
  if (removed > 0u) {
    config_.set("general.recent_files", files);
    config_.save();
  }
  refreshRecentMapsCache();

  ClearMissingRecentResult result;
  if (selected_map_path.empty()) {
    return result;
  }

  if (Utils::isConfirmedMissingPath(selected_map_path)) {
    result.selected_was_missing = true;
    return result;
  }

  for (size_t i = 0; i < cached_recent_maps_.size(); ++i) {
    if (pathsEqual(cached_recent_maps_[i].path, selected_map_path)) {
      result.updated_selected_index = static_cast<int>(i);
      break;
    }
  }
  return result;
}

} // namespace MapEditor::Presentation
