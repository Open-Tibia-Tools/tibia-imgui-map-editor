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
#include "IO/XmlUtils.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapBackupService.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <memory>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <vector>

namespace MapEditor::Services {
namespace {

std::string resolveSafeSidecarFilename(const std::string &configured,
                                       const std::string &fallback_filename,
                                       std::vector<std::string> &warnings,
                                       const char *label) {
  if (!configured.empty()) {
    const std::string utf8_configured =
        Utils::normalizeLegacyBytesToUtf8(configured);
    const std::string safe_rel =
        IO::serializeSafeRelativeSidecar(utf8_configured);
    if (!safe_rel.empty()) {
      return safe_rel;
    }
    const std::string msg =
        std::string("Unsafe ") + label + " sidecar path '" + utf8_configured +
        "'; falling back to '" + fallback_filename + "'";
    spdlog::warn("{}", msg);
    warnings.push_back(msg);
  }
  return fallback_filename;
}

void planZoneSidecar(const std::filesystem::path &dir, const std::string &stem,
                     const Domain::ChunkedMap &map,
                     const Domain::EffectiveFormatRules &rules,
                     const Domain::IZoneStore *zone_store, bool fresh,
                     bool emit_empty_sidecars, PlannedSidecars &plan) {
  if (!plan.active_zone_codec) {
    return;
  }
  const std::string default_zf =
      plan.active_zone_codec->defaultSidecarFilename(stem);
  if (default_zf.empty()) {
    return;
  }

  std::unique_ptr<Domain::IZoneStore> fallback_store;
  const Domain::IZoneStore *effective_zone_store = zone_store;
  if (!effective_zone_store) {
    fallback_store = plan.active_zone_codec->createEmptyStore();
    effective_zone_store = fallback_store.get();
  }
  const bool wants_sidecar =
      (effective_zone_store &&
       plan.active_zone_codec->wantsSidecarWrite(map, *effective_zone_store)) ||
      fresh || emit_empty_sidecars;
  if (!wants_sidecar) {
    return;
  }

  if (!plan.active_zone_codec->isHeaderExtAllowedBy(rules) ||
      !plan.active_zone_codec->isAllowedBy(rules)) {
    const std::string msg =
        "Omitted OTBM_ATTR_EXT_ZONE_FILE (24) because target " +
        std::string(Domain::serverFamilyDisplayName(rules.server_family)) +
        " server family rejects attribute 24.";
    spdlog::warn("{}", msg);
    plan.warnings.push_back(msg);
    plan.write_zones = false;
    plan.zone_file.clear();
    plan.zone_path.clear();
    return;
  }

  const std::string cfg_zone = fresh ? std::string() : map.getZoneFile();
  plan.zone_file =
      resolveSafeSidecarFilename(cfg_zone, default_zf, plan.warnings, "zones");
  plan.zone_path = dir / Utils::toUtf8Path(plan.zone_file);
  plan.write_zones = true;
}

template <typename WriteFn>
bool stageAndWriteFile(IO::AtomicFileTransaction &tx,
                       const std::filesystem::path &target, const char *label,
                       const std::function<bool()> &is_cancelled,
                       MapSaveResult &result, WriteFn &&write_fn) {
  if (is_cancelled && is_cancelled()) {
    result.cancelled = true;
    result.error = "Save cancelled";
    return false;
  }
  std::string err;
  const auto staged = tx.stagePath(target, &err);
  if (staged.empty()) {
    result.error =
        err.empty() ? (std::string("Failed to stage ") + label) : err;
    return false;
  }
  tx.registerTarget(target, staged);
  if (!write_fn(staged, &err)) {
    if (is_cancelled && is_cancelled()) {
      result.cancelled = true;
      result.error = "Save cancelled";
    } else {
      result.error =
          err.empty() ? (std::string("Failed to write ") + label) : err;
    }
    return false;
  }
  return true;
}

bool writePlannedSidecars(IO::AtomicFileTransaction &tx,
                          const Domain::ChunkedMap &map,
                          const Domain::EffectiveFormatRules &rules,
                          const PlannedSidecars &planned,
                          const SaveProgressCallback &progress,
                          const std::function<bool()> &is_cancelled,
                          MapSaveResult &result) {
  if (planned.write_houses) {
    if (progress) progress(85, "Writing houses...");
    const IO::HouseWriteOptions house_opts{
        .omit_zero_tile_houses = Domain::hasFlag(
            rules.house_policy, Domain::HouseTilePolicy::DisallowZeroTileHouses),
        .is_cancelled = is_cancelled,
    };
    if (!stageAndWriteFile(
            tx, planned.house_path, "house file", is_cancelled, result,
            [&](const std::filesystem::path &p, std::string *err) {
              const auto hres = IO::HouseXmlWriter::write(p, map, house_opts);
              Utils::appendUniqueStrings(result.warnings, hres.warnings);
              result.omitted_zero_tile_houses += hres.omitted_zero_tile_houses;
              if (!hres.success && err) *err = hres.error;
              return hres.success;
            })) {
      return false;
    }
  }

  auto writeSpawnSidecar = [&](const std::filesystem::path &target,
                               const char *label,
                               IO::SpawnKindFilter filter) -> bool {
    const IO::SpawnWriteOptions spawn_opts{
        .filter = filter,
        .rules = rules,
        .omit_empty_spawns = true,
        .is_cancelled = is_cancelled,
    };
    return stageAndWriteFile(
        tx, target, label, is_cancelled, result,
        [&](const std::filesystem::path &p, std::string *err) {
          const auto sres = IO::SpawnXmlWriter::write(p, map, spawn_opts);
          Utils::appendUniqueStrings(result.warnings, sres.warnings);
          if (!sres.success && err) *err = sres.error;
          return sres.success;
        });
  };

  if (planned.write_split_spawns) {
    if (progress) progress(90, "Writing monster & NPC spawns...");
    if (!writeSpawnSidecar(planned.monster_path, "monster spawn file",
                           IO::SpawnKindFilter::MonstersOnly) ||
        !writeSpawnSidecar(planned.npc_path, "NPC spawn file",
                           IO::SpawnKindFilter::NpcsOnly)) {
      return false;
    }
  } else if (planned.write_unified_spawns) {
    if (progress) progress(92, "Writing spawns...");
    if (!writeSpawnSidecar(planned.spawn_path, "spawn file",
                           IO::SpawnKindFilter::All)) {
      return false;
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
    if (zone_store &&
        !stageAndWriteFile(
            tx, planned.zone_path, "zones file", is_cancelled, result,
            [&](const std::filesystem::path &p, std::string *err) {
              std::string zerr;
              const bool ok = planned.active_zone_codec->writeSidecar(
                  p, map, *zone_store, zerr, is_cancelled);
              if (!ok && err) *err = std::move(zerr);
              return ok;
            })) {
      return false;
    }
  }

  if (planned.write_waypoints) {
    if (progress) progress(97, "Writing waypoints...");
    if (!stageAndWriteFile(
            tx, planned.waypoint_path, "waypoint file", is_cancelled, result,
            [&](const std::filesystem::path &p, std::string *err) {
              return IO::WaypointXmlWriter::write(p, map, err, is_cancelled);
            })) {
      return false;
    }
  }

  return true;
}

} // namespace

MapSavingService::MapSavingService(const ClientDataService *client_data,
                                   const IO::ZoneCodecRegistry *zone_codecs)
    : client_data_(client_data), zone_codecs_(zone_codecs) {}

ResolvedMapHeaderVersion MapSavingService::resolveClientAlignedVersion(
    const Domain::ChunkedMap &map,
    const Domain::ClientVersion *client_version) {
  const auto &cur_ver = map.getVersion();
  const auto &profile = map.getFormatProfile();
  const Domain::OtbmVersion cur_otbm =
      Domain::otbmVersionFromRaw(cur_ver.otbm_version);
  ResolvedMapHeaderVersion resolved{
      .otbm_version = cur_otbm,
      .items_major = cur_ver.items_major_version,
      .items_minor = cur_ver.items_minor_version,
      .client_version = cur_ver.client_version,
      .changed = false,
  };

  if (!client_version ||
      profile.container_format != Domain::MapContainerFormat::Otbm ||
      Domain::inferServerFamily(client_version->getDataSource()) !=
          profile.server_family) {
    return resolved;
  }

  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      profile, client_version, cur_ver.items_major_version,
      cur_ver.items_minor_version);

