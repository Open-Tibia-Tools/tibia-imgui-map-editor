#include "MapSavingService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "IO/AtomicFile.h"
#include "IO/HouseXmlWriter.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/SidecarPathUtils.h"
#include "IO/SpawnXmlWriter.h"
#include "IO/WaypointXmlWriter.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/OtbmSettings.h"
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <vector>

namespace MapEditor::Services {
namespace {

bool isRegularFile(const std::filesystem::path& path) {
    std::error_code ec;
    return !path.empty() && std::filesystem::is_regular_file(path, ec);
}

std::filesystem::path resolveSidecarPath(
    const std::filesystem::path& map_path,
    const std::string& configured,
    const std::string& fallback_filename,
    std::vector<std::string>& warnings,
    const char* label
) {
    if (!configured.empty()) {
        const std::string safe_rel = IO::serializeSafeRelativeSidecar(configured);
        if (!safe_rel.empty()) {
            return map_path.parent_path() / IO::toUtf8Path(safe_rel);
        }
        const std::string msg =
            std::string("Unsafe ") + label + " sidecar path '" + configured +
            "'; falling back to '" + fallback_filename + "'";
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
    }
    return map_path.parent_path() / IO::toUtf8Path(fallback_filename);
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

struct SidecarSnapshot {
    std::string spawn_file;
    std::string monster_file;
    std::string npc_file;
    std::string house_file;
    std::string zone_file;
    std::string waypoint_file;

    explicit SidecarSnapshot(const Domain::ChunkedMap& map)
        : spawn_file(map.getSpawnFile()),
          monster_file(map.getMonsterFile()),
          npc_file(map.getNpcFile()),
          house_file(map.getHouseFile()),
          zone_file(map.getZoneFile()),
          waypoint_file(map.getWaypointFile()) {}

    void restore(Domain::ChunkedMap& map) const {
        map.setSpawnFile(spawn_file);
        map.setMonsterFile(monster_file);
        map.setNpcFile(npc_file);
        map.setHouseFile(house_file);
        map.setZoneFile(zone_file);
        map.setWaypointFile(waypoint_file);
    }
};

} // namespace

MapSavingService::MapSavingService(ClientDataService* client_data,
                                   const OtbmSettings* otbm_settings,
                                   const IO::ZoneCodecRegistry* zone_codecs)
    : client_data_(client_data), otbm_settings_(otbm_settings),
      zone_codecs_(zone_codecs) {}

MapSaveResult MapSavingService::save(
    const std::filesystem::path& path,
    Domain::ChunkedMap& map,
    SaveProgressCallback progress
) {
    const std::unique_ptr<IO::ZoneCodecRegistry> owned_default_codecs =
        zone_codecs_ ? nullptr
                     : std::make_unique<IO::ZoneCodecRegistry>(
                           IO::ZoneCodecRegistry::createDefault());
    const IO::ZoneCodecRegistry* effective_codecs =
        zone_codecs_ ? zone_codecs_ : owned_default_codecs.get();

    const SidecarSnapshot prev(map);
    const std::string stem = IO::fromUtf8Path(path.stem());
    const bool split_spawns = map.getFormatProfile().usesSplitSpawns();
    const auto* zone_store = map.getZoneStore();
    const IO::IZoneCodec* active_zone_codec =
        (zone_store && effective_codecs)
            ? effective_codecs->find(zone_store->systemId())
            : nullptr;
    const Domain::OtbmWriteTarget waypoint_target =
        otbm_settings_ ? otbm_settings_->waypoint_write : Domain::OtbmWriteTarget::Otbm;

    if (save_houses_ && map.getHouseFile().empty() && !map.getHouses().empty()) {
        map.setHouseFile(stem + "-house.xml");
    }

    if (save_spawns_) {
        const bool has_spawns = mapHasSpawns(map);
        if (split_spawns) {
            const bool need_split = !map.getMonsterFile().empty() ||
                                    !map.getNpcFile().empty() ||
                                    !map.getSpawnFile().empty() || has_spawns;
            if (need_split) {
                if (map.getMonsterFile().empty()) {
                    map.setMonsterFile(stem + "-monster.xml");
                }
                if (map.getNpcFile().empty()) {
                    map.setNpcFile(stem + "-npc.xml");
                }
            }
        } else if (map.getSpawnFile().empty() && has_spawns) {
            map.setSpawnFile(stem + "-spawn.xml");
        }
    }

    if (active_zone_codec && zone_store && map.getZoneFile().empty() &&
        active_zone_codec->wantsSidecarWrite(map, *zone_store)) {
        const std::string default_zf =
            active_zone_codec->defaultSidecarFilename(stem);
        if (!default_zf.empty()) {
            map.setZoneFile(default_zf);
        }
    }

    if (waypoint_target == Domain::OtbmWriteTarget::Xml ||
        waypoint_target == Domain::OtbmWriteTarget::Both) {
        if (map.getWaypointFile().empty()) {
            const std::string default_wp = stem + "-waypoint.xml";
            const auto wp_path = path.parent_path() / IO::toUtf8Path(default_wp);
            if (!map.getWaypoints().empty() || isRegularFile(wp_path)) {
                map.setWaypointFile(default_wp);
            }
        }
    }

    MapSaveResult result = saveImpl(path, map, std::move(progress));
    if (!result.success) {
        prev.restore(map);
    }
    return result;
}

MapSaveResult MapSavingService::save(
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map,
    SaveProgressCallback progress
) {
    return saveImpl(path, map, std::move(progress));
}

MapSaveResult MapSavingService::saveImpl(
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map,
    SaveProgressCallback progress
) {
    MapSaveResult result;

    const uint32_t raw_version = map.getVersion().otbm_version;
    const auto version = static_cast<IO::OtbmVersion>(raw_version);
    if (raw_version > static_cast<uint32_t>(IO::OtbmVersion::V5)) {
        const std::string msg =
            "Map uses unrecognized OTBM version " + std::to_string(raw_version) +
            "; preserving raw version value";
        spdlog::warn("{}", msg);
        result.warnings.push_back(msg);
    }

    const std::unique_ptr<IO::ZoneCodecRegistry> owned_default_codecs =
        zone_codecs_ ? nullptr
                     : std::make_unique<IO::ZoneCodecRegistry>(
                           IO::ZoneCodecRegistry::createDefault());
    const IO::ZoneCodecRegistry* effective_codecs =
        zone_codecs_ ? zone_codecs_ : owned_default_codecs.get();

    const Domain::OtbmWriteTarget waypoint_target =
        otbm_settings_ ? otbm_settings_->waypoint_write : Domain::OtbmWriteTarget::Otbm;
    const std::string stem = IO::fromUtf8Path(path.stem());
    const bool split_spawns = map.getFormatProfile().usesSplitSpawns();
    const auto* zone_store = map.getZoneStore();
    const IO::IZoneCodec* active_zone_codec =
        (zone_store && effective_codecs)
            ? effective_codecs->find(zone_store->systemId())
            : nullptr;

    IO::AtomicFileTransaction tx;
    tx.setCrashMarker(IO::appendUtf8Suffix(path, ".saving.txt"),
                      "Saving " + IO::fromUtf8Path(path));

    std::string stage_err;
    const auto staged_otbm = tx.stagePath(path, &stage_err);
    if (staged_otbm.empty()) {
        result.error = stage_err.empty() ? "Failed to stage OTBM output file" : stage_err;
        return result;
    }

    IO::OtbmWriteOptions write_options;
    write_options.use_otb_magic = otbm_settings_ ? otbm_settings_->use_otb_magic : false;
    write_options.compress_gzip = map.isCompressed();
    write_options.zone_codecs = effective_codecs;

    auto otbm_result = IO::OtbmWriter::write(
        staged_otbm,
        map,
        version,
        client_data_ ? &client_data_->getItemDefinitionStore() : nullptr,
        IO::OtbmConversionMode::None,
        waypoint_target,
        [&progress](int percent, const std::string& status) {
            if (progress) {
                progress(percent * 80 / 100, status);
            }
        },
        write_options
    );

    result.warnings.insert(result.warnings.end(),
                           otbm_result.warnings.begin(),
                           otbm_result.warnings.end());
    result.invalid_generic_attrs = otbm_result.invalid_generic_attrs;

    if (!otbm_result.success) {
        result.error = otbm_result.error;
        return result;
    }

    tx.registerTarget(path, staged_otbm);
    result.tiles_saved = otbm_result.tiles_written;
    result.items_saved = otbm_result.items_written;

    auto stageAndWrite = [&](const std::filesystem::path& target,
                             const char* label,
                             auto&& write_fn) -> bool {
        std::string err;
        const auto staged = tx.stagePath(target, &err);
        if (staged.empty()) {
            result.error = err.empty()
                ? (std::string("Failed to stage ") + label)
                : err;
            return false;
        }
        if (!write_fn(staged, &err)) {
            result.error = err.empty()
                ? (std::string("Failed to write ") + label)
                : err;
            return false;
        }
        tx.registerTarget(target, staged);
        return true;
    };

    if (save_houses_) {
        const std::string& house_file = map.getHouseFile();
        if (!house_file.empty() || !map.getHouses().empty()) {
            if (progress) progress(85, "Writing houses...");
            const auto house_path = resolveSidecarPath(
                path, house_file, stem + "-house.xml", result.warnings, "house");
            if (!stageAndWrite(house_path, "house file",
                               [&](const std::filesystem::path& p, std::string* err) {
                                   return IO::HouseXmlWriter::write(p, map, err);
                               })) {
                return result;
            }
        }
    }

    if (save_spawns_) {
        const bool has_spawns = mapHasSpawns(map);
        if (split_spawns) {
            const std::string& monster_file = map.getMonsterFile();
            const std::string& npc_file = map.getNpcFile();
            if (!monster_file.empty() || !npc_file.empty() ||
                !map.getSpawnFile().empty() || has_spawns) {
                if (progress) progress(90, "Writing monster & NPC spawns...");
                const auto monster_path = resolveSidecarPath(
                    path, monster_file, stem + "-monster.xml", result.warnings, "monster");
                if (!stageAndWrite(monster_path, "monster spawn file",
                                   [&](const std::filesystem::path& p, std::string* err) {
                                       return IO::SpawnXmlWriter::write(
                                           p, map, IO::SpawnKindFilter::MonstersOnly, err);
                                   })) {
                    return result;
                }

                const auto npc_path = resolveSidecarPath(
                    path, npc_file, stem + "-npc.xml", result.warnings, "NPC");
                if (!stageAndWrite(npc_path, "NPC spawn file",
                                   [&](const std::filesystem::path& p, std::string* err) {
                                       return IO::SpawnXmlWriter::write(
                                           p, map, IO::SpawnKindFilter::NpcsOnly, err);
                                   })) {
                    return result;
                }
            }
        } else {
            const std::string& spawn_file = map.getSpawnFile();
            if (!spawn_file.empty() || has_spawns) {
                if (progress) progress(92, "Writing spawns...");
                const auto spawn_path = resolveSidecarPath(
                    path, spawn_file, stem + "-spawn.xml", result.warnings, "spawn");
                if (!stageAndWrite(spawn_path, "spawn file",
                                   [&](const std::filesystem::path& p, std::string* err) {
                                       return IO::SpawnXmlWriter::write(
                                           p, map, IO::SpawnKindFilter::All, err);
                                   })) {
                    return result;
                }
            }
        }
    }

    if (active_zone_codec && zone_store &&
        active_zone_codec->wantsSidecarWrite(map, *zone_store)) {
        const std::string default_zf =
            active_zone_codec->defaultSidecarFilename(stem);
        if (!default_zf.empty()) {
            if (progress) progress(95, "Writing zones...");
            const auto zone_path = resolveSidecarPath(
                path, map.getZoneFile(), default_zf, result.warnings, "zones");
            if (!stageAndWrite(zone_path, "zones file",
                               [&](const std::filesystem::path& p, std::string* err) {
                                   std::string zerr;
                                   const bool ok = active_zone_codec->writeSidecar(
                                       p, map, *zone_store, zerr);
                                   if (!ok && err) *err = std::move(zerr);
                                   return ok;
                               })) {
                return result;
            }
        }
    }

    if (waypoint_target == Domain::OtbmWriteTarget::Xml ||
        waypoint_target == Domain::OtbmWriteTarget::Both) {
        const std::string& wp_file = map.getWaypointFile();
        const auto waypoint_path = resolveSidecarPath(
            path, wp_file, stem + "-waypoint.xml", result.warnings, "waypoint");
        if (!map.getWaypoints().empty() || !wp_file.empty() || isRegularFile(waypoint_path)) {
            if (progress) progress(97, "Writing waypoints...");
            if (!stageAndWrite(waypoint_path, "waypoint file",
                               [&](const std::filesystem::path& p, std::string* err) {
                                   return IO::WaypointXmlWriter::write(p, map, err);
                               })) {
                return result;
            }
        }
    }

    const auto commit_res = tx.commit(true);
    if (!commit_res.ok) {
        result.error = commit_res.error.empty()
            ? "Failed to commit atomic map save"
            : commit_res.error;
        return result;
    }

    if (progress) progress(100, "Complete");
    result.success = true;
    return result;
}

} // namespace MapEditor::Services
