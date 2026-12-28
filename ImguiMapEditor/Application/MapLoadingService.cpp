#include "MapLoadingService.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/FormatRules.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SecReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace AppLogic {

namespace {

void appendUniqueWarnings(std::vector<std::string> &dest,
                          const std::vector<std::string> &src) {
  for (const auto &w : src) {
    if (!w.empty() && std::find(dest.begin(), dest.end(), w) == dest.end()) {
      dest.push_back(w);
    }
  }
}

[[nodiscard]] IO::OtbmResult
buildDetectionHeaderFromRead(const IO::OtbmReadResult &read_res) {
  IO::OtbmResult hdr;
  hdr.success = read_res.success;
  hdr.version = read_res.version;
  hdr.is_compressed = read_res.is_compressed || read_res.version.is_compressed;
  hdr.spawn_file = read_res.spawn_file;
  hdr.monster_file = read_res.monster_file;
  hdr.npc_file = read_res.npc_file;
  hdr.house_file = read_res.house_file;
  hdr.zone_file = read_res.zone_file;
  hdr.saw_canary_tile_zones = read_res.saw_canary_tile_zones;
  hdr.saw_tfs_tile_zones = read_res.saw_tfs_tile_zones;
  hdr.seen_custom_zone_systems = read_res.seen_custom_zone_systems;
  return hdr;
}

[[nodiscard]] Domain::EffectiveFormatRules
resolvePreReadOtbmRules(const std::filesystem::path &path,
                        const IO::OtbmResult &header,
                        const Services::ClientDataService *client_data,
                        const Domain::ClientVersion *client_version,
                        const IO::ZoneCodecRegistry &zone_codecs) {
  IO::FormatDetectionInput det_in;
  det_in.otbm_path = path;
  det_in.header = header;
  if (client_data) {
    det_in.client_data_source = client_data->getDataSource();
    det_in.detected_fluid_mapping = client_data->getDetectedFluidMapping();
  } else if (client_version) {
    det_in.client_data_source = client_version->getDataSource();
  }
  const auto detected = IO::MapFormatDetector::detect(det_in, zone_codecs);
  return Domain::resolveFormatRules(detected.toProfile(), client_version,
                                    header.version.client_version_major,
                                    header.version.client_version_minor);
}

[[nodiscard]] Domain::MapFormatProfile
detectPostReadFormatProfile(const std::filesystem::path &path,
                            const IO::OtbmReadResult &otbm_result,
                            const Services::ClientDataService *client_data,
                            const Domain::ClientVersion *client_version,
                            const IO::ZoneCodecRegistry &zone_codecs,
                            std::vector<std::string> &warnings) {
  IO::FormatDetectionInput det_in;
  det_in.otbm_path = path;
  det_in.header = buildDetectionHeaderFromRead(otbm_result);
  if (client_data) {
    det_in.client_data_source = client_data->getDataSource();
    det_in.detected_fluid_mapping = client_data->getDetectedFluidMapping();
  } else if (client_version) {
    det_in.client_data_source = client_version->getDataSource();
  }
  const auto detected = IO::MapFormatDetector::detect(det_in, zone_codecs);
  appendUniqueWarnings(warnings, detected.warnings);
  return detected.toProfile();
}

void applySecFormatProfile(Domain::ChunkedMap &map,
                           const Services::ClientDataService *client_data) {
  Domain::MapFormatProfile profile;
  profile.server_family = Domain::ServerFamily::Srv;
  profile.source = Domain::FormatDetectionSource::DetectedFromFile;
  profile.container_format = Domain::MapContainerFormat::Sec;
  profile.otbm_version = Domain::OtbmVersion::V1;
  profile.compress_gzip = false;
  profile.spawn_mode = Domain::SpawnStorageMode::Unified;
  profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kTfsUnified);
  profile.zone_system_id.clear();
  profile.fluid_mapping =
      (client_data && client_data->getDetectedFluidMapping().has_value())
          ? *client_data->getDetectedFluidMapping()
          : Domain::FluidMapping::Srv;
  map.setFormatProfile(profile);
}