  if (Domain::isProtobufServerFamily(profile.server_family)) {
    if ((cur_ver.items_major_version == 0u &&
         cur_ver.items_minor_version == 0u) ||
        !rules.validateHeaderItems(cur_ver.items_major_version,
                                   cur_ver.items_minor_version, cur_otbm)) {
      resolved.items_major = rules.default_items_major;
      resolved.items_minor = rules.default_items_minor;
    }
  } else if (client_version->getOtbMajor() > 0u ||
             client_version->getOtbVersion() > 0u) {
    const bool preserve_explicit =
        profile.source == Domain::FormatDetectionSource::ExplicitUser &&
        rules.validateHeaderItems(cur_ver.items_major_version,
                                  cur_ver.items_minor_version, cur_otbm);
    if (!preserve_explicit) {
      resolved.items_major = client_version->getOtbMajor();
      resolved.items_minor = client_version->getOtbVersion();
    }
  }

  const bool items_mismatched =
      (resolved.items_major != cur_ver.items_major_version) ||
      (resolved.items_minor != cur_ver.items_minor_version);
  const auto &supported = client_version->getMapVersionsSupported();
  const bool client_supports_cur_otbm =
      supported.empty() ||
      std::find(supported.begin(), supported.end(),
                Domain::toRawOtbmVersion(cur_otbm)) != supported.end();
  const bool raw_otbm_known = cur_ver.otbm_version <= Domain::kOtbmVersionMax;
  const bool cur_otbm_supported =
      raw_otbm_known && rules.supportsOtbmVersion(cur_otbm) &&
      client_supports_cur_otbm;

