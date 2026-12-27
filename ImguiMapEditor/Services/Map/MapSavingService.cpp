#include "MapSavingService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/OtbmVersion.h"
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
#include <algorithm>
#include <memory>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <vector>

namespace MapEditor::Services {
namespace {

void appendUniqueWarnings(std::vector<std::string> &dest,
                          const std::vector<std::string> &src) {
  for (const auto &msg : src) {
    if (!msg.empty() &&
        std::find(dest.begin(), dest.end(), msg) == dest.end()) {
      dest.push_back(msg);
    }
  }
}

bool isRegularFile(const std::filesystem::path &path) {
  std::error_code ec;
  return !path.empty() && std::filesystem::is_regular_file(path, ec);
}

std::string resolveSafeSidecarFilename(const std::string &configured,
                                       const std::string &fallback_filename,
                                       std::vector<std::string> &warnings,
                                       const char *label) {
  if (!configured.empty()) {
    const std::string safe_rel = IO::serializeSafeRelativeSidecar(configured);
    if (!safe_rel.empty()) {
      return safe_rel;
    }
    const std::string msg =
        std::string("Unsafe ") + label + " sidecar path '" + configured +
        "'; falling back to '" + fallback_filename + "'";
    spdlog::warn("{}", msg);
    warnings.push_back(msg);
  }
  return fallback_filename;
}

bool mapHasSpawns(const Domain::ChunkedMap &map) {
  if (!map.getOpaqueSpawnXml().empty()) {
    return true;
  }
  bool found = false;
  map.forEachTile([&found](const Domain::Tile *tile) {
    if (!found && tile && (tile->hasSpawn() || tile->hasCreature())) {
      found = true;
    }
  });
  return found;
}

[[nodiscard]] Domain::EffectiveFormatRules
resolveSaveRules(const Domain::ChunkedMap &map,
                 const Domain::ClientVersion *client_version) noexcept {
  const Domain::ClientVersion *effective_client =
      (client_version &&
       Domain::inferServerFamily(client_version->getDataSource()) ==
           map.getFormatProfile().server_family)
          ? client_version
          : nullptr;
  return Domain::resolveFormatRules(map.getFormatProfile(), effective_client,
                                    map.getVersion().items_major_version,
                                    map.getVersion().items_minor_version);
}

struct SidecarSnapshot {
  std::string spawn_file;
  std::string monster_file;
  std::string npc_file;
  std::string house_file;
  std::string zone_file;
  std::string waypoint_file;

  explicit SidecarSnapshot(const Domain::ChunkedMap &map)
      : spawn_file(map.getSpawnFile()), monster_file(map.getMonsterFile()),
        npc_file(map.getNpcFile()), house_file(map.getHouseFile()),
        zone_file(map.getZoneFile()), waypoint_file(map.getWaypointFile()) {}