size_t reconstructOptionalBorderFlags(
    Domain::ChunkedMap &map,
    const ::MapEditor::Brushes::BrushRegistry &registry) {
  size_t reconstructed = 0;
  map.forEachTileMutable([&](Domain::Tile *tile) {
    if (!tile || tile->hasOptionalBorder()) {
      return;
    }
    // Check tile->getGround() as well as tile->getItems(): under P1-13 /
    // single-ground server parity (see RME PR #1188), ground-group optional
    // border items (e.g. 7.60-7.92 earth optional border 371..382) are stored
    // directly in tile->ground_.
    if (const auto *ground = tile->getGround();
        ground && !ground->isInvalidOtbmItem() &&
        registry.isOptionalBorderItem(
            static_cast<uint16_t>(ground->getServerId()))) {
      tile->setOptionalBorder(true);
      ++reconstructed;
      return;
    }
    for (const auto &item : tile->getItems()) {
      if (item && registry.isOptionalBorderItem(
                      static_cast<uint16_t>(item->getServerId()))) {
        tile->setOptionalBorder(true);
        ++reconstructed;
        break;
      }
    }
  });
  return reconstructed;
}

} // namespace

MapLoadingService::MapLoadingService(Services::ClientVersionRegistry &version_registry,
                                     Services::ViewSettings &view_settings,
                                     ::MapEditor::Brushes::BrushRegistry &brush_registry,
                                     Services::TilesetService &tileset_service,
                                     const IO::ZoneCodecRegistry *zone_codecs)
    : version_registry_(version_registry), view_settings_(view_settings),
      brush_registry_(brush_registry), tileset_service_(tileset_service),
      owned_zone_codecs_(
          zone_codecs
              ? nullptr
              : std::make_unique<IO::ZoneCodecRegistry>(
                    IO::ZoneCodecRegistry::createDefault())),
      zone_codecs_(zone_codecs ? zone_codecs : owned_zone_codecs_.get()) {}

MapLoadingService::~MapLoadingService() = default;

void MapLoadingService::setZoneCodecRegistry(
    const IO::ZoneCodecRegistry *zone_codecs) {
  if (zone_codecs) {
    zone_codecs_ = zone_codecs;
    owned_zone_codecs_.reset();
    return;
  }
  if (!owned_zone_codecs_) {
    owned_zone_codecs_ = std::make_unique<IO::ZoneCodecRegistry>(
        IO::ZoneCodecRegistry::createDefault());
  }
  zone_codecs_ = owned_zone_codecs_.get();
}