  if (items_mismatched || !cur_otbm_supported) {
    resolved.otbm_version =
        Domain::resolveDefaultMapFormatProfile(*client_version).otbm_version;
  }

  if (client_version->getVersion() > 0u) {
    resolved.client_version = client_version->getVersion();
  }

  resolved.changed =
      (Domain::toRawOtbmVersion(resolved.otbm_version) !=
       cur_ver.otbm_version) ||
      (resolved.items_major != cur_ver.items_major_version) ||
      (resolved.items_minor != cur_ver.items_minor_version) ||
      (resolved.client_version != cur_ver.client_version);
  return resolved;
}

void MapSavingService::applyResolvedHeaderVersion(
    Domain::ChunkedMap &map, const ResolvedMapHeaderVersion &resolved) {
  if (!resolved.changed) {
    return;
  }
  Domain::ChunkedMap::MapVersion next = map.getVersion();
  next.otbm_version = Domain::toRawOtbmVersion(resolved.otbm_version);
  next.items_major_version = resolved.items_major;
  next.items_minor_version = resolved.items_minor;
  next.client_version = resolved.client_version;
  map.setVersion(next);
}

ResolvedMapHeaderVersion MapSavingService::syncMapHeaderToLoadedClient(
    Domain::ChunkedMap &map, const Domain::ClientVersion &client_version) {
  const ResolvedMapHeaderVersion resolved =
      resolveClientAlignedVersion(map, &client_version);
  applyResolvedHeaderVersion(map, resolved);
  return resolved;
}

void MapSavingService::applyPlannedSidecarsToMap(Domain::ChunkedMap &map,
                                                 const PlannedSidecars &planned,
                                                 bool overwrite_existing) {
  auto shouldUpdate = [overwrite_existing](const std::string &current) {
    return overwrite_existing || current.empty() ||
           !Utils::isValidUtf8(current);
  };

  if (planned.write_houses && shouldUpdate(map.getHouseFile())) {
    map.setHouseFile(planned.house_file);
  }
  if (planned.write_split_spawns) {
    if (shouldUpdate(map.getMonsterFile())) {
      map.setMonsterFile(planned.monster_file);
    }
    if (shouldUpdate(map.getNpcFile())) {
      map.setNpcFile(planned.npc_file);
    }
    if (overwrite_existing ||
        (!map.getSpawnFile().empty() &&
         !Utils::isValidUtf8(map.getSpawnFile()))) {
      map.setSpawnFile(planned.monster_file);
    }
  } else if (planned.write_unified_spawns && shouldUpdate(map.getSpawnFile())) {
    map.setSpawnFile(planned.spawn_file);
  }
  if (planned.write_zones && shouldUpdate(map.getZoneFile())) {
    map.setZoneFile(planned.zone_file);
  }
  if (planned.write_waypoints && shouldUpdate(map.getWaypointFile())) {
    map.setWaypointFile(planned.waypoint_file);
  } else if (overwrite_existing && !planned.write_waypoints) {
    map.setWaypointFile({});
  }
}

PlannedSidecars MapSavingService::planSidecars(
    const std::filesystem::path &logical_otbm_path,
    const Domain::ChunkedMap &map, const Domain::EffectiveFormatRules &rules,
    const SidecarPlanOptions &options,
    const IO::ZoneCodecRegistry *zone_codecs) {
  PlannedSidecars plan;
  const std::filesystem::path dir = logical_otbm_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(logical_otbm_path.stem());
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
  if (options.save_houses) {
    plan.house_file = resolveSafeSidecarFilename(
        configured_house, stem + "-house.xml", plan.warnings, "house");
    plan.house_path = dir / Utils::toUtf8Path(plan.house_file);
    plan.write_houses = true;
  }

  if (options.save_spawns) {
    const std::string cfg_monster = fresh ? std::string() : map.getMonsterFile();
    const std::string cfg_npc = fresh ? std::string() : map.getNpcFile();
    const std::string cfg_spawn = fresh ? std::string() : map.getSpawnFile();
    if (plan.split_spawns) {
      const bool cfg_spawn_is_monster_scoped =
          !cfg_spawn.empty() &&
          (Utils::endsWithInsensitive(cfg_spawn, "-monster.xml") ||
           Utils::endsWithInsensitive(cfg_spawn, "-monsters.xml") ||
           (!dir.empty() && IO::isSafeSidecarPath(cfg_spawn) &&
            IO::XmlUtils::peekRootElement(dir / Utils::toUtf8Path(cfg_spawn))
                    .root_name_lower == "monsters"));
      const std::string effective_cfg_monster =
          !cfg_monster.empty()
              ? cfg_monster
              : (cfg_spawn_is_monster_scoped ? cfg_spawn : std::string{});
      plan.monster_file = resolveSafeSidecarFilename(
          effective_cfg_monster, stem + "-monster.xml", plan.warnings,
          "monster");
      plan.npc_file = resolveSafeSidecarFilename(
          cfg_npc, stem + "-npc.xml", plan.warnings, "NPC");
      plan.monster_path = dir / Utils::toUtf8Path(plan.monster_file);
      plan.npc_path = dir / Utils::toUtf8Path(plan.npc_file);
      plan.write_split_spawns = true;
    } else {
      plan.spawn_file = resolveSafeSidecarFilename(
          cfg_spawn, stem + "-spawn.xml", plan.warnings, "spawn");
      plan.spawn_path = dir / Utils::toUtf8Path(plan.spawn_file);
      plan.write_unified_spawns = true;
    }
  }

  planZoneSidecar(dir, stem, map, rules, zone_store, fresh,
                  options.emit_empty_sidecars, plan);

  if (options.waypoint_target == Domain::OtbmWriteTarget::Xml ||
      options.waypoint_target == Domain::OtbmWriteTarget::Both) {
    const std::string cfg_wp = fresh ? std::string() : map.getWaypointFile();
    const std::string wp_rel = resolveSafeSidecarFilename(
        cfg_wp, stem + "-waypoint.xml", plan.warnings, "waypoint");
    const auto wp_path = dir / Utils::toUtf8Path(wp_rel);
    std::error_code ec;
    const bool existing_wp =
        !fresh && !wp_path.empty() && std::filesystem::is_regular_file(wp_path, ec);
    if (!map.getWaypoints().empty() || !cfg_wp.empty() || existing_wp) {
      plan.waypoint_file = wp_rel;
      plan.waypoint_path = wp_path;
      plan.write_waypoints = true;
    }
  }

  return plan;
}

MapSaveResult MapSavingService::save(const std::filesystem::path &path,
                                     Domain::ChunkedMap &map,
                                     const MapSaveOptions &options) {
  const Domain::ChunkedMap &const_map = map;
  MapSaveResult result = save(path, const_map, options);
  if (result.success) {
    applyResolvedHeaderVersion(map, result.applied_header_version);
    applyPlannedSidecarsToMap(map, result.planned_sidecars,
                              options.derive_fresh_sidecar_names);
    if (options.target_profile.has_value()) {
      Domain::MapFormatProfile next_profile = *options.target_profile;
      if (result.applied_header_version.changed) {
        next_profile.otbm_version = result.applied_header_version.otbm_version;
      }
      if (next_profile != map.getFormatProfile()) {
        map.setFormatProfile(next_profile);
      }
    }
  }
  return result;
}

namespace {

[[nodiscard]] Domain::OtbmWriteTarget resolveEffectiveWaypointTarget(
    std::optional<Domain::OtbmWriteTarget> explicit_target,
    Domain::OtbmVersion otbm_ver, const std::filesystem::path &path,
    const Domain::ChunkedMap &map, bool derive_fresh_sidecar_names) {
  if (explicit_target.has_value()) {
    return *explicit_target;
  }
  const bool has_existing_wp_file =
      !derive_fresh_sidecar_names && !map.getWaypointFile().empty();
  bool has_disk_wp_sidecar = has_existing_wp_file;
  if (!has_disk_wp_sidecar && !derive_fresh_sidecar_names &&
      otbm_ver < Domain::OtbmVersion::V3 && !path.empty()) {
    const std::string stem = Utils::fromUtf8Path(path.stem());
    const auto wp_path =
        path.parent_path() / Utils::toUtf8Path(stem + "-waypoint.xml");
    std::error_code ec;
    has_disk_wp_sidecar =
        std::filesystem::is_regular_file(wp_path, ec) && !ec;
  }
  if (otbm_ver < Domain::OtbmVersion::V3) {
    return (!map.getWaypoints().empty() || has_disk_wp_sidecar)
               ? Domain::OtbmWriteTarget::Xml
               : Domain::OtbmWriteTarget::Otbm;
  }
  return has_existing_wp_file ? Domain::OtbmWriteTarget::Both
                              : Domain::OtbmWriteTarget::Otbm;
}

} // namespace

MapSaveResult MapSavingService::save(const std::filesystem::path &path,
                                     const Domain::ChunkedMap &map,
                                     const MapSaveOptions &options) {
  std::optional<IO::ZoneCodecRegistry> default_codecs;
  const IO::ZoneCodecRegistry &effective_codecs =
      IO::resolveZoneCodecRegistry(zone_codecs_, default_codecs);

  const ResolvedMapHeaderVersion aligned =
      resolveClientAlignedVersion(map, options.client_version);
  const Domain::MapFormatProfile *profile_override =
      options.target_profile ? &*options.target_profile : nullptr;
  const Domain::MapFormatProfile &effective_profile =
      profile_override ? *profile_override : map.getFormatProfile();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      effective_profile, options.client_version, aligned.items_major,
      aligned.items_minor);
  const Domain::OtbmWriteTarget effective_waypoint_target =
      resolveEffectiveWaypointTarget(options.waypoint_target,
                                     aligned.otbm_version, path, map,
                                     options.derive_fresh_sidecar_names);
  const SidecarPlanOptions plan_opts{
      .save_houses = save_houses_,
      .save_spawns = save_spawns_,
      .waypoint_target = effective_waypoint_target,
      .derive_fresh_sidecar_names = options.derive_fresh_sidecar_names,
      .emit_empty_sidecars = options.emit_empty_sidecars,
      .profile_override = profile_override,
  };
  const PlannedSidecars planned =
      planSidecars(path, map, rules, plan_opts, &effective_codecs);

