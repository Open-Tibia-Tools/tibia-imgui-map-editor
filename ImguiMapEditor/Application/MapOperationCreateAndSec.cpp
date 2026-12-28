#include "MapOperationHandler.h"

#include "Application/ClientVersionManager.h"
#include "Domain/FormatRules.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/StoragePaths.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Utils/PathUtf8.h"
#include "Utils/ScopedFlag.h"
#include <format>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace AppLogic {

void MapOperationHandler::handleNewMapDirect(
    const NewMapConfig &config) {
  NewMapConfig effective_config = config;
  if (version_manager_ && version_manager_->hasWorkspaceMappingIntent()) {
    const auto &intent = *version_manager_->getWorkspaceMappingIntent();
    if (effective_config.format_profile.has_value()) {
      // Enforce only workspace-locked spawn/zone axes; preserve per-map
      // compression, OTBM version, and fluid dialect.
      effective_config.format_profile->spawn_mode = intent.spawn_mode;
      effective_config.format_profile->spawn_codec_id = intent.spawn_codec_id;
      effective_config.format_profile->zone_system_id = intent.zone_system_id;
    } else {
      effective_config.format_profile = intent;
    }
  }

  spdlog::info("Creating new map directly: {} ({}x{})",
               effective_config.map_name, effective_config.map_width,
               effective_config.map_height);

  pending_map_path_ = effective_config.map_name;

  Utils::ScopedFlag loading(is_loading_);

  MapLoadingResult result;
  if (existing_client_data_ && existing_sprite_manager_) {
    result = loading_service_->createNewMapWithExistingClientData(
        effective_config, existing_client_data_, existing_sprite_manager_);
  } else {
    result =
        loading_service_->createNewMap(effective_config, current_client_index_);
  }

  if (result.success) {
    transferNewResources(std::move(result));
  } else {
    std::string msg = "Failed to create new map";
    if (!result.error.empty())
      msg += ": " + result.error;
    notify(NotificationType::Error, msg);
  }
}

bool MapOperationHandler::createAndSaveNewMap(
    const NewMapConfig &config,
    const std::filesystem::path &save_path) {
  const std::string save_path_utf8 = Utils::fromUtf8Path(save_path);
  spdlog::info("Creating and saving new map: {} to {}", config.map_name,
               save_path_utf8);

  const Domain::ClientVersion *selected_client =
      config.client_index != 0u
          ? versions_.getVersion(config.client_index)
          : (current_client_index_ != 0u
                 ? versions_.getVersion(current_client_index_)
                 : nullptr);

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
      existing_client_data_ &&
      existing_client_data_->getDetectedFluidMapping().has_value()) {
    profile.fluid_mapping = *existing_client_data_->getDetectedFluidMapping();
  }

  const Domain::EffectiveFormatRules rules =
      Domain::resolveFormatRules(profile, selected_client);
  const uint32_t eff_items_major =
      (config.items_major != 0u || config.items_minor != 0u)
          ? config.items_major
          : rules.default_items_major;
  const uint32_t eff_items_minor =
      (config.items_major != 0u || config.items_minor != 0u)
          ? config.items_minor
          : rules.default_items_minor;
  const uint32_t eff_client_ver =
      selected_client ? selected_client->getVersion() : 0u;

  // Create an empty map with full 3-axis MapFormatProfile and resolved items version
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(config.map_width, config.map_height, eff_client_ver,
                 Domain::toRawOtbmVersion(profile.otbm_version),
                 eff_items_major, eff_items_minor, config.description);
  map->setName(config.map_name);
  map->setFilename(save_path_utf8);
  map->setFormatProfile(profile);
  if (profile.hasZones()) {
    map->setZoneStore(
        loading_service_->zoneCodecs().createEmptyStore(profile.zone_system_id));
  } else {
    map->setZoneStore(nullptr);
  }

  // Emit explicit EXT_* headers and valid empty XML sidecars on new
  // maps so servers never fall back to broken CWD relative paths.
  Services::MapSavingService saving_service(
      nullptr, &loading_service_->zoneCodecs());
  saving_service.setSaveHouses(true);
  saving_service.setSaveSpawns(true);

  auto save_result = saving_service.save(
      save_path, *map,
      [](int percent, const std::string &) {
        if (percent == 100 || percent % 10 == 0)
          spdlog::debug("Save progress: {}%", percent);
      },
      selected_client, /*derive_fresh_sidecar_names=*/true,
      /*emit_empty_sidecars=*/true);

  if (save_result.success) {
    recordPendingCreatedProfile(save_path, profile);
    spdlog::info("New map saved to: {}", save_path_utf8);
    config_.addRecentFile(save_path_utf8);
    recent_locations_.addRecentMap(save_path, 0);
    notify(NotificationType::Success,
           "Map created: " + Utils::fromUtf8Path(save_path.filename()));
    return true;
  } else {
    spdlog::error("Failed to save new map: {}", save_result.error);
    notify(NotificationType::Error,
           "Failed to save map: " + save_result.error);
    return false;
  }
}