MapLoadingResult
MapLoadingService::loadMap(const std::filesystem::path &path,
                           uint32_t &current_client_index,
                           const std::filesystem::path &pending_path,
                           bool ignore_signatures) {
  MapLoadingResult result;
  spdlog::info("Loading map: {}", Utils::fromUtf8Path(path));

  // First, read OTBM header to get version info
  auto header = IO::OtbmReader::readHeader(path);
  if (!header.success) {
    result.error = header.error;
    spdlog::error("Failed to read map header: {}", header.error);
    return result;
  }

  // The OTBM stores OTB minor version, not client version directly
  uint32_t otb_minor = header.version.client_version_minor;
  spdlog::info("Map OTB minor version: {}", otb_minor);

  // If user already selected a client, use that; otherwise auto-detect
  if (current_client_index == 0) {
    const Domain::ClientVersion *version = nullptr;
    const bool is_protobuf_map =
        IO::MapFormatDetector::isHeaderProtobufMap(path, header);
    const auto data_root = Services::StoragePaths::getBundledDataDir();

    if (is_protobuf_map) {
      for (const auto *cv : version_registry_.getAllVersions()) {
        if (cv && cv->getDataSource() == Domain::ItemDataSource::Protobuf &&
            cv->validateFiles(data_root)) {
          if (!version || cv->isDefault() ||
              cv->getVersion() > version->getVersion()) {
            version = cv;
          }
        }
      }
    }
    if (!version && (!is_protobuf_map || otb_minor != 0 ||
                     header.version.client_version_major != 0)) {
      version = version_registry_.findBestMatch(
          otb_minor, header.version.client_version_major);
    }
    if (version) {
      current_client_index = version->getIndex();
      spdlog::info("Auto-detected client index {} (version {}) for OTB {}.{}",
                   current_client_index, version->getVersion(), otb_minor,
                   header.version.client_version_major);
    } else {
      // OTB minor 0 is common for ancient 7.x maps - don't fail, just warn
      if (otb_minor == 0) {
        spdlog::warn("OTB minor version 0 (ancient map). Please select a 7.x "
                     "client version.");
        result.error = "Ancient map format (OTB minor 0). Please select client "
                       "version manually (e.g., 760 or 770).";
      } else {
        result.error = "Cannot find client version for OTB minor version: " +
                       std::to_string(otb_minor);
      }
      spdlog::error("{}", result.error);
      return result;
    }
  } else {
    spdlog::info("Using user-selected client index: {}", current_client_index);
  }

  // Load client data
  if (!loadClientData(current_client_index, pending_path, std::nullopt, ignore_signatures)) {
    result.error = "Failed to load client data";
    return result;
  }

  const auto *client_version = version_registry_.getVersion(current_client_index);
  const Domain::EffectiveFormatRules pre_rules = resolvePreReadOtbmRules(
      path, header, client_data_service_.get(), client_version, zoneCodecs());

  // Create map and load OTBM using resolved EffectiveFormatRules
  IO::OtbmReadOptions read_opts;
  read_opts.client_data =
      client_data_service_ ? &client_data_service_->getItemDefinitionStore()
                           : nullptr;
  read_opts.rules = pre_rules;
  read_opts.zone_codecs = zone_codecs_;
  read_opts.progress = [](int percent, const std::string &status) {
    spdlog::debug("Map load: {}% - {}", percent, status);
  };
  IO::OtbmReadResult otbm_result = IO::OtbmReader::read(path, read_opts);

  appendUniqueWarnings(result.warnings, otbm_result.warnings);

  if (!otbm_result.success) {
    result.error = otbm_result.error;
    spdlog::error("Failed to load map: {}", otbm_result.error);
    return result;
  }

  // Take ownership of the loaded map
  current_map_ = std::move(otbm_result.map);

  // Copy version info from OTBM result to map for saving
  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = otbm_result.version.otbm_version;
  if (client_version) {
    map_version.client_version = client_version->getVersion();
  }
  map_version.items_major_version = otbm_result.version.client_version_major;
  map_version.items_minor_version = otbm_result.version.client_version_minor;
  current_map_->setVersion(map_version);

  current_map_->setFilename(Utils::fromUtf8Path(path));
  current_map_->setName(Utils::fromUtf8Path(path.stem()));

  // Run 3-tier post-read format detection (OTBM bytes + ClientData + disk)
  const Domain::MapFormatProfile detected_profile =
      detectPostReadFormatProfile(path, otbm_result, client_data_service_.get(),
                                  client_version, zoneCodecs(), result.warnings);
  current_map_->setFormatProfile(detected_profile);

  // Load OTBM sidecars (spawns/monsters/npcs, houses, zones, waypoints)
  loadSidecars(path, *current_map_, client_data_service_.get(), result.warnings);

  if (const size_t opt_count =
          reconstructOptionalBorderFlags(*current_map_, brush_registry_);
      opt_count > 0) {
    spdlog::debug("[MapLoadingService] Reconstructed optional border flags on {} tiles",
                  opt_count);
  }

  // Cache sprites for performance
  if (client_data_service_ && sprite_manager_) {
    size_t cached =
        sprite_manager_->optimizeItemSprites(client_data_service_->getItemTypes(), true);
    spdlog::info("Sprite caching: {} item types now use direct lookup", cached);
  }

  spdlog::info("Map loaded: {} tiles, version {}", otbm_result.tile_count,
               map_version.client_version);

  // Find camera center before transferring ownership
  result.camera_center = findCameraCenter();

  // Transfer ownership of resources to result
  // NOTE: Renderer is NOT transferred - caller uses
  // RenderingManager::createRenderer()
  result.map = std::move(current_map_);
  result.client_data = std::move(client_data_service_);
  result.sprite_manager = std::move(sprite_manager_);

  spdlog::info("[MapLoadingService] Returning result:");
  spdlog::info("  - map: {} (tiles: {})", result.map ? "valid" : "null",
               result.map ? result.map->getTileCount() : 0);
  spdlog::info("  - client_data: {}", result.client_data ? "valid" : "null");
  spdlog::info("  - sprite_manager: {}",
               result.sprite_manager ? "valid" : "null");
  spdlog::info(
      "  - renderer: NOT INCLUDED (created by RenderingManager factory)");
  spdlog::info("  - camera_center: ({},{},{})", result.camera_center.x,
               result.camera_center.y, result.camera_center.z);

  result.success = true;
  return result;
}

