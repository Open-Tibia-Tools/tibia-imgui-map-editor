#include "NewMapFactory.h"
#include "Application/MapClientDataSynchronizer.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientVersionRegistry.h"
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace AppLogic {

namespace {

[[nodiscard]] Domain::Position defaultCameraCenter(
    const Domain::NewMapConfig &config) noexcept {
  return Domain::Position(static_cast<int32_t>(config.map_width / 2),
                          static_cast<int32_t>(config.map_height / 2), 7);
}

} // namespace

NewMapFactory::NewMapFactory(Services::ClientVersionRegistry &version_registry,
                             const IO::ZoneCodecRegistry *zone_codecs)
    : version_registry_(version_registry), zone_codecs_(zone_codecs) {}

void NewMapFactory::setZoneCodecRegistry(
    const IO::ZoneCodecRegistry *zone_codecs) noexcept {
  zone_codecs_ = zone_codecs;
}

void NewMapFactory::applyFormatAndVersion(
    Domain::ChunkedMap &map,
    const Domain::NewMapConfig &config,
    const Domain::ClientVersion *client_version,
    const Services::ClientDataService *client_data) const {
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
  if (profile.hasZones() && zone_codecs_) {
    map.setZoneStore(zone_codecs_->createEmptyStore(profile.zone_system_id));
  } else {
    map.setZoneStore(nullptr);
  }

  spdlog::info(
      "New map format set: family={}, OTBM v{}, client {}, items {}.{}, "
      "gzip={}, spawns={}, zones='{}'",
      Domain::serverFamilyDisplayName(profile.server_family),
      Domain::toDisplayOtbmVersion(profile.otbm_version),
      map_version.client_version, map_version.items_major_version,
      map_version.items_minor_version, profile.compress_gzip,
      profile.usesSplitSpawns() ? "split" : "unified",
      profile.zone_system_id.empty() ? "none" : profile.zone_system_id);
}

std::unique_ptr<Domain::ChunkedMap> NewMapFactory::buildConfiguredMap(
    const Domain::NewMapConfig &config,
    uint32_t client_ver,
    const Domain::ClientVersion *client_version,
    const Services::ClientDataService *client_data) const {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(config.map_width, config.map_height, client_ver,
                 config.otbm_version, config.items_major, config.items_minor,
                 config.description);
  map->setName(config.map_name);
  applyFormatAndVersion(*map, config, client_version, client_data);
  return map;
}

MapLoadingResult NewMapFactory::createForClientIndex(
    const Domain::NewMapConfig &config,
    uint32_t client_index,
    std::unique_ptr<Services::ClientDataService> client_data,
    std::unique_ptr<Services::SpriteManager> sprite_manager) const {
  MapLoadingResult result;

  const auto *version_info = version_registry_.getVersion(client_index);
  const uint32_t client_ver =
      version_info ? version_info->getVersion()
                   : (client_data ? client_data->getClientVersion() : 0u);

  auto map =
      buildConfiguredMap(config, client_ver, version_info, client_data.get());
  MapClientDataSynchronizer::optimizeItemSprites(client_data.get(),
                                                 sprite_manager.get(), true);

  // Transfer ownership of resources to result
  // NOTE: Renderer is NOT transferred - caller uses
  // RenderingManager::createRenderer()
  result.map = std::move(map);
  result.client_data = std::move(client_data);
  result.sprite_manager = std::move(sprite_manager);
  result.success = true;
  result.camera_center = defaultCameraCenter(config);
  return result;
}

MapLoadingResult NewMapFactory::createWithExistingClientData(
    const Domain::NewMapConfig &config,
    Services::ClientDataService *existing_client_data,
    Services::SpriteManager *existing_sprite_manager) const {
  MapLoadingResult result;

  spdlog::info("Creating new map with existing client data: {} ({}x{})",
               config.map_name, config.map_width, config.map_height);

  const uint32_t client_ver =
      existing_client_data ? existing_client_data->getClientVersion() : 0u;
  const Domain::ClientVersion *version_info =
      config.client_index != 0u
          ? version_registry_.getVersion(config.client_index)
          : version_registry_.findBestByVersion(client_ver);

  auto map = buildConfiguredMap(config, client_ver, version_info,
                                existing_client_data);
  MapClientDataSynchronizer::optimizeItemSprites(
      existing_client_data, existing_sprite_manager, false);

  result.map = std::move(map);
  result.success = true;
  result.camera_center = defaultCameraCenter(config);
  return result;
}

} // namespace AppLogic
} // namespace MapEditor
