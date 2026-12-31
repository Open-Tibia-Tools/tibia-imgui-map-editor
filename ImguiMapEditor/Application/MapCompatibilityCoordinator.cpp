#include "Application/MapCompatibilityCoordinator.h"
#include "IO/Protobuf/CatalogContentCodec.h"

#include "Application/ClientVersionManager.h"
#include "Application/MapLoadingService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientConfig/ClientReadinessEvaluator.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Utils/PathUtf8.h"
#include <cstddef>
#include <format>
#include <spdlog/spdlog.h>
#include <system_error>
#include <utility>
#include <vector>

namespace MapEditor {
namespace AppLogic {

namespace {

std::string joinCommaSeparated(const std::vector<std::string> &items) {
  std::string out;
  for (size_t i = 0; i < items.size(); ++i) {
    if (i > 0) {
      out += ", ";
    }
    out += items[i];
  }
  return out;
}

std::string normalizeCreatedProfileKey(const std::filesystem::path &path) {
  return Utils::pathComparisonKey(path);
}

} // namespace

MapCompatibilityCoordinator::MapCompatibilityCoordinator(
    const Services::ClientVersionRegistry &versions,
    const MapLoadingService &loading_service)
    : versions_(versions), loading_service_(loading_service) {}

std::string MapCompatibilityCoordinator::formatMissingClientReason(
    const Domain::ClientVersion *cv, uint32_t index,
    const std::filesystem::path &data_root) {
  std::error_code ec;
  if (!cv) {
    return std::format("Client version {} not found.", index);
  }
  if (!cv->isConfigured()) {
    return std::format("No client path configured for version {}.", index);
  }
  if (!cv->getClientPath().empty() &&
      !std::filesystem::exists(cv->getClientPath(), ec)) {
    return "Client path does not exist:\n" +
           Utils::fromUtf8Path(cv->getClientPath());
  }

  std::vector<std::string> missing_files;
  if (!cv->getCustomItemsXmlPath().empty()) {
    const auto xml_path = cv->getResolvedCustomItemsXmlPath();
    ec.clear();
    if (!std::filesystem::is_regular_file(xml_path, ec) || ec) {
      missing_files.push_back(Utils::fromUtf8Path(xml_path.filename()));
    }
  }
  const bool is_proto =
      (cv->getDataSource() == Domain::ItemDataSource::Protobuf);
  if (is_proto) {
    const auto catalog = IO::CatalogContentCodec::findCatalogPath(*cv);
    const auto spr = cv->getSprPath();
    if (catalog.empty() || !std::filesystem::exists(catalog, ec)) {
      missing_files.push_back(catalog.empty()
                                  ? "assets/catalog-content.json"
                                  : Utils::fromUtf8Path(catalog.filename()));
    } else {
      if (!spr.empty() && !std::filesystem::exists(spr, ec)) {
        missing_files.push_back(Utils::fromUtf8Path(spr.filename()));
      }
      IO::CatalogContentDocument doc;
      std::string proto_err;
      std::vector<std::string> warnings;
      if (!IO::CatalogContentCodec::loadFromFile(catalog, doc, proto_err) ||
          !doc.validate(warnings, proto_err)) {
        missing_files.push_back(
            proto_err.empty() ? "catalog-content.json (invalid)" : proto_err);
      } else if (IO::CatalogContentCodec::resolveAppearancesPath(*cv).empty()) {
        missing_files.push_back("appearances-*.dat");
      }
    }
  } else {
    auto missingName = [&ec](const std::filesystem::path &p,
                             const char *fb) -> std::string {
      if (!p.empty() && std::filesystem::exists(p, ec) &&
          !std::filesystem::is_directory(p, ec)) {
        return {};
      }
      return p.empty() ? std::string(fb) : Utils::fromUtf8Path(p.filename());
    };
    if (cv->getResolvedDatPath().empty()) {
      if (auto d = missingName(cv->getDatPath(), "Tibia.dat"); !d.empty()) {
        missing_files.push_back(std::move(d));
      }
    }
    if (cv->getResolvedSprPath().empty()) {
      if (auto s = missingName(cv->getSprPath(), "Tibia.spr"); !s.empty()) {
        missing_files.push_back(std::move(s));
      }
    }
    if (cv->getDataSource() == Domain::ItemDataSource::OTB ||
        cv->getDataSource() == Domain::ItemDataSource::SRV) {
      const char *fb = (cv->getDataSource() == Domain::ItemDataSource::SRV)
                           ? "items.srv"
                           : "items.otb";
      const auto meta = cv->getItemMetadataPath(std::nullopt, data_root);
      if (auto db = missingName(meta, fb); !db.empty()) {
        missing_files.push_back(std::move(db));
      }
    }
  }

  return std::format(
      "{} missing from:\n{}\nPlease add missing {}files or configure the "
      "correct client path.",
      joinCommaSeparated(missing_files),
      Utils::fromUtf8Path(cv->getClientPath()),
      is_proto ? "Protobuf asset " : "");
}

uint32_t MapCompatibilityCoordinator::detectRecentClientIndex(
    const std::filesystem::path &path,
    const std::filesystem::path &data_root) const {
  const auto header = IO::OtbmReader::readHeader(path);
  if (!header.success) {
    return 0;
  }
  const bool is_proto_map =
      IO::MapFormatDetector::isHeaderProtobufMap(path, header) ||
      IO::MapFormatDetector::isProtobufCompatibleOtbmHeader(
          header.version.otbm_version, header.version.client_version_major,
          header.version.client_version_minor);
  const Domain::ClientVersion *matched = nullptr;
  if (!is_proto_map || header.version.client_version_minor != 0 ||
      header.version.client_version_major != 0) {
    matched = versions_.findBestMatch(header.version.client_version_minor,
                                      header.version.client_version_major);
  }
  if (is_proto_map &&
      (!matched ||
       matched->getDataSource() != Domain::ItemDataSource::Protobuf ||
       !Services::ClientConfig::ClientReadinessEvaluator::
           validateClientFilesForLoad(*matched, data_root))) {
    auto isBetter = [](const Domain::ClientVersion *cand,
                       const Domain::ClientVersion *cur) {
      if (!cur) return true;
      if (cand->isDefault() != cur->isDefault()) return cand->isDefault();
      if (cand->getVersion() != cur->getVersion()) {
        return cand->getVersion() > cur->getVersion();
      }
      return cand->getIndex() < cur->getIndex();
    };
    const Domain::ClientVersion *best_proto = nullptr;
    for (const auto *cv : versions_.getAllVersions()) {
      if (cv && cv->getDataSource() == Domain::ItemDataSource::Protobuf &&
          Services::ClientConfig::ClientReadinessEvaluator::
              validateClientFilesForLoad(*cv, data_root) &&
          isBetter(cv, best_proto)) {
        best_proto = cv;
      }
    }
    if (best_proto) {
      matched = best_proto;
    }
  }
  if (!matched) {
    return 0;
  }
  spdlog::info("Auto-detected client index {} for recent map '{}'",
               matched->getIndex(), Utils::fromUtf8Path(path.filename()));
  return matched->getIndex();
}

uint32_t MapCompatibilityCoordinator::findFirstValidSrvClientIndex(
    const std::filesystem::path &data_root) const {
  for (const auto *cv : versions_.getAllVersions()) {
    if (cv && cv->getDataSource() == Domain::ItemDataSource::SRV &&
        Services::ClientConfig::ClientReadinessEvaluator::
            validateClientFilesForLoad(*cv, data_root)) {
      return cv->getIndex();
    }
  }
  return 0;
}

UI::MapCompatibilityResult MapCompatibilityCoordinator::checkCompatibility(
    uint32_t map_items_major, uint32_t map_items_minor,
    uint32_t map_otbm_version,
    const Domain::MapFormatProfile *incoming_profile,
    const Context &ctx) const {
  UI::MapCompatibilityResult result;

  if (!ctx.existing_client_data) {
    result.compatible = false;
    result.error_message = "No client data loaded";
    return result;
  }

  const auto *client_version = versions_.getVersion(ctx.current_client_index);
  if (!client_version) {
    result.compatible = false;
    result.error_message = "Current client version not found";
    return result;
  }

  const uint32_t client_items_major = client_version->getOtbMajor();
  const uint32_t client_items_minor = client_version->getOtbVersion();

  result.map_items_major = map_items_major;
  result.map_items_minor = map_items_minor;
  result.client_items_major = client_items_major;
  result.client_items_minor = client_items_minor;
  result.client_version = ctx.current_client_index;

  // Items major/minor must match, except Protobuf maps (Canary/Crystal: OTBM V3
  // 3.62, V4/V5 4.4, or 0.0) under a Protobuf client where ClientID ==
  // appearances.dat ID regardless of OTB minor.
  const bool major_match = (client_items_major == map_items_major);
  const bool minor_match = (client_items_minor == map_items_minor);
  const bool protobuf_compat =
      client_version->getDataSource() == Domain::ItemDataSource::Protobuf &&
      IO::MapFormatDetector::isProtobufCompatibleOtbmHeader(
          map_otbm_version, map_items_major, map_items_minor, incoming_profile);

  if ((major_match && minor_match) || protobuf_compat) {
    result.compatible = true;
  } else {
    result.compatible = false;
    result.error_message =
        std::format("Items version mismatch: Map requires {}.{} but client "
                    "provides {}.{}",
                    map_items_major, map_items_minor, client_items_major,
                    client_items_minor);
  }

  if (ctx.version_manager &&
      ctx.version_manager->hasWorkspaceMappingIntent() && incoming_profile) {
    const auto &intent = *ctx.version_manager->getWorkspaceMappingIntent();
    result.expected_spawn_mode = intent.spawn_mode;
    result.incoming_spawn_mode = incoming_profile->spawn_mode;
    result.expected_zone_system = intent.zone_system_id;
    result.incoming_zone_system = incoming_profile->zone_system_id;
    if (!incoming_profile->isSecondMapCompatibleWith(intent)) {
      result.compatible = false;
      result.intent_mismatch = true;
      auto spawnLabel = [](Domain::SpawnStorageMode m) {
        return m == Domain::SpawnStorageMode::SplitMonsterNpc
                   ? "Split (-monster/-npc)"
                   : "Unified (-spawn)";
      };
      auto zoneLabel = [](const std::string &z) {
        return z.empty() ? std::string("None") : z;
      };
      if (!result.error_message.empty()) {
        result.error_message += "\n";
      }
      result.error_message +=
          std::format("Workspace mapping intent mismatch: active workspace "
                      "uses spawn={}, zones={}; incoming map uses spawn={}, "
                      "zones={}. Close all maps and switch client to change "
                      "intent.",
                      spawnLabel(intent.spawn_mode),
                      zoneLabel(intent.zone_system_id),
                      spawnLabel(incoming_profile->spawn_mode),
                      zoneLabel(incoming_profile->zone_system_id));
    }
  }

  return result;
}

bool MapCompatibilityCoordinator::probeSecondMap(
    const std::filesystem::path &path, const Context &ctx,
    std::string *out_error) {
  const std::string path_utf8 = Utils::fromUtf8Path(path);
  spdlog::info("Opening second map: {}", path_utf8);

  auto header_result = IO::OtbmReader::readHeader(path);
  if (!header_result.success) {
    const std::string err =
        header_result.error.empty()
            ? ("Failed to read map header: " + path_utf8)
            : header_result.error;
    if (out_error) {
      *out_error = err;
    }
    spdlog::error("Failed to read map: {}", err);
    return false;
  }

  const auto &ver = header_result.version;
  const uint32_t map_items_major = ver.client_version_major;
  const uint32_t map_items_minor = ver.client_version_minor;

  spdlog::info("Map requires Items {}.{}", map_items_major, map_items_minor);

  // Probe header + sidecars using 3-tier MapFormatDetector with active client
  // context
  IO::FormatDetectionInput det_in;
  det_in.otbm_path = path;
  det_in.header = header_result;
  if (ctx.existing_client_data) {
    det_in.client_data_source = ctx.existing_client_data->getDataSource();
    det_in.detected_fluid_mapping =
        ctx.existing_client_data->getDetectedFluidMapping();
  } else if (const auto *cv = versions_.getVersion(ctx.current_client_index)) {
    det_in.client_data_source = cv->getDataSource();
  }
  const auto detected =
      IO::MapFormatDetector::detect(det_in, loading_service_.zoneCodecs());
  Domain::MapFormatProfile incoming_profile = detected.toProfile();
  const auto pending_profile = findPendingCreatedProfile(
      path, /*consume=*/false, ctx.deferred_load_pending);
  if (pending_profile.has_value()) {
    incoming_profile = *pending_profile;
  }

  auto compat = checkCompatibility(map_items_major, map_items_minor,
                                   ver.otbm_version, &incoming_profile, ctx);

  if (compat.compatible) {
    spdlog::info("Map is compatible, loading directly");
    return true;
  }

  if (compat.intent_mismatch) {
    clearPendingCreatedProfile(path);
  } else if (pending_profile.has_value()) {
    trackCompatPopupProfile(path);
  }
  spdlog::warn("Map is incompatible: {}", compat.error_message);
  compat.map_name = Utils::fromUtf8Path(path.stem());
  spdlog::info("Showing compatibility popup...");
  compatibility_popup_.show(compat, path);
  spdlog::info("Compatibility popup show() returned, popup is_open: {}",
               compatibility_popup_.isOpen());
  return false;
}

void MapCompatibilityCoordinator::applyPendingCreatedProfile(
    const std::filesystem::path &path, Domain::ChunkedMap &map,
    bool deferred_load_pending) {
  const auto created_profile =
      findPendingCreatedProfile(path, /*consume=*/true, deferred_load_pending);
  if (!created_profile.has_value()) {
    return;
  }
  map.setFormatProfile(*created_profile);
  if (created_profile->hasZones()) {
    const auto *cur_store = map.getZoneStore();
    if (!cur_store ||
        cur_store->systemId() != created_profile->zone_system_id) {
      map.setZoneStore(loading_service_.zoneCodecs().createEmptyStore(
          created_profile->zone_system_id));
    }
  } else {
    map.setZoneStore(nullptr);
  }
}

bool MapCompatibilityCoordinator::validateLoadedSecondMap(
    const std::filesystem::path &path, Domain::ChunkedMap &map,
    const Context &ctx) {
  if (!ctx.existing_client_data || !ctx.version_manager ||
      !ctx.version_manager->hasWorkspaceMappingIntent()) {
    return true;
  }

  const auto &intent = *ctx.version_manager->getWorkspaceMappingIntent();
  Domain::MapFormatProfile loaded_profile = map.getFormatProfile();
  if (!loaded_profile.isSecondMapCompatibleWith(intent)) {
    const auto &ver = map.getVersion();
    auto compat =
        checkCompatibility(ver.items_major_version, ver.items_minor_version,
                           ver.otbm_version, &loaded_profile, ctx);
    compat.map_name = Utils::fromUtf8Path(path.stem());
    spdlog::warn("Loaded second map rejected by workspace intent: {}",
                 compat.error_message);
    compatibility_popup_.show(compat, path);
    return false;
  }
  if (!loaded_profile.hasZones() && intent.hasZones()) {
    map.setZoneStore(
        loading_service_.zoneCodecs().createEmptyStore(intent.zone_system_id));
    loaded_profile.zone_system_id = intent.zone_system_id;
    map.setFormatProfile(loaded_profile);
  }
  return true;
}

void MapCompatibilityCoordinator::recordPendingCreatedProfile(
    const std::filesystem::path &path, const Domain::MapFormatProfile &profile,
    bool deferred_load_pending) {
  pruneCancelledCompatProfile(deferred_load_pending);
  std::error_code ec_time, ec_size;
  const auto mtime = std::filesystem::last_write_time(path, ec_time);
  const auto size = std::filesystem::file_size(path, ec_size);
  if (ec_time || ec_size) {
    return;
  }
  const std::string key = normalizeCreatedProfileKey(path);
  pending_created_profiles_[key] = PendingCreatedProfile{profile, mtime, size};
  if (compat_popup_profile_key_ == key) {
    compat_popup_profile_key_.clear();
  }
}

std::optional<Domain::MapFormatProfile>
MapCompatibilityCoordinator::findPendingCreatedProfile(
    const std::filesystem::path &path, bool consume,
    bool deferred_load_pending) {
  pruneCancelledCompatProfile(deferred_load_pending);
  if (pending_created_profiles_.empty()) {
    return std::nullopt;
  }
  const std::string key = normalizeCreatedProfileKey(path);
  auto it = pending_created_profiles_.find(key);
  if (it == pending_created_profiles_.end()) {
    return std::nullopt;
  }
  std::error_code ec_time, ec_size;
  const auto mtime = std::filesystem::last_write_time(path, ec_time);
  const auto size = std::filesystem::file_size(path, ec_size);
  if (ec_time || ec_size || mtime != it->second.last_write_time ||
      size != it->second.file_size) {
    pending_created_profiles_.erase(it);
    if (compat_popup_profile_key_ == key) {
      compat_popup_profile_key_.clear();
    }
    return std::nullopt;
  }
  const Domain::MapFormatProfile profile = it->second.profile;
  if (consume) {
    pending_created_profiles_.erase(it);
    if (compat_popup_profile_key_ == key) {
      compat_popup_profile_key_.clear();
    }
  }
  return profile;
}

void MapCompatibilityCoordinator::clearPendingCreatedProfile(
    const std::filesystem::path &path) {
  const std::string key = normalizeCreatedProfileKey(path);
  pending_created_profiles_.erase(key);
  if (compat_popup_profile_key_ == key) {
    compat_popup_profile_key_.clear();
  }
}

void MapCompatibilityCoordinator::trackCompatPopupProfile(
    const std::filesystem::path &path) {
  compat_popup_profile_key_ = normalizeCreatedProfileKey(path);
}

void MapCompatibilityCoordinator::pruneCancelledCompatProfile(
    bool deferred_load_pending) {
  if (!compat_popup_profile_key_.empty() && !compatibility_popup_.isOpen() &&
      !deferred_load_pending) {
    pending_created_profiles_.erase(compat_popup_profile_key_);
    compat_popup_profile_key_.clear();
  }
}

} // namespace AppLogic
} // namespace MapEditor
