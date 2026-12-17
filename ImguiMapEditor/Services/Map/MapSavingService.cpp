#include "MapSavingService.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/HouseXmlWriter.h"
#include "IO/SpawnXmlWriter.h"
#include "IO/WaypointXmlWriter.h"
#include "IO/ZonesXmlWriter.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/OtbmSettings.h"
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor::Services {
namespace {

std::filesystem::path resolveSidecarPath(const std::filesystem::path& map_path,
                                         const std::string& configured,
                                         const std::string& fallback_filename) {
    const std::string& raw = configured.empty() ? fallback_filename : configured;
    std::filesystem::path child(std::u8string_view(
        reinterpret_cast<const char8_t*>(raw.data()), raw.size()));
    if (raw.find("..") != std::string::npos || child.is_absolute() ||
        child.has_root_directory()) {
        child = child.filename();
    }
    return map_path.parent_path() / child;
}

bool mapHasSpawns(const Domain::ChunkedMap& map) {
    bool found = false;
    map.forEachTile([&found](const Domain::Tile* tile) {
        if (!found && tile && (tile->hasSpawn() || tile->hasCreature())) {
            found = true;
        }
    });
    return found;
}

} // namespace

MapSavingService::MapSavingService(ClientDataService* client_data,
                                   const OtbmSettings* otbm_settings)
    : client_data_(client_data), otbm_settings_(otbm_settings) {
}

MapSaveResult MapSavingService::save(
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map,
    SaveProgressCallback progress
) {
    MapSaveResult result;

    auto raw_version = map.getVersion().otbm_version;
    IO::OtbmVersion version = IO::OtbmVersion::V4;
    if (raw_version <= static_cast<uint32_t>(IO::OtbmVersion::V5)) {
        version = static_cast<IO::OtbmVersion>(raw_version);
    } else {
        spdlog::warn("Invalid OTBM version {}, clamping to V4", raw_version);
    }

    Domain::OtbmWriteTarget waypoint_target = Domain::OtbmWriteTarget::Otbm;
    if (otbm_settings_) {
        waypoint_target = otbm_settings_->waypoint_write;
    }

    auto otbm_result = IO::OtbmWriter::write(
        path,
        map,
        version,
        client_data_ ? &client_data_->getItemDefinitionStore() : nullptr,
        IO::OtbmConversionMode::None,
        waypoint_target,
        [&progress](int percent, const std::string& status) {
            if (progress) {
                progress(percent * 80 / 100, status);
            }
        }
    );

    if (!otbm_result.success) {
        result.error = otbm_result.error;
        return result;
    }

    result.tiles_saved = otbm_result.tiles_written;
    result.items_saved = otbm_result.items_written;

    const std::string stem = path.stem().string();

    if (save_houses_) {
        const std::string& house_file = map.getHouseFile();
        if (!house_file.empty() || !map.getHouses().empty()) {
            if (progress) progress(85, "Writing houses...");

            auto house_path = resolveSidecarPath(path, house_file, stem + "-house.xml");
            if (!IO::HouseXmlWriter::write(house_path, map)) {
                result.error = "Failed to write house file";
                return result;
            }
        }
    }

    if (save_spawns_) {
        const bool has_spawns = mapHasSpawns(map);
        if (version == IO::OtbmVersion::V5) {
            const std::string& monster_file = map.getSpawnFile();
            const std::string& npc_file = map.getNpcFile();
            if (!monster_file.empty() || !npc_file.empty() || has_spawns) {
                if (progress) progress(90, "Writing monster & NPC spawns...");

                auto monster_path = resolveSidecarPath(path, monster_file, stem + "-monster.xml");
                if (!IO::SpawnXmlWriter::write(monster_path, map,
                                               IO::SpawnKindFilter::MonstersOnly)) {
                    result.error = "Failed to write monster spawn file";
                    return result;
                }

                auto npc_path = resolveSidecarPath(path, npc_file, stem + "-npc.xml");
                if (!IO::SpawnXmlWriter::write(npc_path, map,
                                               IO::SpawnKindFilter::NpcsOnly)) {
                    result.error = "Failed to write NPC spawn file";
                    return result;
                }
            }
        } else {
            const std::string& spawn_file = map.getSpawnFile();
            if (!spawn_file.empty() || has_spawns) {
                if (progress) progress(92, "Writing spawns...");

                auto spawn_path = resolveSidecarPath(path, spawn_file, stem + "-spawn.xml");
                if (!IO::SpawnXmlWriter::write(spawn_path, map, IO::SpawnKindFilter::All)) {
                    result.error = "Failed to write spawn file";
                    return result;
                }
            }
        }
    }

    if (version == IO::OtbmVersion::V5) {
        const std::string& zone_file = map.getZoneFile();
        if (!zone_file.empty() || !map.getZones().empty()) {
            if (progress) progress(95, "Writing zones...");

            auto zone_path = resolveSidecarPath(path, zone_file, stem + "-zones.xml");
            if (!IO::ZonesXmlWriter::write(zone_path, map)) {
                result.error = "Failed to write zones file";
                return result;
            }
        }
    }

    if (waypoint_target == Domain::OtbmWriteTarget::Xml) {
        const auto& waypoints = map.getWaypoints();
        if (!waypoints.empty()) {
            if (progress) progress(97, "Writing waypoints...");

            auto waypoint_path = path.parent_path() / (stem + "-waypoints.xml");
            if (!IO::WaypointXmlWriter::write(waypoint_path, map)) {
                result.error = "Failed to write waypoint file";
                return result;
            }
        }
    }

    if (progress) progress(100, "Complete");

    result.success = true;
    return result;
}

} // namespace MapEditor::Services
