#include "MapLoadingService.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SecReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <limits>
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

[[nodiscard]] IO::FormatDetectionInput
buildFormatDetectionInput(const std::filesystem::path &path,
                          const IO::OtbmResult &header,
                          const Services::ClientDataService *client_data,
                          const Domain::ClientVersion *client_version) {
  IO::FormatDetectionInput det_in;
  det_in.otbm_path = path;
  det_in.header = header;
  if (client_data) {
    det_in.client_data_source = client_data->getDataSource();
    det_in.detected_fluid_mapping = client_data->getDetectedFluidMapping();
  } else if (client_version) {
    det_in.client_data_source = client_version->getDataSource();
  }
  return det_in;
}

[[nodiscard]] Domain::EffectiveFormatRules
resolvePreReadOtbmRules(const std::filesystem::path &path,
                        const IO::OtbmResult &header,
                        const Services::ClientDataService *client_data,
                        const Domain::ClientVersion *client_version,
                        const IO::ZoneCodecRegistry &zone_codecs) {
  const auto detected = IO::MapFormatDetector::detect(
      buildFormatDetectionInput(path, header, client_data, client_version),
      zone_codecs);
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
  const auto detected = IO::MapFormatDetector::detect(
      buildFormatDetectionInput(path, buildDetectionHeaderFromRead(otbm_result),
                                client_data, client_version),
      zone_codecs);
  appendUniqueWarnings(warnings, detected.warnings);
  return detected.toProfile();
}

void applySecMapMetadata(Domain::ChunkedMap &map,
                         uint32_t client_version,
                         const Services::ClientDataService *client_data) {
  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = 1;
  map_version.client_version = client_version;
  map_version.items_major_version = 0;
  map_version.items_minor_version = 0;
  map.setVersion(map_version);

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

[[nodiscard]] Domain::Position
findCameraCenter(const Domain::ChunkedMap &map) {
  // REDUX-WX MapInitialPositionResolver Tier 2 parity: prefer the first town
  // with a valid non-zero temple position before falling back to tile scans.
  for (const auto &town : map.getTowns()) {
    if (town.temple_position.isValid() && town.temple_position.isPositive()) {
      spdlog::info("Initial camera center from town '{}' (id {}): ({},{},{})",
                   town.name, town.id, town.temple_position.x,
                   town.temple_position.y, town.temple_position.z);
      return town.temple_position;
    }
  }

  Domain::Position first_ground_floor_pos(0, 0, 7);
  bool found_ground_floor = false;
  Domain::Position first_any_floor_pos(0, 0, 7);
  bool found_any_floor = false;
  int32_t min_x = std::numeric_limits<int32_t>::max();
  int32_t min_y = std::numeric_limits<int32_t>::max();
  int32_t max_x = 0;
  int32_t max_y = 0;
  int32_t tiles_checked = 0;

  map.forEachTile([&](const Domain::Tile *tile) {
    if (!tile) {
      return;
    }
    const auto pos = tile->getPosition();
    ++tiles_checked;
    min_x = std::min(min_x, pos.x);
    min_y = std::min(min_y, pos.y);
    max_x = std::max(max_x, pos.x);
    max_y = std::max(max_y, pos.y);
    if (!found_any_floor) {
      first_any_floor_pos = pos;
      found_any_floor = true;
    }
    if (!found_ground_floor && pos.z == 7) {
      first_ground_floor_pos = pos;
      found_ground_floor = true;
    }
  });

  spdlog::info("Map bounds: X=[{},{}], Y=[{},{}], checked {} tiles", min_x,
               max_x, min_y, max_y, tiles_checked);

  if (found_ground_floor) {
    return first_ground_floor_pos;
  }
  if (found_any_floor) {
    return first_any_floor_pos;
  }
  if (tiles_checked == 0) {
    return Domain::Position(0, 0, 7);
  }
  return Domain::Position((min_x + max_x) / 2, (min_y + max_y) / 2, 7);
}

} // namespace