void MapOperationHandler::handleOpenSecMapDirect(
    const std::filesystem::path &sec_folder, uint32_t index) {
  const std::string sec_folder_utf8 = Utils::fromUtf8Path(sec_folder);
  spdlog::info("Opening SEC map directly: {} index {}", sec_folder_utf8,
               index);

  pending_map_path_ = sec_folder;

  Utils::ScopedFlag loading(is_loading_);

  MapLoadingResult result;
  if (existing_client_data_ && existing_sprite_manager_
      && existing_client_data_->hasServerIdSupport()) {
    // Reuse existing SRV-compatible client data — no reload needed
    spdlog::info("[MapOperationHandler] Loading SEC map with existing client data");
    result = loading_service_->loadSecMapWithExistingClientData(
        sec_folder, existing_client_data_, existing_sprite_manager_);
  } else {
    current_client_index_ = index;
    // SEC maps require SRV client data — validate and auto-match if needed
    const auto data_root = Services::StoragePaths::getBundledDataDir();
    const auto* cv = versions_.getVersion(current_client_index_);
    if (current_client_index_ == 0 || !cv
        || cv->getDataSource() != Domain::ItemDataSource::SRV
        || !cv->validateFiles(data_root)) {
      current_client_index_ = 0;
      for (const auto* cv2 : versions_.getAllVersions()) {
        if (cv2->getDataSource() == Domain::ItemDataSource::SRV
            && cv2->validateFiles(data_root)) {
          current_client_index_ = cv2->getIndex();
          break;
        }
      }
    }
    result = loading_service_->loadSecMap(sec_folder, current_client_index_);
  }

  if (result.success) {
    config_.addRecentFile(sec_folder_utf8);
    recent_locations_.addRecentMap(sec_folder, current_client_index_);
    transferNewResources(std::move(result));
  } else {
    notify(NotificationType::Error, "Failed to load SEC map: " + result.error);
  }
}

void MapOperationHandler::handleOpenSecMapFromMenu(
    const std::filesystem::path &folder) {
  // SEC maps require SRV client data — always auto-match regardless of current state
  const auto data_root = Services::StoragePaths::getBundledDataDir();
  uint32_t index = 0;
  for (const auto* cv : versions_.getAllVersions()) {
    if (cv->getDataSource() != Domain::ItemDataSource::SRV)
      continue;
    if (cv->validateFiles(data_root)) {
      index = cv->getIndex();
      break;
    }
  }
  if (index > 0) {
    handleOpenSecMapDirect(folder, index);
  } else {
    notify(NotificationType::Error,
           "No SRV client version found for SEC map");
  }
}