MapLoadingResult MapLoadingService::loadMapWithExistingClientData(
    const std::filesystem::path &path,
    Services::ClientDataService *existing_client_data,
    Services::SpriteManager *existing_sprite_manager) {
  (void)existing_sprite_manager;
  MapLoadingResult result;

  if (!existing_client_data) {
    result.error = "Existing client data is required";
    return result;
  }

  spdlog::info("Loading map with existing client data: {}",
               Utils::fromUtf8Path(path));

  // Read OTBM header to get version info (for logging)
  auto header = IO::OtbmReader::readHeader(path);
  if (!header.success) {
    result.error = header.error;
    spdlog::error("Failed to read map header: {}", header.error);
    return result;
  }

  spdlog::info("OTBM v{}, size {}x{}, client version {}.{}",
               header.version.otbm_version, header.version.width,
               header.version.height, header.version.client_version_major,
               header.version.client_version_minor);

  const auto *client_version =
      version_registry_.findBestByVersion(existing_client_data->getClientVersion());
  const Domain::EffectiveFormatRules pre_rules = resolvePreReadOtbmRules(
      path, header, existing_client_data, client_version, zoneCodecs());

  // Load OTBM using the EXISTING client data + resolved EffectiveFormatRules
  IO::OtbmReadOptions read_opts;
  read_opts.client_data = &existing_client_data->getItemDefinitionStore();
  read_opts.rules = pre_rules;
  read_opts.zone_codecs = zone_codecs_;
  read_opts.progress = [](int percent, const std::string &status) {
    spdlog::debug("Map load: {}% - {}", percent, status);
  };
  IO::OtbmReadResult otbm_result = IO::OtbmReader::read(path, read_opts);

  appendUniqueWarnings(result.warnings, otbm_result.warnings);

  if (!otbm_result.success) {
    result.error = otbm_result.error;
    spdlog::error("Failed to load map: {}", otbm_result.error);
    return result;
  }

  // Take ownership of the loaded map
  auto loaded_map = std::move(otbm_result.map);

  // Set map metadata
  loaded_map->setFilename(Utils::fromUtf8Path(path));
  loaded_map->setName(Utils::fromUtf8Path(path.stem()));

  // Copy version info from OTBM result to map for saving
  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = otbm_result.version.otbm_version;
  map_version.client_version = existing_client_data->getClientVersion();
  map_version.items_major_version = otbm_result.version.client_version_major;
  map_version.items_minor_version = otbm_result.version.client_version_minor;
  loaded_map->setVersion(map_version);

  // Run 3-tier post-read format detection (OTBM bytes + ClientData + disk)
  const Domain::MapFormatProfile detected_profile =
      detectPostReadFormatProfile(path, otbm_result, existing_client_data,
                                  client_version, zoneCodecs(), result.warnings);
  loaded_map->setFormatProfile(detected_profile);

  // Load any map-local creature/NPC XML overrides before sidecar stamping (Tab 2+ parity)
  if (tryLoadCreatures(*existing_client_data, path.parent_path(), {}, {})) {
    syncCreatureBrushesAndTilesets(*existing_client_data);
  }

  // Load OTBM sidecars (spawns/monsters/npcs, houses, zones, waypoints)
  loadSidecars(path, *loaded_map, existing_client_data, result.warnings);

  if (const size_t opt_count =
          reconstructOptionalBorderFlags(*loaded_map, brush_registry_);
      opt_count > 0) {
    spdlog::debug("[MapLoadingService] Reconstructed optional border flags on {} tiles",
                  opt_count);
  }

  spdlog::info("Map loaded: {} tiles, version {}", otbm_result.tile_count,
               map_version.client_version);

  // Find camera center
  current_map_ = std::move(loaded_map);
  result.camera_center = findCameraCenter();

  // Transfer map to result - client_data and sprite_manager stay null
  // (caller reuses existing ones)
  result.map = std::move(current_map_);

  spdlog::info("[MapLoadingService::loadMapWithExistingClientData] Returning:");
  spdlog::info("  - map: valid (tiles: {})", result.map->getTileCount());
  spdlog::info("  - client_data: null (using existing)");
  spdlog::info("  - sprite_manager: null (using existing)");
  spdlog::info("  - camera_center: ({},{},{})", result.camera_center.x,
               result.camera_center.y, result.camera_center.z);

  result.success = true;
  return result;
}