  void restore(Domain::ChunkedMap &map) const {
    map.setSpawnFile(spawn_file);
    map.setMonsterFile(monster_file);
    map.setNpcFile(npc_file);
    map.setHouseFile(house_file);
    map.setZoneFile(zone_file);
    map.setWaypointFile(waypoint_file);
  }
};

void applyPlannedSidecarsToMap(Domain::ChunkedMap &map,
                               const PlannedSidecars &planned) {
  if (planned.write_houses && map.getHouseFile().empty()) {
    map.setHouseFile(planned.house_file);
  }
  if (planned.write_split_spawns) {
    if (map.getMonsterFile().empty()) {
      map.setMonsterFile(planned.monster_file);
    }
    if (map.getNpcFile().empty()) {
      map.setNpcFile(planned.npc_file);
    }
  } else if (planned.write_unified_spawns && map.getSpawnFile().empty()) {
    map.setSpawnFile(planned.spawn_file);
  }
  if (planned.write_zones && map.getZoneFile().empty()) {
    map.setZoneFile(planned.zone_file);
  }
  if (planned.write_waypoints && map.getWaypointFile().empty()) {
    map.setWaypointFile(planned.waypoint_file);
  }
}

} // namespace

MapSavingService::MapSavingService(ClientDataService *client_data,
                                   const OtbmSettings *otbm_settings,
                                   const IO::ZoneCodecRegistry *zone_codecs)
    : client_data_(client_data), otbm_settings_(otbm_settings),
      zone_codecs_(zone_codecs) {}

PlannedSidecars MapSavingService::planSidecars(
    const std::filesystem::path &logical_otbm_path,
    const Domain::ChunkedMap &map, const Domain::EffectiveFormatRules &rules,
    const SidecarPlanOptions &options,
    const IO::ZoneCodecRegistry *zone_codecs) {
  PlannedSidecars plan;
  const std::filesystem::path dir = logical_otbm_path.parent_path();
  const std::string stem = IO::fromUtf8Path(logical_otbm_path.stem());
  const Domain::MapFormatProfile &effective_profile =
      options.profile_override ? *options.profile_override
                               : map.getFormatProfile();
  const bool fresh = options.derive_fresh_sidecar_names;
  plan.split_spawns = effective_profile.usesSplitSpawns();

  const auto *raw_zone_store = map.getZoneStore();
  const Domain::IZoneStore *zone_store = nullptr;
  if (effective_profile.hasZones() && zone_codecs) {
    plan.active_zone_codec =
        zone_codecs->find(effective_profile.zone_system_id);
    if (raw_zone_store &&
        raw_zone_store->systemId() == effective_profile.zone_system_id) {
      zone_store = raw_zone_store;
    }
  }

  const std::string configured_house = fresh ? std::string() : map.getHouseFile();
  if (options.save_houses &&
      (!configured_house.empty() || !map.getHouses().empty())) {
    plan.house_file = resolveSafeSidecarFilename(
        configured_house, stem + "-house.xml", plan.warnings, "house");
    plan.house_path = dir / IO::toUtf8Path(plan.house_file);
    plan.write_houses = true;
  }

  if (options.save_spawns) {
    const bool has_spawns = mapHasSpawns(map);
    const std::string cfg_monster = fresh ? std::string() : map.getMonsterFile();
    const std::string cfg_npc = fresh ? std::string() : map.getNpcFile();
    const std::string cfg_spawn = fresh ? std::string() : map.getSpawnFile();
    if (plan.split_spawns) {
      if (!cfg_monster.empty() || !cfg_npc.empty() || !cfg_spawn.empty() ||
          has_spawns) {
        plan.monster_file = resolveSafeSidecarFilename(
            cfg_monster, stem + "-monster.xml", plan.warnings, "monster");
        plan.npc_file = resolveSafeSidecarFilename(
            cfg_npc, stem + "-npc.xml", plan.warnings, "NPC");
        plan.monster_path = dir / IO::toUtf8Path(plan.monster_file);
        plan.npc_path = dir / IO::toUtf8Path(plan.npc_file);
        plan.write_split_spawns = true;
      }
    } else if (!cfg_spawn.empty() || has_spawns) {
      plan.spawn_file = resolveSafeSidecarFilename(
          cfg_spawn, stem + "-spawn.xml", plan.warnings, "spawn");
      plan.spawn_path = dir / IO::toUtf8Path(plan.spawn_file);
      plan.write_unified_spawns = true;
    }
  }

  if (plan.active_zone_codec) {
    std::unique_ptr<Domain::IZoneStore> fallback_store;
    const Domain::IZoneStore *effective_zone_store = zone_store;
    if (!effective_zone_store) {
      fallback_store = plan.active_zone_codec->createEmptyStore();
      effective_zone_store = fallback_store.get();
    }
    const bool wants_sidecar =
        (effective_zone_store &&
         plan.active_zone_codec->wantsSidecarWrite(map, *effective_zone_store)) ||
        (fresh &&
         effective_profile.zone_system_id == Domain::ZoneSystems::kCanary);
    if (wants_sidecar) {
      const std::string default_zf =
          plan.active_zone_codec->defaultSidecarFilename(stem);
      const std::string cfg_zone = fresh ? std::string() : map.getZoneFile();
      if (!default_zf.empty()) {
        const bool is_canary_zone =
            (plan.active_zone_codec->systemId() == Domain::ZoneSystems::kCanary);
        if (is_canary_zone && !rules.allow_ext_zone_file_24) {
          plan.warnings.push_back(
              "Omitted OTBM_ATTR_EXT_ZONE_FILE (24) because target " +
              std::string(Domain::serverFamilyDisplayName(rules.server_family)) +
              " server family rejects attribute 24.");
          if (zone_store && !zone_store->empty()) {
            plan.zone_file = resolveSafeSidecarFilename(
                cfg_zone, default_zf, plan.warnings, "zones");
            plan.zone_path = dir / IO::toUtf8Path(plan.zone_file);
            plan.write_zones = true;
          }
        } else {
          plan.zone_file = resolveSafeSidecarFilename(
              cfg_zone, default_zf, plan.warnings, "zones");
          plan.zone_path = dir / IO::toUtf8Path(plan.zone_file);
          plan.write_zones = true;
        }
      }
    }
  }

  if (options.waypoint_target == Domain::OtbmWriteTarget::Xml ||
      options.waypoint_target == Domain::OtbmWriteTarget::Both) {
    const std::string cfg_wp = fresh ? std::string() : map.getWaypointFile();
    const std::string wp_rel = resolveSafeSidecarFilename(
        cfg_wp, stem + "-waypoint.xml", plan.warnings, "waypoint");
    const auto wp_path = dir / IO::toUtf8Path(wp_rel);
    if (!map.getWaypoints().empty() || !cfg_wp.empty() ||
        (!fresh && isRegularFile(wp_path))) {
      plan.waypoint_file = wp_rel;
      plan.waypoint_path = wp_path;
      plan.write_waypoints = true;
    }
  }

  return plan;
}

MapSaveResult MapSavingService::save(
    const std::filesystem::path &path, Domain::ChunkedMap &map,
    SaveProgressCallback progress,
    const Domain::ClientVersion *client_version) {
  const std::unique_ptr<IO::ZoneCodecRegistry> owned_default_codecs =
      zone_codecs_ ? nullptr
                   : std::make_unique<IO::ZoneCodecRegistry>(
                         IO::ZoneCodecRegistry::createDefault());
  const IO::ZoneCodecRegistry *effective_codecs =
      zone_codecs_ ? zone_codecs_ : owned_default_codecs.get();

  const Domain::EffectiveFormatRules rules =
      resolveSaveRules(map, client_version);
  const SidecarPlanOptions plan_opts{
      .save_houses = save_houses_,
      .save_spawns = save_spawns_,
      .waypoint_target = otbm_settings_ ? otbm_settings_->waypoint_write
                                        : Domain::OtbmWriteTarget::Otbm,
  };
  const PlannedSidecars planned =
      planSidecars(path, map, rules, plan_opts, effective_codecs);

  const SidecarSnapshot prev(map);
  applyPlannedSidecarsToMap(map, planned);

  MapSaveResult result = saveImpl(path, map, rules, planned, effective_codecs,
                                  std::move(progress));
  if (!result.success) {
    prev.restore(map);
  }
  return result;
}

MapSaveResult MapSavingService::save(
    const std::filesystem::path &path, const Domain::ChunkedMap &map,
    SaveProgressCallback progress,
    const Domain::ClientVersion *client_version) {
  const std::unique_ptr<IO::ZoneCodecRegistry> owned_default_codecs =
      zone_codecs_ ? nullptr
                   : std::make_unique<IO::ZoneCodecRegistry>(
                         IO::ZoneCodecRegistry::createDefault());
  const IO::ZoneCodecRegistry *effective_codecs =
      zone_codecs_ ? zone_codecs_ : owned_default_codecs.get();

  const Domain::EffectiveFormatRules rules =
      resolveSaveRules(map, client_version);
  const SidecarPlanOptions plan_opts{
      .save_houses = save_houses_,
      .save_spawns = save_spawns_,
      .waypoint_target = otbm_settings_ ? otbm_settings_->waypoint_write
                                        : Domain::OtbmWriteTarget::Otbm,
  };
  const PlannedSidecars planned =
      planSidecars(path, map, rules, plan_opts, effective_codecs);

  return saveImpl(path, map, rules, planned, effective_codecs,
                  std::move(progress));
}

IO::OtbmConversionMode
MapSavingService::resolveConversionMode(Domain::ServerFamily from,
                                        Domain::ServerFamily to) noexcept {
  const bool from_client_ids = (from == Domain::ServerFamily::Canary);
  const bool to_client_ids = (to == Domain::ServerFamily::Canary);
  if (!from_client_ids && to_client_ids) {
    return IO::OtbmConversionMode::ToClient;
  }
  if (from_client_ids && !to_client_ids) {
    return IO::OtbmConversionMode::ToServer;
  }
  return IO::OtbmConversionMode::None;
}

MapSaveResult MapSavingService::saveConvertedCopy(
    const std::filesystem::path &path, const Domain::ChunkedMap &map,
    const ConvertedCopyOptions &options, SaveProgressCallback progress) {
  const std::unique_ptr<IO::ZoneCodecRegistry> owned_default_codecs =
      zone_codecs_ ? nullptr
                   : std::make_unique<IO::ZoneCodecRegistry>(
                         IO::ZoneCodecRegistry::createDefault());
  const IO::ZoneCodecRegistry *effective_codecs =
      zone_codecs_ ? zone_codecs_ : owned_default_codecs.get();

  const Domain::ClientVersion *effective_client =
      (options.client_version &&
       Domain::inferServerFamily(options.client_version->getDataSource()) ==
           options.target_profile.server_family)
          ? options.client_version
          : nullptr;
  const Domain::EffectiveFormatRules base_rules = Domain::resolveFormatRules(
      options.target_profile, effective_client,
      options.target_items_major, options.target_items_minor);
  const uint32_t eff_major =
      (options.target_items_major == 0u && options.target_items_minor == 0u)
          ? base_rules.default_items_major
          : options.target_items_major;
  const uint32_t eff_minor =
      (options.target_items_major == 0u && options.target_items_minor == 0u)
          ? base_rules.default_items_minor
          : options.target_items_minor;
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      options.target_profile, effective_client, eff_major, eff_minor);