void MapOperationHandler::loadMapFromPath(const std::filesystem::path &path,
                                          uint32_t index,
                                          bool ignore_signatures) {
  MapLoadingResult result;
  const size_t missing_creatures_before =
      existing_client_data_
          ? existing_client_data_->getMissingCreatureTypes().size()
          : 0u;

  if (index > 0) {
    current_client_index_ = index;
  }

  if (existing_client_data_ && existing_sprite_manager_) {
    // Use existing client data - items will get correct ItemType pointers
    spdlog::info("[MapOperationHandler] Loading map with existing client data");
    result = loading_service_->loadMapWithExistingClientData(
        path, existing_client_data_, existing_sprite_manager_);
  } else {
    // First map load - create new client data
    spdlog::info("[MapOperationHandler] Loading map with new client data");
    result = loading_service_->loadMap(path, current_client_index_, path,
                                       ignore_signatures);
  }

  if (result.success) {
    if (result.map) {
      if (const auto created_profile =
              findPendingCreatedProfile(path, /*consume=*/true);
          created_profile.has_value()) {
        result.map->setFormatProfile(*created_profile);
        if (created_profile->hasZones()) {
          const auto *cur_store = result.map->getZoneStore();
          if (!cur_store ||
              cur_store->systemId() != created_profile->zone_system_id) {
            result.map->setZoneStore(
                loading_service_->zoneCodecs().createEmptyStore(
                    created_profile->zone_system_id));
          }
        } else {
          result.map->setZoneStore(nullptr);
        }
      }
    }
    if (existing_client_data_ && version_manager_ &&
        version_manager_->hasWorkspaceMappingIntent() && result.map) {
      const auto &intent = *version_manager_->getWorkspaceMappingIntent();
      Domain::MapFormatProfile loaded_profile = result.map->getFormatProfile();
      if (!loaded_profile.isSecondMapCompatibleWith(intent)) {
        const auto &ver = result.map->getVersion();
        auto compat = checkMapCompatibility(ver.items_major_version,
                                            ver.items_minor_version,
                                            ver.otbm_version, &loaded_profile);
        compat.map_name = Utils::fromUtf8Path(path.stem());
        spdlog::warn("Loaded second map rejected by workspace intent: {}",
                     compat.error_message);
        compatibility_popup_.show(compat, path);
        return;
      }
      if (!loaded_profile.hasZones() && intent.hasZones()) {
        result.map->setZoneStore(
            loading_service_->zoneCodecs().createEmptyStore(intent.zone_system_id));
        loaded_profile.zone_system_id = intent.zone_system_id;
        result.map->setFormatProfile(loaded_profile);
      }
    }
    if (!result.warnings.empty()) {
      for (const auto &w : result.warnings) {
        spdlog::warn("Map load warning: {}", w);
      }
      notify(NotificationType::Warning,
             "Map loaded with " + std::to_string(result.warnings.size()) +
                 " warning(s). Check log for details.");
    }
    const Services::ClientDataService *loaded_client_data =
        result.client_data ? result.client_data.get() : existing_client_data_;
    const size_t baseline_missing =
        result.client_data ? 0u : missing_creatures_before;
    if (loaded_client_data && loaded_client_data->hasMissingCreatureTypes()) {
      const size_t missing_after =
          loaded_client_data->getMissingCreatureTypes().size();
      if (missing_after > baseline_missing) {
        const size_t added_missing = missing_after - baseline_missing;
        spdlog::warn("Map referenced {} unknown creature/NPC definition(s); "
                     "using default citizen outfit (128)",
                     added_missing);
        notify(NotificationType::Warning,
               std::format("{} unknown creature/NPC definition(s) defaulted "
                           "to citizen outfit (128). Use File -> Import -> "
                           "Import Monsters/NPCs... to load definitions.",
                           added_missing));
      }
    }
    config_.addRecentFile(Utils::fromUtf8Path(path));
    recent_locations_.addRecentMap(path, current_client_index_);
    transferNewResources(std::move(result));
  }
}

void MapOperationHandler::transferNewResources(
    MapLoadingResult result) {
  // Transfer resources from result to callback
  // When loading with existing client data, client_data and sprite_manager
  // are already null in the result - no branching needed
  if (on_map_loaded_) {
    on_map_loaded_(std::move(result.map), std::move(result.client_data),
                   std::move(result.sprite_manager), result.camera_center);
  }
}

void MapOperationHandler::notify(NotificationType type,
                                 const std::string &message) {
  if (on_notification_) {
    on_notification_(type, message);
  } else {
    // Fallback for tests or if callback not set: log to spdlog
    switch (type) {
    case NotificationType::Success:
      spdlog::info("Notify: {}", message);
      break;
    case NotificationType::Error:
      spdlog::error("Notify: {}", message);
      break;
    case NotificationType::Warning:
      spdlog::warn("Notify: {}", message);
      break;
    case NotificationType::Info:
      spdlog::info("Notify: {}", message);
      break;
    }
  }
}

void MapOperationHandler::handleSecondMapOpen(
    const std::filesystem::path &path) {
  const std::string path_utf8 = Utils::fromUtf8Path(path);
  spdlog::info("Opening second map: {}", path_utf8);

  // Read OTBM header to get map version info
  auto header_result = IO::OtbmReader::readHeader(path);
  if (!header_result.success) {
    notify(NotificationType::Error,
           "Failed to read map: " + header_result.error);
    return;
  }

  const auto &ver = header_result.version;
  uint32_t map_items_major = ver.client_version_major;
  uint32_t map_items_minor = ver.client_version_minor;

  spdlog::info("Map requires Items {}.{}", map_items_major, map_items_minor);

  // Probe header + sidecars using 3-tier MapFormatDetector with active client context
  IO::FormatDetectionInput det_in;
  det_in.otbm_path = path;
  det_in.header = header_result;
  if (existing_client_data_) {
    det_in.client_data_source = existing_client_data_->getDataSource();
    det_in.detected_fluid_mapping =
        existing_client_data_->getDetectedFluidMapping();
  } else if (const auto *cv = versions_.getVersion(current_client_index_)) {
    det_in.client_data_source = cv->getDataSource();
  }
  const auto detected =
      IO::MapFormatDetector::detect(det_in, loading_service_->zoneCodecs());
  Domain::MapFormatProfile incoming_profile = detected.toProfile();
  const auto pending_profile =
      findPendingCreatedProfile(path, /*consume=*/false);
  if (pending_profile.has_value()) {
    incoming_profile = *pending_profile;
  }

  // Check compatibility with current client and workspace mapping intent
  auto compat = checkMapCompatibility(map_items_major, map_items_minor,
                                      ver.otbm_version, &incoming_profile);

  if (compat.compatible) {
    // Compatible -> load directly using current version
    spdlog::info("Map is compatible, loading directly");
    config_.addRecentFile(path_utf8);
    Utils::ScopedFlag loading(is_loading_);
    loadMapFromPath(path, current_client_index_);
  } else {
    // Incompatible -> show compatibility popup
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
  }
}