  const SaveImplOverrides overrides{
      .target_profile = profile_override,
      .otbm_version_override =
          aligned.changed
              ? std::optional<Domain::OtbmVersion>(aligned.otbm_version)
              : std::nullopt,
      .items_major = aligned.changed
                         ? std::optional<uint32_t>(aligned.items_major)
                         : std::nullopt,
      .items_minor = aligned.changed
                         ? std::optional<uint32_t>(aligned.items_minor)
                         : std::nullopt,
      .always_make_backup = options.always_make_backup,
      .is_save_as = options.is_save_as,
      .waypoint_target = effective_waypoint_target,
      .is_cancelled = options.is_cancelled,
  };
  MapSaveResult result = saveImpl(path, map, rules, planned, &effective_codecs,
                                  options.progress, overrides);
  result.applied_header_version = aligned;
  return result;
}

IO::OtbmConversionMode
MapSavingService::resolveConversionMode(Domain::ServerFamily from,
                                        Domain::ServerFamily to) noexcept {
  const bool from_client_ids = Domain::familyUsesClientIds(from);
  const bool to_client_ids = Domain::familyUsesClientIds(to);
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
  std::optional<IO::ZoneCodecRegistry> default_codecs;
  const IO::ZoneCodecRegistry &effective_codecs =
      IO::resolveZoneCodecRegistry(zone_codecs_, default_codecs);

  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      options.target_profile, options.client_version,
      options.target_items_major, options.target_items_minor);
  const uint32_t eff_major =
      (options.target_items_major == 0u && options.target_items_minor == 0u)
          ? rules.default_items_major
          : options.target_items_major;
  const uint32_t eff_minor =
      (options.target_items_major == 0u && options.target_items_minor == 0u)
          ? rules.default_items_minor
          : options.target_items_minor;

  const Domain::OtbmWriteTarget effective_waypoint_target =
      resolveEffectiveWaypointTarget(options.waypoint_target,
                                     options.target_profile.otbm_version, path,
                                     map, /*derive_fresh_sidecar_names=*/true);
  const SidecarPlanOptions plan_opts{
      .save_houses = save_houses_,
      .save_spawns = save_spawns_,
      .waypoint_target = effective_waypoint_target,
      .derive_fresh_sidecar_names = true,
      .profile_override = &options.target_profile,
  };
  const PlannedSidecars planned =
      planSidecars(path, map, rules, plan_opts, &effective_codecs);

  const SaveImplOverrides overrides{
      .target_profile = &options.target_profile,
      .items_major = eff_major,
      .items_minor = eff_minor,
      .conversion_mode = options.conversion_mode,
      .remap_fluid_subtypes = options.remap_fluid_subtypes,
      .is_save_as = true,
      .waypoint_target = effective_waypoint_target,
      .is_cancelled = options.is_cancelled,
  };
  return saveImpl(path, map, rules, planned, &effective_codecs,
                  std::move(progress), overrides);
}

