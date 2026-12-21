#include "MapLoadingService.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Services {

namespace {

void applyNewMapFormatProfile(Domain::ChunkedMap &map,
                              const NewMapConfig &config,
                              const IO::ZoneCodecRegistry *zone_codecs) {
  if (!config.format_profile.has_value()) {
    return;
  }
  Domain::MapFormatProfile profile = *config.format_profile;
  profile.otbm_version = config.otbm_version;
  map.setFormatProfile(profile);
  if (!profile.hasZones()) {
    return;
  }
  const std::unique_ptr<IO::ZoneCodecRegistry> owned_default =
      zone_codecs ? nullptr
                  : std::make_unique<IO::ZoneCodecRegistry>(
                        IO::ZoneCodecRegistry::createDefault());
  if (const auto *codecs = zone_codecs ? zone_codecs : owned_default.get()) {
    map.setZoneStore(codecs->createEmptyStore(profile.zone_system_id));
  }
}

} // namespace

MapLoadingResult MapLoadingService::createNewMap(const NewMapConfig &config,
                                                 uint32_t current_client_index) {
  MapLoadingResult result;

  spdlog::info("Creating new map: {} ({}x{})", config.map_name,
               config.map_width, config.map_height);

  // Load client data first
  if (!loadClientData(current_client_index, {})) {
    result.error = "Failed to load client data";
    return result;
  }

  current_map_ = std::make_unique<Domain::ChunkedMap>();
  current_map_->createNew(config.map_width, config.map_height,
                          current_client_index, config.otbm_version,
                          config.items_major, config.items_minor,
                          config.description);
  current_map_->setName(config.map_name);
  applyNewMapFormatProfile(*current_map_, config, zone_codecs_);

  // Set full version info from ClientVersion registry
  // This ensures items_major_version and items_minor_version are properly set
  // for saving
  auto *version_info = version_registry_.getVersion(current_client_index);
  if (version_info) {
    Domain::ChunkedMap::MapVersion map_version;
    map_version.otbm_version = config.otbm_version;
    map_version.client_version = version_info->getVersion();
    map_version.items_major_version =
        config.items_major ? config.items_major : version_info->getOtbMajor();
    map_version.items_minor_version =
        config.items_minor ? config.items_minor : version_info->getOtbVersion();
    current_map_->setVersion(map_version);
    spdlog::info("New map version set: OTBM v{}, client {}, items {}.{}",
                 map_version.otbm_version, map_version.client_version,
                 map_version.items_major_version,
                 map_version.items_minor_version);
  }

  // Cache sprites for performance
  if (client_data_service_ && sprite_manager_) {
    size_t cached = sprite_manager_->optimizeItemSprites(
        client_data_service_->getItemTypes(), true);
    spdlog::info("Sprite caching: {} item types now use direct lookup", cached);
  }

  // Transfer ownership of resources to result
  // NOTE: Renderer is NOT transferred - caller uses
  // RenderingManager::createRenderer()
  result.map = std::move(current_map_);
  result.client_data = std::move(client_data_service_);
  result.sprite_manager = std::move(sprite_manager_);

  result.success = true;
  result.camera_center =
      Domain::Position(static_cast<int32_t>(config.map_width / 2),
                       static_cast<int32_t>(config.map_height / 2), 7);
  return result;
}

MapLoadingResult MapLoadingService::createNewMapWithExistingClientData(
    const NewMapConfig &config,
    Services::ClientDataService *existing_client_data,
    Services::SpriteManager *existing_sprite_manager) {
  MapLoadingResult result;

  spdlog::info("Creating new map with existing client data: {} ({}x{})",
               config.map_name, config.map_width, config.map_height);

  current_map_ = std::make_unique<Domain::ChunkedMap>();
  uint32_t client_ver =
      existing_client_data ? existing_client_data->getClientVersion() : 0;
  current_map_->createNew(config.map_width, config.map_height, client_ver,
                          config.otbm_version, config.items_major,
                          config.items_minor, config.description);
  current_map_->setName(config.map_name);
  applyNewMapFormatProfile(*current_map_, config, zone_codecs_);

  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = config.otbm_version;
  map_version.client_version = client_ver;
  map_version.items_major_version = config.items_major;
  map_version.items_minor_version = config.items_minor;

  // Normalize: fall back to registry values if config provides zero
  if (!map_version.items_major_version || !map_version.items_minor_version) {
    if (auto *cv = version_registry_.findBestByVersion(client_ver)) {
      if (!map_version.items_major_version)
        map_version.items_major_version = cv->getOtbMajor();
      if (!map_version.items_minor_version)
        map_version.items_minor_version = cv->getOtbVersion();
    }
  }
  current_map_->setVersion(map_version);

  // Cache sprites for performance using existing sprite manager
  if (existing_client_data && existing_sprite_manager) {
    existing_sprite_manager->optimizeItemSprites(
        existing_client_data->getItemTypes(), true);
  }

  result.map = std::move(current_map_);
  result.success = true;
  result.camera_center =
      Domain::Position(static_cast<int32_t>(config.map_width / 2),
                       static_cast<int32_t>(config.map_height / 2), 7);
  return result;
}

} // namespace Services
} // namespace MapEditor
