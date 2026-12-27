#include "MapLoadingService.h"
#include "Domain/FormatRules.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace AppLogic {

namespace {

void applyNewMapFormatAndVersion(
    Domain::ChunkedMap &map, const NewMapConfig &config,
    const Domain::ClientVersion *client_version,
    const Services::ClientDataService *client_data,
    const IO::ZoneCodecRegistry &zone_codecs) {
  Domain::MapFormatProfile profile;
  const bool explicit_profile = config.format_profile.has_value();
  if (explicit_profile) {
    profile = *config.format_profile;
  } else if (client_version) {
    profile = Domain::resolveDefaultMapFormatProfile(*client_version);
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
      client_data && client_data->getDetectedFluidMapping().has_value()) {
    profile.fluid_mapping = *client_data->getDetectedFluidMapping();
  }

  const Domain::EffectiveFormatRules rules =
      Domain::resolveFormatRules(profile, client_version);

  uint32_t items_major = config.items_major;
  uint32_t items_minor = config.items_minor;
  if (items_major == 0u && items_minor == 0u) {
    items_major = rules.default_items_major;
    items_minor = rules.default_items_minor;
  }

  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = Domain::toRawOtbmVersion(profile.otbm_version);
  map_version.client_version =
      client_version ? client_version->getVersion()
                     : (client_data ? client_data->getClientVersion() : 0u);
  map_version.items_major_version = items_major;
  map_version.items_minor_version = items_minor;

  map.setVersion(map_version);
  map.setFormatProfile(profile);
  if (profile.hasZones()) {
    map.setZoneStore(zone_codecs.createEmptyStore(profile.zone_system_id));
  } else {
    map.setZoneStore(nullptr);
  }

  spdlog::info(
      "New map format set: family={}, OTBM v{}, client {}, items {}.{}, "
      "gzip={}, attrMap128={}, spawns={}, zones='{}'",
      Domain::serverFamilyDisplayName(profile.server_family),
      Domain::toDisplayOtbmVersion(profile.otbm_version),
      map_version.client_version, map_version.items_major_version,
      map_version.items_minor_version, profile.compress_gzip,
      profile.use_attribute_map,
      profile.usesSplitSpawns() ? "split" : "unified",
      profile.zone_system_id.empty() ? "none" : profile.zone_system_id);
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

  auto *version_info = version_registry_.getVersion(current_client_index);
  const uint32_t client_ver =
      version_info ? version_info->getVersion()
                   : (client_data_service_
                          ? client_data_service_->getClientVersion()
                          : 0u);

  current_map_ = std::make_unique<Domain::ChunkedMap>();
  current_map_->createNew(config.map_width, config.map_height, client_ver,
                          config.otbm_version, config.items_major,
                          config.items_minor, config.description);
  current_map_->setName(config.map_name);
  applyNewMapFormatAndVersion(*current_map_, config, version_info,
                              client_data_service_.get(), zoneCodecs());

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
  const uint32_t client_ver =
      existing_client_data ? existing_client_data->getClientVersion() : 0u;
  const Domain::ClientVersion *version_info =
      config.client_index != 0u
          ? version_registry_.getVersion(config.client_index)
          : version_registry_.findBestByVersion(client_ver);

  current_map_->createNew(config.map_width, config.map_height, client_ver,
                          config.otbm_version, config.items_major,
                          config.items_minor, config.description);
  current_map_->setName(config.map_name);
  applyNewMapFormatAndVersion(*current_map_, config, version_info,
                              existing_client_data, zoneCodecs());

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

} // namespace AppLogic
} // namespace MapEditor
