#include "Services/Map/MapOtbmLoadService.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/Tile.h"
#include "IO/MapFormatDetector.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <limits>
#include <spdlog/spdlog.h>

namespace MapEditor::Services {
namespace {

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
                          const ClientDataService *client_data,
                          const Domain::ClientVersion *client_version,
                          bool detect_format_from_file_only) {
  IO::FormatDetectionInput det_in;
  det_in.otbm_path = path;
  det_in.header = header;
  if (!detect_format_from_file_only) {
    if (client_data) {
      det_in.client_data_source = client_data->getDataSource();
      det_in.detected_fluid_mapping = client_data->getDetectedFluidMapping();
    } else if (client_version) {
      det_in.client_data_source = client_version->getDataSource();
    }
  }
  return det_in;
}

[[nodiscard]] Domain::EffectiveFormatRules
resolvePreReadOtbmRules(const std::filesystem::path &path,
                        const IO::OtbmResult &header,
                        const ClientDataService *client_data,
                        const Domain::ClientVersion *client_version,
                        const IO::ZoneCodecRegistry &zone_codecs,
                        bool detect_format_from_file_only) {
  const auto detected = IO::MapFormatDetector::detect(
      buildFormatDetectionInput(path, header, client_data, client_version,
                                detect_format_from_file_only),
      zone_codecs);
  return Domain::resolveFormatRules(
      detected.toProfile(),
      detect_format_from_file_only ? nullptr : client_version,
      header.version.client_version_major, header.version.client_version_minor);
}

[[nodiscard]] Domain::MapFormatProfile
detectPostReadFormatProfile(const std::filesystem::path &path,
                            const IO::OtbmReadResult &otbm_result,
                            const ClientDataService *client_data,
                            const Domain::ClientVersion *client_version,
                            const IO::ZoneCodecRegistry &zone_codecs,
                            bool detect_format_from_file_only,
                            std::vector<std::string> &warnings) {
  const auto detected = IO::MapFormatDetector::detect(
      buildFormatDetectionInput(path, buildDetectionHeaderFromRead(otbm_result),
                                client_data, client_version,
                                detect_format_from_file_only),
      zone_codecs);
  Utils::appendUniqueStrings(warnings, detected.warnings);
  Domain::MapFormatProfile profile = detected.toProfile();
  // When the file itself explicitly identifies a different server family than
  // the currently loaded client (e.g. importing a TFS map into a Canary
  // workspace), keep the file's own family fluid mapping so downstream fluid
  // translation converts subtypes accurately.
  if (!detect_format_from_file_only && client_data &&
      profile.source == Domain::FormatDetectionSource::DetectedFromFile &&
      profile.server_family !=
          Domain::inferServerFamily(client_data->getDataSource())) {
    profile.fluid_mapping = Domain::defaultFluidForFamily(profile.server_family);
  }
  return profile;
}

} // namespace

