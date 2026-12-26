#include "MapLoadingService.h"
#include "Brushes/BrushRegistry.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SecReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace AppLogic {

namespace {

size_t reconstructOptionalBorderFlags(
    Domain::ChunkedMap &map,
    const ::MapEditor::Brushes::BrushRegistry &registry) {
  size_t reconstructed = 0;
  map.forEachTileMutable([&](Domain::Tile *tile) {
    if (!tile || tile->hasOptionalBorder()) {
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
                                     const Services::OtbmSettings &otbm_settings,
                                     const IO::ZoneCodecRegistry *zone_codecs)
    : version_registry_(version_registry), view_settings_(view_settings),
      brush_registry_(brush_registry), tileset_service_(tileset_service),
      otbm_settings_(otbm_settings),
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
    const bool is_otbm_v5 =
        (header.version.otbm_version == static_cast<uint32_t>(IO::OtbmVersion::V5));
    const auto data_root = Services::StoragePaths::getBundledDataDir();

    if (!is_otbm_v5 || otb_minor != 0 || header.version.client_version_major != 0) {
      version = version_registry_.findBestMatch(otb_minor, header.version.client_version_major);
    }
    if (!version && is_otbm_v5) {
      for (const auto *cv : version_registry_.getAllVersions()) {
        if (cv && cv->getDataSource() == Domain::ItemDataSource::Protobuf &&
            cv->validateFiles(data_root)) {
          if (!version || cv->isDefault()) {
            version = cv;
          }
        }
      }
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

  // Create map and load OTBM - map is now owned by result
  IO::OtbmReadResult otbm_result = IO::OtbmReader::read(
      path, client_data_service_ ? &client_data_service_->getItemDefinitionStore() : nullptr,
      [](int percent, const std::string &status) {
        spdlog::debug("Map load: {}% - {}", percent, status);
      },
      zone_codecs_);

  result.warnings.insert(result.warnings.end(),
                         otbm_result.warnings.begin(),
                         otbm_result.warnings.end());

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
  if (auto *cv = version_registry_.getVersion(current_client_index)) {
    map_version.client_version = cv->getVersion();
  }
  map_version.items_major_version = otbm_result.version.client_version_major;
  map_version.items_minor_version = otbm_result.version.client_version_minor;
  current_map_->setVersion(map_version);

  current_map_->setFilename(Utils::fromUtf8Path(path));
  current_map_->setName(Utils::fromUtf8Path(path.stem()));

  last_has_ext_spawn_npc_file_ = otbm_result.version.has_ext_spawn_npc_file;
  last_saw_canary_zones_ = otbm_result.saw_canary_tile_zones;
  last_saw_tfs_zones_ = otbm_result.saw_tfs_tile_zones;
  last_seen_custom_zones_ = otbm_result.seen_custom_zone_systems;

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

  // Load OTBM using the EXISTING client data - items get correct ItemType
  // pointers
  IO::OtbmReadResult otbm_result = IO::OtbmReader::read(
      path, existing_client_data ? &existing_client_data->getItemDefinitionStore() : nullptr, [](int percent, const std::string &status) {
        spdlog::debug("Map load: {}% - {}", percent, status);
      },
      zone_codecs_);

  result.warnings.insert(result.warnings.end(),
                         otbm_result.warnings.begin(),
                         otbm_result.warnings.end());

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

  last_has_ext_spawn_npc_file_ = otbm_result.version.has_ext_spawn_npc_file;
  last_saw_canary_zones_ = otbm_result.saw_canary_tile_zones;
  last_saw_tfs_zones_ = otbm_result.saw_tfs_tile_zones;
  last_seen_custom_zones_ = otbm_result.seen_custom_zone_systems;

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