MapLoadingService::MapLoadingService(
    Services::ClientVersionRegistry &version_registry,
    Services::ViewSettings & /*view_settings*/,
    ::MapEditor::Brushes::BrushRegistry &brush_registry,
    Services::TilesetService &tileset_service,
    const IO::ZoneCodecRegistry *zone_codecs)
    : version_registry_(version_registry), brush_registry_(brush_registry),
      owned_zone_codecs_(
          zone_codecs
              ? nullptr
              : std::make_unique<IO::ZoneCodecRegistry>(
                    IO::ZoneCodecRegistry::createDefault())),
      zone_codecs_(zone_codecs ? zone_codecs : owned_zone_codecs_.get()),
      client_data_sync_(version_registry_, brush_registry_, tileset_service),
      sidecar_loader_(client_data_sync_, zone_codecs_),
      new_map_factory_(version_registry_, zone_codecs_) {}

MapLoadingService::~MapLoadingService() { resetLoadedClientData(); }

void MapLoadingService::resetLoadedClientData() {
  if (client_data_service_) {
    client_data_sync_.unbindClientData();
  }
  sprite_manager_.reset();
  client_data_service_.reset();
}

void MapLoadingService::setZoneCodecRegistry(
    const IO::ZoneCodecRegistry *zone_codecs) {
  if (zone_codecs) {
    zone_codecs_ = zone_codecs;
    owned_zone_codecs_.reset();
  } else {
    if (!owned_zone_codecs_) {
      owned_zone_codecs_ = std::make_unique<IO::ZoneCodecRegistry>(
          IO::ZoneCodecRegistry::createDefault());
    }
    zone_codecs_ = owned_zone_codecs_.get();
  }
  sidecar_loader_.setZoneCodecRegistry(zone_codecs_);
  new_map_factory_.setZoneCodecRegistry(zone_codecs_);
}

MapLoadingResult MapLoadingService::loadOtbmMapCore(
    const OtbmCoreLoadRequest &request) const {
  MapLoadingResult result;

  const Domain::EffectiveFormatRules pre_rules = resolvePreReadOtbmRules(
      request.path, request.header, request.client_data, request.client_version,
      zoneCodecs());

  IO::OtbmReadOptions read_opts;
  read_opts.client_data = request.client_data
                              ? &request.client_data->getItemDefinitionStore()
                              : nullptr;
  read_opts.rules = pre_rules;
  read_opts.zone_codecs = zone_codecs_;
  read_opts.progress = [](int percent, const std::string &status) {
    spdlog::debug("Map load: {}% - {}", percent, status);
  };
  IO::OtbmReadResult otbm_result = IO::OtbmReader::read(request.path, read_opts);

  appendUniqueWarnings(result.warnings, otbm_result.warnings);

  if (!otbm_result.success) {
    result.error = otbm_result.error;
    spdlog::error("Failed to load map: {}", otbm_result.error);
    return result;
  }

  auto loaded_map = std::move(otbm_result.map);

  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = otbm_result.version.otbm_version;
  map_version.client_version = request.map_client_version;
  map_version.items_major_version = otbm_result.version.client_version_major;
  map_version.items_minor_version = otbm_result.version.client_version_minor;
  loaded_map->setVersion(map_version);

  loaded_map->setFilename(Utils::fromUtf8Path(request.path));
  loaded_map->setName(Utils::fromUtf8Path(request.path.stem()));

  // Run 3-tier post-read format detection (OTBM bytes + ClientData + disk)
  const Domain::MapFormatProfile detected_profile = detectPostReadFormatProfile(
      request.path, otbm_result, request.client_data, request.client_version,
      zoneCodecs(), result.warnings);
  loaded_map->setFormatProfile(detected_profile);

  // Load any map-local creature/NPC XML overrides before sidecar stamping
  // (Tab 2+ parity).
  if (request.load_map_local_creatures && request.client_data &&
      client_data_sync_.loadMapLocalCreatures(*request.client_data,
                                              request.path.parent_path())) {
    client_data_sync_.syncCreatureBrushesAndTilesets(*request.client_data);
  }

  // Load OTBM sidecars (spawns/monsters/npcs, houses, zones, waypoints)
  sidecar_loader_.loadAll(request.path, *loaded_map, request.client_data,
                          result.warnings);

  if (const size_t opt_count =
          reconstructOptionalBorderFlags(*loaded_map, brush_registry_);
      opt_count > 0) {
    spdlog::debug(
        "[MapLoadingService] Reconstructed optional border flags on {} tiles",
        opt_count);
  }

  spdlog::info("Map loaded: {} tiles, version {}", otbm_result.tile_count,
               map_version.client_version);

  result.camera_center = findCameraCenter(*loaded_map);
  result.map = std::move(loaded_map);
  result.success = true;
  return result;
}

