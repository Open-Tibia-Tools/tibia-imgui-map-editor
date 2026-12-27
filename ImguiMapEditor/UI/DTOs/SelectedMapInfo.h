#pragma once

#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include <cstdint>
#include <optional>
#include <string>

namespace MapEditor {
namespace UI {

/**
 * Selected map metadata display
 */
struct SelectedMapInfo {
  std::string name;
  std::string description;          // Map description from OTBM
  uint32_t width = 0;               // Map width in tiles
  uint32_t height = 0;              // Map height in tiles
  uint32_t client_version = 0;      // Client version (e.g., 860 = 8.60)
  uint32_t otbm_version = 0;        // OTBM format version (0-5 = v1..v6)
  uint32_t items_major_version = 0; // OTB items major version
  uint32_t items_minor_version = 0; // OTB items minor version (raw from file)
  std::string house_file;           // House XML filename
  std::string spawn_file;           // Spawn XML filename
  std::string monster_file;         // Split monster spawn XML filename
  std::string npc_file;             // Split NPC spawn XML filename
  std::string zone_file;            // Canary zones XML filename
  std::string created;              // Creation/last modified date
  bool is_compressed = false;       // GZIP compressed OTBM
  bool is_sec = false;              // True when directory is a .sec map
  bool valid = false;

  // 3-axis format summary fields (populated explicitly by detector/controller
  // or inferred cleanly via resolveFormatProfile() when left unset).
  std::optional<Domain::ServerFamily> server_family;
  std::optional<bool> use_attribute_map;
  std::optional<Domain::SpawnStorageMode> spawn_mode;
  Domain::ZoneSystemId zone_system_id;
  std::string format_summary;

  [[nodiscard]] uint32_t displayOtbmVersion() const noexcept {
    return otbm_version <= Domain::kOtbmVersionMax ? otbm_version + 1u
                                                   : otbm_version;
  }

  [[nodiscard]] Domain::MapFormatProfile resolveFormatProfile() const noexcept {
    Domain::MapFormatProfile profile{};
    if (is_sec) {
      profile.container_format = Domain::MapContainerFormat::Sec;
      profile.server_family =
          server_family.value_or(Domain::ServerFamily::Srv);
      profile.fluid_mapping = Domain::FluidMapping::Srv;
      return profile;
    }

    profile.container_format = Domain::MapContainerFormat::Otbm;
    profile.otbm_version = Domain::otbmVersionFromRaw(otbm_version);
    profile.compress_gzip = is_compressed;

    const bool has_split_files = !npc_file.empty() || !monster_file.empty();
    profile.spawn_mode =
        spawn_mode.value_or(has_split_files
                                ? Domain::SpawnStorageMode::SplitMonsterNpc
                                : Domain::SpawnStorageMode::Unified);
    profile.spawn_codec_id =
        profile.usesSplitSpawns()
            ? std::string(Domain::SpawnCodecs::kCanarySplit)
            : std::string(Domain::SpawnCodecs::kTfsUnified);

    if (!zone_system_id.empty()) {
      profile.zone_system_id = zone_system_id;
    } else if (!zone_file.empty()) {
      profile.zone_system_id = std::string(Domain::ZoneSystems::kCanary);
    }

    if (server_family.has_value()) {
      profile.server_family = *server_family;
    } else {
      const bool looks_canary =
          is_compressed || profile.otbm_version == Domain::OtbmVersion::V5 ||
          profile.otbm_version == Domain::OtbmVersion::V6 ||
          items_major_version >= 4u ||
          (items_major_version == 0u && items_minor_version == 0u &&
           client_version >= 1200u) ||
          has_split_files || !zone_file.empty() ||
          profile.zone_system_id == Domain::ZoneSystems::kCanary;
      profile.server_family = looks_canary ? Domain::ServerFamily::Canary
                                           : Domain::ServerFamily::Tfs;
    }

    profile.use_attribute_map = use_attribute_map.value_or(
        profile.server_family == Domain::ServerFamily::Canary &&
        !is_compressed);
    if (profile.server_family == Domain::ServerFamily::Canary) {
      profile.fluid_mapping = Domain::FluidMapping::Canary;
    } else if (profile.server_family == Domain::ServerFamily::Srv) {
      profile.fluid_mapping = Domain::FluidMapping::Srv;
    } else {
      profile.fluid_mapping = Domain::FluidMapping::Tfs;
    }
    return profile;
  }
};

} // namespace UI
} // namespace MapEditor