  const SidecarPlanOptions plan_opts{
      .save_houses = save_houses_,
      .save_spawns = save_spawns_,
      .waypoint_target = otbm_settings_ ? otbm_settings_->waypoint_write
                                        : Domain::OtbmWriteTarget::Otbm,
      .derive_fresh_sidecar_names = true,
      .profile_override = &options.target_profile,
  };
  const PlannedSidecars planned =
      planSidecars(path, map, rules, plan_opts, effective_codecs);

  const SaveImplOverrides overrides{
      .target_profile = &options.target_profile,
      .items_major = eff_major,
      .items_minor = eff_minor,
      .conversion_mode = options.conversion_mode,
      .remap_fluid_subtypes = options.remap_fluid_subtypes,
  };
  return saveImpl(path, map, rules, planned, effective_codecs,
                  std::move(progress), overrides);
}

MapSaveResult MapSavingService::saveImpl(
    const std::filesystem::path &path, const Domain::ChunkedMap &map,
    const Domain::EffectiveFormatRules &rules, const PlannedSidecars &planned,
    const IO::ZoneCodecRegistry *effective_codecs,
    SaveProgressCallback progress, const SaveImplOverrides &overrides) {
  MapSaveResult result;
  result.warnings = planned.warnings;

  const uint32_t raw_version =
      overrides.target_profile
          ? Domain::toRawOtbmVersion(overrides.target_profile->otbm_version)
          : map.getVersion().otbm_version;
  const auto version = static_cast<IO::OtbmVersion>(raw_version);
  if (raw_version > Domain::kOtbmVersionMax) {
    const std::string msg =
        "Map uses unrecognized OTBM version " + std::to_string(raw_version) +
        "; preserving raw version value";
    spdlog::warn("{}", msg);
    result.warnings.push_back(msg);
  }

  const Domain::OtbmWriteTarget waypoint_target =
      otbm_settings_ ? otbm_settings_->waypoint_write
                     : Domain::OtbmWriteTarget::Otbm;

  IO::AtomicFileTransaction tx;
  tx.setCrashMarker(IO::appendUtf8Suffix(path, ".saving.txt"),
                    "Saving " + IO::fromUtf8Path(path));

  std::string stage_err;
  const auto staged_otbm = tx.stagePath(path, &stage_err);
  if (staged_otbm.empty()) {
    result.error =
        stage_err.empty() ? "Failed to stage OTBM output file" : stage_err;
    return result;
  }

  IO::OtbmWriteOptions write_options;
  write_options.use_otb_magic =
      otbm_settings_ ? otbm_settings_->use_otb_magic : false;
  write_options.compress_gzip = overrides.target_profile
                                    ? overrides.target_profile->compress_gzip
                                    : map.isCompressed();
  write_options.zone_codecs = effective_codecs;
  write_options.rules = rules;
  write_options.logical_output_path = path;
  write_options.items_major_override = overrides.items_major;
  write_options.items_minor_override = overrides.items_minor;
  if (overrides.target_profile) {
    write_options.split_spawns_override =
        overrides.target_profile->usesSplitSpawns();
    write_options.zone_system_id_override =
        overrides.target_profile->zone_system_id;
    if (overrides.remap_fluid_subtypes &&
        map.getFormatProfile().fluid_mapping !=
            overrides.target_profile->fluid_mapping) {
      write_options.fluid_remap = IO::OtbmFluidRemapOptions{
          .from = map.getFormatProfile().fluid_mapping,
          .to = overrides.target_profile->fluid_mapping,
      };
    }
    // Prevent stale source-map sidecar paths from leaking into converted copy.
    write_options.sidecars.house_file =
        planned.write_houses ? planned.house_file : std::string();
    write_options.sidecars.spawn_file =
        planned.write_unified_spawns ? planned.spawn_file : std::string();
    write_options.sidecars.spawn_monster_file =
        planned.write_split_spawns ? planned.monster_file : std::string();
    write_options.sidecars.spawn_npc_file =
        planned.write_split_spawns ? planned.npc_file : std::string();
    write_options.sidecars.zone_file =
        planned.write_zones ? planned.zone_file : std::string();
  } else {
    if (planned.write_houses) {
      write_options.sidecars.house_file = planned.house_file;
    }
    if (planned.write_split_spawns) {
      write_options.sidecars.spawn_monster_file = planned.monster_file;
      write_options.sidecars.spawn_npc_file = planned.npc_file;
    } else if (planned.write_unified_spawns) {
      write_options.sidecars.spawn_file = planned.spawn_file;
    }
    if (planned.write_zones) {
      write_options.sidecars.zone_file = planned.zone_file;
    }
  }

  auto otbm_result = IO::OtbmWriter::write(
      staged_otbm, map, version,
      client_data_ ? &client_data_->getItemDefinitionStore() : nullptr,
      overrides.conversion_mode, waypoint_target,
      [&progress](int percent, const std::string &status) {
        if (progress) {
          progress(percent * 80 / 100, status);
        }
      },
      write_options);

  appendUniqueWarnings(result.warnings, otbm_result.warnings);
  result.invalid_generic_attrs = otbm_result.invalid_generic_attrs;
  result.items_converted = otbm_result.items_converted;
  result.items_skipped = otbm_result.items_skipped;
  result.diagnostics = otbm_result.diagnostics;

  if (!otbm_result.success) {
    result.error = otbm_result.error;
    return result;
  }

  tx.registerTarget(path, staged_otbm);
  result.tiles_saved = otbm_result.tiles_written;
  result.items_saved = otbm_result.items_written;

  auto stageAndWrite = [&](const std::filesystem::path &target,
                           const char *label, auto &&write_fn) -> bool {
    std::string err;
    const auto staged = tx.stagePath(target, &err);
    if (staged.empty()) {
      result.error =
          err.empty() ? (std::string("Failed to stage ") + label) : err;
      return false;
    }
    if (!write_fn(staged, &err)) {
      result.error =
          err.empty() ? (std::string("Failed to write ") + label) : err;
      return false;
    }
    tx.registerTarget(target, staged);
    return true;
  };

  if (planned.write_houses) {
    if (progress) progress(85, "Writing houses...");
    const IO::HouseWriteOptions house_opts{
        .omit_zero_tile_houses = Domain::hasFlag(
            rules.house_policy, Domain::HouseTilePolicy::DisallowZeroTileHouses),
    };
    if (!stageAndWrite(
            planned.house_path, "house file",
            [&](const std::filesystem::path &p, std::string *err) {
              const auto hres = IO::HouseXmlWriter::write(p, map, house_opts);
              appendUniqueWarnings(result.warnings, hres.warnings);
              result.omitted_zero_tile_houses += hres.omitted_zero_tile_houses;
              if (!hres.success && err) *err = hres.error;
              return hres.success;
            })) {
      return result;
    }
  }

  auto writeSpawnSidecar = [&](const std::filesystem::path &target,
                               const char *label,
                               IO::SpawnKindFilter filter) -> bool {
    const IO::SpawnWriteOptions spawn_opts{
        .filter = filter,
        .rules = rules,
        .omit_empty_spawns = true,
    };
    return stageAndWrite(
        target, label, [&](const std::filesystem::path &p, std::string *err) {
          const auto sres = IO::SpawnXmlWriter::write(p, map, spawn_opts);
          appendUniqueWarnings(result.warnings, sres.warnings);
          if (!sres.success && err) *err = sres.error;
          return sres.success;
        });
  };

  if (planned.write_split_spawns) {
    if (progress) progress(90, "Writing monster & NPC spawns...");
    if (!writeSpawnSidecar(planned.monster_path, "monster spawn file",
                           IO::SpawnKindFilter::MonstersOnly)) {
      return result;
    }
    if (!writeSpawnSidecar(planned.npc_path, "NPC spawn file",
                           IO::SpawnKindFilter::NpcsOnly)) {
      return result;
    }
  } else if (planned.write_unified_spawns) {
    if (progress) progress(92, "Writing spawns...");
    if (!writeSpawnSidecar(planned.spawn_path, "spawn file",
                           IO::SpawnKindFilter::All)) {
      return result;
    }
  }

  if (planned.write_zones && planned.active_zone_codec) {
    if (progress) progress(95, "Writing zones...");
    std::unique_ptr<Domain::IZoneStore> fallback_store;
    const Domain::IZoneStore *zone_store = map.getZoneStore();
    if (zone_store &&
        zone_store->systemId() != planned.active_zone_codec->systemId()) {
      zone_store = nullptr;
    }
    if (!zone_store) {
      fallback_store = planned.active_zone_codec->createEmptyStore();
      zone_store = fallback_store.get();
    }
    if (zone_store && !stageAndWrite(
            planned.zone_path, "zones file",
            [&](const std::filesystem::path &p, std::string *err) {
              std::string zerr;
              const bool ok = planned.active_zone_codec->writeSidecar(
                  p, map, *zone_store, zerr);
              if (!ok && err) *err = std::move(zerr);
              return ok;
            })) {
      return result;
    }
  }

  if (planned.write_waypoints) {
    if (progress) progress(97, "Writing waypoints...");
    if (!stageAndWrite(
            planned.waypoint_path, "waypoint file",
            [&](const std::filesystem::path &p, std::string *err) {
              return IO::WaypointXmlWriter::write(p, map, err);
            })) {
      return result;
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