MapLoadingResult
MapLoadingService::loadMap(const std::filesystem::path &path,
                           uint32_t &current_client_index,
                           const std::filesystem::path &pending_path,
                           bool ignore_signatures) {
  MapLoadingResult result;
  spdlog::info("Loading map: {}", Utils::fromUtf8Path(path));

  auto header = IO::OtbmReader::readHeader(path);
  if (!header.success) {
    result.error = header.error;
    spdlog::error("Failed to read map header: {}", header.error);
    return result;
  }

  if (!client_data_sync_.resolveClientIndexForOtbm(
          path, header, current_client_index, result.error)) {
    return result;
  }

  if (!loadClientData(current_client_index, pending_path, std::nullopt,
                      ignore_signatures)) {
    result.error = "Failed to load client data";
    return result;
  }

  const auto *client_version = version_registry_.getVersion(current_client_index);
  result = loadOtbmMapCore(OtbmCoreLoadRequest{
      .path = path,
      .header = header,
      .client_data = client_data_service_.get(),
      .client_version = client_version,
      .map_client_version = client_version ? client_version->getVersion() : 0u,
      .load_map_local_creatures = false,
  });

  if (!result.success) {
    resetLoadedClientData();
    return result;
  }

  MapClientDataSynchronizer::optimizeItemSprites(client_data_service_.get(),
                                                 sprite_manager_.get(), true);

  // Transfer ownership of resources to result
  // NOTE: Renderer is NOT transferred - caller uses
  // RenderingManager::createRenderer()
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

  return result;
}

MapLoadingResult MapLoadingService::loadMapWithExistingClientData(
    const std::filesystem::path &path,
    Services::ClientDataService *existing_client_data) {
  MapLoadingResult result;

  if (!existing_client_data) {
    result.error = "Existing client data is required";
    return result;
  }

  spdlog::info("Loading map with existing client data: {}",
               Utils::fromUtf8Path(path));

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

  const auto *client_version = version_registry_.findBestByVersion(
      existing_client_data->getClientVersion());
  result = loadOtbmMapCore(OtbmCoreLoadRequest{
      .path = path,
      .header = header,
      .client_data = existing_client_data,
      .client_version = client_version,
      .map_client_version = existing_client_data->getClientVersion(),
      .load_map_local_creatures = true,
  });

  if (!result.success) {
    return result;
  }

  spdlog::info("[MapLoadingService::loadMapWithExistingClientData] Returning:");
  spdlog::info("  - map: valid (tiles: {})", result.map->getTileCount());
  spdlog::info("  - client_data: null (using existing)");
  spdlog::info("  - sprite_manager: null (using existing)");
  spdlog::info("  - camera_center: ({},{},{})", result.camera_center.x,
               result.camera_center.y, result.camera_center.z);

  return result;
}