IO::OtbmWriteOptions MapSavingService::buildOtbmWriteOptions(
    const std::filesystem::path &path, const Domain::ChunkedMap &map,
    const Domain::EffectiveFormatRules &rules, const PlannedSidecars &planned,
    const IO::ZoneCodecRegistry *effective_codecs,
    const SaveImplOverrides &overrides) const {
  IO::OtbmWriteOptions write_options;
  write_options.use_otb_magic = false;
  write_options.compress_gzip = overrides.target_profile
                                    ? overrides.target_profile->compress_gzip
                                    : map.isCompressed();
  write_options.is_cancelled = overrides.is_cancelled;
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
  return write_options;
}

MapSaveResult MapSavingService::saveImpl(
    const std::filesystem::path &path, const Domain::ChunkedMap &map,
    const Domain::EffectiveFormatRules &rules, const PlannedSidecars &planned,
    const IO::ZoneCodecRegistry *effective_codecs,
    SaveProgressCallback progress, const SaveImplOverrides &overrides) {
  MapSaveResult result;
  result.warnings = planned.warnings;
  result.planned_sidecars = planned;

  const uint32_t raw_version =
      overrides.otbm_version_override.has_value()
          ? Domain::toRawOtbmVersion(*overrides.otbm_version_override)
          : (overrides.target_profile
                 ? Domain::toRawOtbmVersion(
                       overrides.target_profile->otbm_version)
                 : map.getVersion().otbm_version);
  const auto version = static_cast<IO::OtbmVersion>(raw_version);
  if (raw_version > Domain::kOtbmVersionMax) {
    const std::string msg =
        "Map uses unrecognized OTBM version " + std::to_string(raw_version) +
        "; preserving raw version value";
    spdlog::warn("{}", msg);
    result.warnings.push_back(msg);
  }

  const Domain::OtbmWriteTarget waypoint_target = overrides.waypoint_target;

  IO::AtomicFileTransaction tx;

  std::string stage_err;
  const auto staged_otbm = tx.stagePath(path, &stage_err);
  if (staged_otbm.empty()) {
    result.error =
        stage_err.empty() ? "Failed to stage OTBM output file" : stage_err;
    return result;
  }
  tx.registerTarget(path, staged_otbm);

  const IO::OtbmWriteOptions write_options = buildOtbmWriteOptions(
      path, map, rules, planned, effective_codecs, overrides);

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

  Utils::appendUniqueStrings(result.warnings, otbm_result.warnings);
  result.items_converted = otbm_result.items_converted;
  result.items_skipped = otbm_result.items_skipped;
  result.diagnostics = otbm_result.diagnostics;

  if (!otbm_result.success) {
    (void)tx.rollback();
    result.cancelled = overrides.is_cancelled && overrides.is_cancelled();
    result.error = result.cancelled ? "Save cancelled" : otbm_result.error;
    return result;
  }

  result.tiles_saved = otbm_result.tiles_written;
  result.items_saved = otbm_result.items_written;

  if (overrides.is_cancelled && overrides.is_cancelled()) {
    (void)tx.rollback();
    result.cancelled = true;
    result.error = "Save cancelled";
    return result;
  }

  if (!writePlannedSidecars(tx, map, rules, planned, progress,
                            overrides.is_cancelled, result)) {
    (void)tx.rollback();
    return result;
  }

  if (overrides.is_cancelled && overrides.is_cancelled()) {
    (void)tx.rollback();
    result.cancelled = true;
    result.error = "Save cancelled";
    return result;
  }

  const bool archive_backups =
      !overrides.is_save_as && overrides.always_make_backup;
  const auto commit_res = tx.commit(/*keep_backups=*/archive_backups);
  if (!commit_res.ok) {
    result.failed_restores = tx.failedRestores();
    result.error = commit_res.error.empty()
                       ? "Failed to commit atomic map save"
                       : commit_res.error;
    return result;
  }

  if (archive_backups && !tx.backedUpPaths().empty()) {
    auto archived = MapBackupService::archiveTempBackups(tx.backedUpPaths());
    result.archived_backups = std::move(archived.archived_paths);
    if (!archived.success) {
      result.warnings.push_back(
          archived.error.empty()
              ? "Map saved, but archiving one or more timestamped backup files failed."
              : ("Map saved, but backup archival failed: " + archived.error));
    }
  }

  if (progress) progress(100, "Complete");
  result.success = true;
  return result;
}

} // namespace MapEditor::Services