size_t MapOtbmLoadService::reconstructOptionalBorderFlags(
    Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry) {
  size_t reconstructed = 0;
  map.forEachTileMutable([&](Domain::Tile *tile) {
    if (!tile || tile->hasOptionalBorder()) {
      return;
    }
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

Domain::Position
MapOtbmLoadService::findCameraCenter(const Domain::ChunkedMap &map) {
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

OtbmMapLoadResult MapOtbmLoadService::load(const OtbmMapLoadRequest &request) {
  OtbmMapLoadResult result;

  if (request.path.empty()) {
    result.error = "OTBM map path is empty";
    return result;
  }

  auto isCancelled = [&]() noexcept {
    return request.is_cancelled && request.is_cancelled();
  };
  if (isCancelled()) {
    result.cancelled = true;
    result.error = "Map loading cancelled";
    return result;
  }

  if (request.preloaded_header.has_value() &&
      request.preloaded_header->success) {
    result.header = *request.preloaded_header;
  } else {
    result.header = IO::OtbmReader::readHeader(request.path);
    if (!result.header.success) {
      result.error = result.header.error.empty()
                         ? "Failed to read OTBM map header"
                         : result.header.error;
      return result;
    }
  }

  std::optional<IO::ZoneCodecRegistry> default_codecs;
  const IO::ZoneCodecRegistry &zone_codecs =
      IO::resolveZoneCodecRegistry(request.zone_codecs, default_codecs);

  const Domain::EffectiveFormatRules pre_rules = resolvePreReadOtbmRules(
      request.path, result.header, request.client_data, request.client_version,
      zone_codecs, request.detect_format_from_file_only);

  IO::OtbmReadOptions read_opts;
  read_opts.client_data = request.client_data
                              ? &request.client_data->getItemDefinitionStore()
                              : nullptr;
  read_opts.rules = pre_rules;
  read_opts.zone_codecs = &zone_codecs;
  read_opts.is_cancelled = request.is_cancelled;
  if (request.progress) {
    read_opts.progress = [&request](int percent, const std::string &status) {
      const int scaled = (std::clamp(percent, 0, 100) * 75) / 100;
      request.progress(scaled, status);
    };
  } else {
    read_opts.progress = [](int percent, const std::string &status) {
      spdlog::debug("Map load: {}% - {}", percent, status);
    };
  }

  IO::OtbmReadResult otbm_result = IO::OtbmReader::read(request.path, read_opts);
  Utils::appendUniqueStrings(result.warnings, otbm_result.warnings);

  if (otbm_result.cancelled || isCancelled()) {
    result.cancelled = true;
    result.error = "Map loading cancelled";
    return result;
  }

  if (!otbm_result.success || !otbm_result.map) {
    result.error = otbm_result.error.empty() ? "Failed to read OTBM map"
                                             : otbm_result.error;
    spdlog::error("Failed to load map: {}", result.error);
    return result;
  }

  auto loaded_map = std::move(otbm_result.map);

  result.header.saw_canary_tile_zones =
      result.header.saw_canary_tile_zones || otbm_result.saw_canary_tile_zones;
  result.header.saw_tfs_tile_zones =
      result.header.saw_tfs_tile_zones || otbm_result.saw_tfs_tile_zones;
  if (!otbm_result.seen_custom_zone_systems.empty()) {
    result.header.seen_custom_zone_systems =
        otbm_result.seen_custom_zone_systems;
  }

  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = otbm_result.version.otbm_version;
  map_version.client_version = request.map_client_version;
  map_version.items_major_version = otbm_result.version.client_version_major;
  map_version.items_minor_version = otbm_result.version.client_version_minor;
  loaded_map->setVersion(map_version);

  loaded_map->setFilename(Utils::fromUtf8Path(request.path));
  loaded_map->setName(Utils::fromUtf8Path(request.path.stem()));

  const Domain::MapFormatProfile detected_profile = detectPostReadFormatProfile(
      request.path, otbm_result, request.client_data, request.client_version,
      zone_codecs, request.detect_format_from_file_only, result.warnings);
  loaded_map->setFormatProfile(detected_profile);

  if (request.progress) {
    request.progress(78, "Loading sidecars (spawns, houses, zones)...");
  }

  result.sidecars = MapSidecarLoader::loadAll(
      request.path, *loaded_map,
      SidecarLoadOptions{
          .zone_codecs = &zone_codecs,
          .client_data = request.client_data,
          .scan_map_local_creatures = request.scan_map_local_creatures,
          .is_cancelled = request.is_cancelled,
      },
      result.warnings);

  if (result.sidecars.cancelled || isCancelled()) {
    result.cancelled = true;
    result.error = "Map loading cancelled";
    return result;
  }

  if (request.progress) {
    request.progress(95, "Finalizing loaded map...");
  }

  if (request.client_data &&
      request.client_data->getItemDefinitionStore().hasBorderBindings()) {
    result.optional_borders_reconstructed = otbm_result.optional_border_tiles;
  } else if (request.brush_registry) {
    result.optional_borders_reconstructed =
        reconstructOptionalBorderFlags(*loaded_map, *request.brush_registry);
    if (result.optional_borders_reconstructed > 0) {
      spdlog::debug(
          "[MapOtbmLoadService] Reconstructed optional border flags on {} tiles",
          result.optional_borders_reconstructed);
    }
  }

  result.tile_count = otbm_result.tile_count;
  result.camera_center = findCameraCenter(*loaded_map);
  result.map = std::move(loaded_map);
  result.success = true;
  if (request.progress) {
    request.progress(100, "Map loaded");
  }
  return result;
}

} // namespace MapEditor::Services