MapLoadingResult
MapLoadingService::loadSecMapCore(const std::filesystem::path &directory,
                                  Services::ClientDataService &client_data) const {
  MapLoadingResult result;
  auto loaded_map = std::make_unique<Domain::ChunkedMap>();

  IO::SecResult sec_result = IO::SecReader::read(
      directory, *loaded_map, &client_data.getItemDefinitionStore(),
      [](int percent, const std::string &status) {
        spdlog::debug("SEC load: {}% - {}", percent, status);
      });

  if (!sec_result.success) {
    result.error = sec_result.error;
    spdlog::error("Failed to load SEC map: {}", sec_result.error);
    return result;
  }

  loaded_map->setName(Utils::fromUtf8Path(directory.filename()));

  if (const size_t opt_count =
          reconstructOptionalBorderFlags(*loaded_map, brush_registry_);
      opt_count > 0) {
    spdlog::debug(
        "[MapLoadingService] Reconstructed optional border flags on {} SEC tiles",
        opt_count);
  }

  result.camera_center = findCameraCenter(*loaded_map);
  result.map = std::move(loaded_map);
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
                  static_cast<const void *>(existing_client_data),
                  static_cast<const void *>(existing_sprite_manager));
    MapLoadingResult result;
    result.error = "Existing client data and sprite manager are required";
    return result;
  }

  spdlog::info("Loading SEC map with existing client data: {}",
               Utils::fromUtf8Path(directory));

  auto result = loadSecMapCore(directory, *existing_client_data);

  if (result.success) {
    applySecMapMetadata(*result.map, existing_client_data->getClientVersion(),
                        existing_client_data);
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
  if (!loadClientData(current_client_index, directory,
                      Domain::ItemDataSource::SRV)) {
    result.error = "Failed to load client data. SEC maps require items.srv.";
    return result;
  }

  // Verify items.srv was loaded (SEC requires server IDs)
  if (!client_data_service_ || !client_data_service_->hasServerIdSupport()) {
    result.error = "SEC maps require items.srv for server ID lookup";
    spdlog::error("{}", result.error);
    resetLoadedClientData();
    return result;
  }

  result = loadSecMapCore(directory, *client_data_service_);

  if (!result.success) {
    resetLoadedClientData();
    return result;
  }

  const auto *cv = version_registry_.getVersion(current_client_index);
  applySecMapMetadata(*result.map, cv ? cv->getVersion() : 0u,
                      client_data_service_.get());

  MapClientDataSynchronizer::optimizeItemSprites(client_data_service_.get(),
                                                 sprite_manager_.get(), true);

  // Transfer ownership of resources to result
  // NOTE: Renderer is NOT transferred - caller uses
  // RenderingManager::createRenderer()
  result.client_data = std::move(client_data_service_);
  result.sprite_manager = std::move(sprite_manager_);

  return result;
}

MapLoadingResult MapLoadingService::createNewMap(const NewMapConfig &config,
                                                 uint32_t current_client_index) {
  MapLoadingResult result;
  spdlog::info("Creating new map: {} ({}x{})", config.map_name,
               config.map_width, config.map_height);

  if (!loadClientData(current_client_index, {})) {
    result.error = "Failed to load client data";
    return result;
  }

  return new_map_factory_.createForClientIndex(
      config, current_client_index, std::move(client_data_service_),
      std::move(sprite_manager_));
}

MapLoadingResult MapLoadingService::createNewMapWithExistingClientData(
    const NewMapConfig &config,
    Services::ClientDataService *existing_client_data,
    Services::SpriteManager *existing_sprite_manager) {
  return new_map_factory_.createWithExistingClientData(
      config, existing_client_data, existing_sprite_manager);
}

bool MapLoadingService::loadClientData(
    uint32_t client_index,
    const std::filesystem::path &pending_path,
    std::optional<Domain::ItemDataSource> source_override,
    bool ignore_signatures) {
  auto loaded = client_data_sync_.load(client_index, pending_path,
                                       source_override, ignore_signatures);
  if (!loaded.success) {
    return false;
  }

  // Destroy any previous SpriteManager before replacing ClientDataService
  // (whose SpriteSource it references).
  sprite_manager_.reset();
  client_data_service_ = std::move(loaded.client_data);
  sprite_manager_ = std::move(loaded.sprite_manager);
  return true;
}

} // namespace AppLogic
} // namespace MapEditor