UI::MapCompatibilityResult
MapOperationHandler::checkMapCompatibility(
    uint32_t map_items_major, uint32_t map_items_minor,
    uint32_t map_otbm_version,
    const Domain::MapFormatProfile *incoming_profile) {
  UI::MapCompatibilityResult result;

  if (!existing_client_data_) {
    result.compatible = false;
    result.error_message = "No client data loaded";
    return result;
  }

  // Get current client version info
  auto *client_version = versions_.getVersion(current_client_index_);
  if (!client_version) {
    result.compatible = false;
    result.error_message = "Current client version not found";
    return result;
  }

  uint32_t client_items_major = client_version->getOtbMajor();
  uint32_t client_items_minor = client_version->getOtbVersion();

  result.map_items_major = map_items_major;
  result.map_items_minor = map_items_minor;
  result.client_items_major = client_items_major;
  result.client_items_minor = client_items_minor;
  result.client_version = current_client_index_;

  // Check compatibility - items major and minor must match, except Protobuf
  // maps (Canary/Crystal: OTBM V3 3.62, V4/V5 4.4, or 0.0) under a Protobuf
  // client where ClientID == appearances.dat ID regardless of OTB minor.
  const bool major_match = (client_items_major == map_items_major);
  const bool minor_match = (client_items_minor == map_items_minor);
  const bool is_otbm_v5 =
      (map_otbm_version >= Domain::toRawOtbmVersion(Domain::OtbmVersion::V5));
  const bool incoming_is_proto_family =
      incoming_profile &&
      Domain::isProtobufServerFamily(incoming_profile->server_family);
  const bool protobuf_compat =
      client_version->getDataSource() == Domain::ItemDataSource::Protobuf &&
      (incoming_is_proto_family ||
       (is_otbm_v5 && ((map_items_major == 0 && map_items_minor == 0) ||
                       (map_items_major == 4 && map_items_minor == 4))));

  if ((major_match && minor_match) || protobuf_compat) {
    result.compatible = true;
  } else {
    result.compatible = false;
    result.error_message = "Items version mismatch: Map requires " +
                           std::to_string(map_items_major) + "." +
                           std::to_string(map_items_minor) +
                           " but client provides " +
                           std::to_string(client_items_major) + "." +
                           std::to_string(client_items_minor);
  }

  if (version_manager_ && version_manager_->hasWorkspaceMappingIntent() &&
      incoming_profile) {
    const auto &intent = *version_manager_->getWorkspaceMappingIntent();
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
          "Workspace mapping intent mismatch: active workspace uses spawn=" +
          std::string(spawnLabel(intent.spawn_mode)) +
          ", zones=" + zoneLabel(intent.zone_system_id) +
          "; incoming map uses spawn=" +
          std::string(spawnLabel(incoming_profile->spawn_mode)) +
          ", zones=" + zoneLabel(incoming_profile->zone_system_id) +
          ". Close all maps and switch client to change intent.";
    }
  }

  return result;
}

void MapOperationHandler::requestDeferredMapLoad(
    const std::filesystem::path &path, uint32_t index,
    bool ignore_signatures) {
  spdlog::info("Deferring map load to next frame: {}", Utils::fromUtf8Path(path));
  deferred_load_pending_ = true;
  deferred_load_path_ = path;
  deferred_load_index_ = index;
  deferred_load_ignore_signatures_ = ignore_signatures;
  compat_popup_profile_key_.clear();
}

void MapOperationHandler::processPendingMapLoad() {
  if (!deferred_load_pending_) {
    return;
  }

  spdlog::info("Processing deferred map load: {}",
               Utils::fromUtf8Path(deferred_load_path_));
  deferred_load_pending_ = false;

  // Now safe to load - we're outside the render frame (Force Load bypasses
  // re-entering handleSecondMapOpen compatibility check)
  handleOpenRecentMap(deferred_load_path_, deferred_load_index_,
                      deferred_load_ignore_signatures_, true);
}

} // namespace AppLogic
} // namespace MapEditor