MapLoadingResult
MapLoadingService::loadSecMapCore(const std::filesystem::path &directory,
                                  Services::ClientDataService &client_data) {
  MapLoadingResult result;

  current_map_ = std::make_unique<Domain::ChunkedMap>();

  IO::SecResult sec_result = IO::SecReader::read(
      directory, *current_map_, &client_data.getItemDefinitionStore(),
      [](int percent, const std::string &status) {
        spdlog::debug("SEC load: {}% - {}", percent, status);
      });

  if (!sec_result.success) {
    result.error = sec_result.error;
    spdlog::error("Failed to load SEC map: {}", sec_result.error);
    current_map_.reset();
    return result;
  }

  current_map_->setName(Utils::fromUtf8Path(directory.filename()));

  if (const size_t opt_count =
          reconstructOptionalBorderFlags(*current_map_, brush_registry_);
      opt_count > 0) {
    spdlog::debug("[MapLoadingService] Reconstructed optional border flags on {} SEC tiles",
                  opt_count);
  }

  result.camera_center = findCameraCenter();
  result.map = std::move(current_map_);
  result.success = true;
  return result;
}

MapLoadingResult MapLoadingService::loadSecMapWithExistingClientData(
    const std::filesystem::path &directory,
    Services::ClientDataService *existing_client_data,
    Services::SpriteManager *existing_sprite_manager) {
  if (!existing_client_data || !existing_sprite_manager) {
    spdlog::error("loadSecMapWithExistingClientData failed: "
                  "existing_client_data={}, existing_sprite_manager={}",
                  static_cast<const void*>(existing_client_data),
                  static_cast<const void*>(existing_sprite_manager));
    MapLoadingResult result;
    result.error = "Existing client data and sprite manager are required";
    return result;
  }

  spdlog::info("Loading SEC map with existing client data: {}",
               Utils::fromUtf8Path(directory));

  auto result = loadSecMapCore(directory, *existing_client_data);

  if (result.success) {
    Domain::ChunkedMap::MapVersion map_version;
    map_version.otbm_version = 1;
    map_version.client_version = existing_client_data->getClientVersion();
    map_version.items_major_version = 0;
    map_version.items_minor_version = 0;
    result.map->setVersion(map_version);
    applySecFormatProfile(*result.map, existing_client_data);
  }

  return result;
}

MapLoadingResult
MapLoadingService::loadSecMap(const std::filesystem::path &directory,
                              uint32_t current_client_index) {
  MapLoadingResult result;
  spdlog::info("Loading SEC map from: {}", Utils::fromUtf8Path(directory));

  if (current_client_index == 0) {
    result.error =
        "Client version must be specified for SEC maps (no auto-detect)";
    return result;
  }

  // Load client data first - force SRV for SEC maps
  if (!loadClientData(current_client_index, directory, Domain::ItemDataSource::SRV)) {
    result.error = "Failed to load client data. SEC maps require items.srv.";
    return result;
  }

  // Verify items.srv was loaded (SEC requires server IDs)
  if (!client_data_service_ || !client_data_service_->hasServerIdSupport()) {
    result.error = "SEC maps require items.srv for server ID lookup";
    spdlog::error("{}", result.error);
    return result;
  }

  // Create map and load SEC
  result = loadSecMapCore(directory, *client_data_service_);

  if (!result.success) {
    client_data_service_.reset();
    sprite_manager_.reset();
    return result;
  }

  // Set map version info with actual client version
  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = 1;
  if (auto *cv = version_registry_.getVersion(current_client_index)) {
    map_version.client_version = cv->getVersion();
  }
  map_version.items_major_version = 0;
  map_version.items_minor_version = 0;
  result.map->setVersion(map_version);
  applySecFormatProfile(*result.map, client_data_service_.get());

  // Cache sprites for performance
  if (client_data_service_ && sprite_manager_) {
    size_t cached =
        sprite_manager_->optimizeItemSprites(client_data_service_->getItemTypes(), true);
    spdlog::info("Sprite caching: {} item types now use direct lookup", cached);
  }

  // Transfer ownership of resources to result
  // NOTE: Renderer is NOT transferred - caller uses
  // RenderingManager::createRenderer()
  result.client_data = std::move(client_data_service_);
  result.sprite_manager = std::move(sprite_manager_);

  return result;
}

} // namespace AppLogic
} // namespace MapEditor
