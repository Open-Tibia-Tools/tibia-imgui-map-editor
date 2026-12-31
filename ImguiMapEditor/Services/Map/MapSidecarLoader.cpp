#include "Services/Map/MapSidecarLoader.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/Outfit.h"
#include "Domain/Tile.h"
#include "IO/CreatureXmlReader.h"
#include "IO/HouseXmlReader.h"
#include "IO/SidecarPathUtils.h"
#include "IO/SpawnXmlReader.h"
#include "IO/WaypointXmlReader.h"
#include "IO/XmlUtils.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <array>
#include <format>
#include <initializer_list>
#include <spdlog/spdlog.h>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::Services {
namespace {

bool fileExists(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec) && !ec;
}

struct CreatureLookupKey {
  bool is_npc = false;
  std::string lower_name;

  bool operator==(const CreatureLookupKey &) const = default;
};

struct CreatureLookupKeyHash {
  size_t operator()(const CreatureLookupKey &k) const noexcept {
    const size_t h1 = std::hash<bool>{}(k.is_npc);
    const size_t h2 = std::hash<std::string>{}(k.lower_name);
    return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
  }
};

[[nodiscard]] CreatureLookupKey makeCreatureLookupKey(std::string_view name,
                                                      bool is_npc) {
  return CreatureLookupKey{is_npc, Utils::toLowerAscii(name)};
}

struct ResolvedSidecar {
  std::filesystem::path path;
  std::string relative_name;
  bool used_fallback = false;
  std::string normalized_header_name;
};

ResolvedSidecar resolveSidecar(const std::filesystem::path &dir,
                               const std::string &header_file,
                               std::initializer_list<std::string> fallbacks,
                               std::vector<std::string> &warnings,
                               const char *label) {
  std::string normalized_header;
  if (!header_file.empty()) {
    if (!IO::isSafeSidecarPath(header_file)) {
      const std::string msg =
          std::format("Ignored unsafe {} sidecar path '{}'", label, header_file);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    } else {
      const auto cand = IO::resolveSidecarFilePath(dir, header_file);
      if ((cand.exists && cand.utf8_relative != header_file) ||
          !Utils::isValidUtf8(header_file)) {
        if (!cand.utf8_relative.empty()) {
          normalized_header = cand.utf8_relative;
        }
      }
      if (cand.exists) {
        return {cand.path, cand.utf8_relative, false,
                std::move(normalized_header)};
      }
    }
  }
  const bool header_declared_missing =
      !header_file.empty() && IO::isSafeSidecarPath(header_file);
  for (const auto &fb : fallbacks) {
    if (!IO::isSafeSidecarPath(fb)) {
      continue;
    }
    const auto cand = dir / Utils::toUtf8Path(fb);
    if (fileExists(cand)) {
      if (header_declared_missing) {
        const std::string msg = std::format(
            "Configured {} sidecar '{}' was not found; loaded fallback '{}' instead",
            label, header_file, fb);
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
      }
      return {cand, fb, true, std::move(normalized_header)};
    }
  }
  if (header_declared_missing) {
    const std::string msg = std::format(
        "Configured {} sidecar '{}' was not found", label, header_file);
    spdlog::warn("{}", msg);
    warnings.push_back(msg);
  }
  return {{}, {}, false, std::move(normalized_header)};
}

void normalizeLegacyUtf8SidecarName(const std::filesystem::path &dir,
                                    const std::string &current,
                                    auto &&setter) {
  if (current.empty() || !IO::isSafeSidecarPath(current) ||
      Utils::isValidUtf8(current)) {
    return;
  }
  const auto cand = IO::resolveSidecarFilePath(dir, current);
  if (!cand.utf8_relative.empty()) {
    setter(cand.utf8_relative);
  }
}

[[nodiscard]] IO::SpawnReadOptions
makeSpawnReadOptions(const Domain::ChunkedMap &map,
                     IO::SpawnKindFilter filter,
                     const std::function<bool()> &is_cancelled = {}) {
  IO::SpawnReadOptions opts;
  opts.filter = filter;
  opts.rules = Domain::resolveFormatRules(map.getFormatProfile(), nullptr,
                                          map.getVersion().items_major_version,
                                          map.getVersion().items_minor_version);
  opts.is_cancelled = is_cancelled;
  return opts;
}

void scanMapLocalCreatureXmls(const std::filesystem::path &map_dir,
                              std::vector<Domain::CreatureType> &out_defs,
                              const std::function<bool()> &is_cancelled,
                              std::vector<std::string> &warnings) {
  if (map_dir.empty()) {
    return;
  }

  for (const auto &cand :
       IO::CreatureXmlReader::collectCandidatePaths(map_dir)) {
    if (is_cancelled && is_cancelled()) {
      return;
    }
    auto parsed = IO::CreatureXmlReader::read(cand);
    Utils::appendUniqueStrings(warnings, parsed.warnings);
    if (!parsed.success) {
      if (!parsed.error.empty()) {
        const std::string msg =
            std::format("Failed to load map-local creature XML '{}': {}",
                        Utils::fromUtf8Path(cand), parsed.error);
        spdlog::warn("{}", msg);
        Utils::appendUniqueString(warnings, msg);
      }
      continue;
    }
    for (auto &ct : parsed.creatures) {
      if (!ct || ct->name.empty()) {
        continue;
      }
      ct->missing = false;
      ct->standard = false;
      out_defs.push_back(std::move(*ct));
    }
  }
}

void collectMissingCreaturesAndStampReadOnly(
    Domain::ChunkedMap &map,
    const ClientDataService *client_data,
    SidecarLoadSummary &summary) {
  std::unordered_map<CreatureLookupKey, const Domain::CreatureType *,
                     CreatureLookupKeyHash>
      local_lookup;
  local_lookup.reserve(summary.map_local_creatures.size());
  for (const auto &def : summary.map_local_creatures) {
    local_lookup[makeCreatureLookupKey(def.name, def.is_npc)] = &def;
  }

  std::unordered_set<CreatureLookupKey, CreatureLookupKeyHash> recorded_missing;
  auto recordIfMissing = [&](const std::string &name, bool is_npc) {
    if (name.empty() || !client_data) {
      return;
    }
    const CreatureLookupKey key = makeCreatureLookupKey(name, is_npc);
    if (local_lookup.contains(key)) {
      return;
    }
    if (client_data->getCreatureType(name, is_npc) != nullptr) {
      return;
    }
    if (recorded_missing.insert(key).second) {
      summary.missing_creatures.push_back(
          PendingMissingCreature{.name = name, .is_npc = is_npc});
    }
  };

  map.forEachTileMutable([&](Domain::Tile *tile) {
    if (!tile || !tile->hasCreature()) {
      return;
    }
    tile->forEachCreatureMutable([&](Domain::Creature &c) {
      const CreatureLookupKey key = makeCreatureLookupKey(c.name, c.is_npc);
      const Domain::CreatureType *local_def = nullptr;
      if (const auto it = local_lookup.find(key); it != local_lookup.end()) {
        local_def = it->second;
      }
      const Domain::CreatureType *ct =
          local_def ? local_def
                    : (client_data ? client_data->getCreatureType(c.name, c.is_npc)
                                   : nullptr);
      if (ct) {
        // Only stamp from read-only client_data here; map-local overrides are
        // stamped after DAT sanitization in applySidecarCreatureCommit.
        if (!local_def && !Domain::hasAppearance(c.outfit)) {
          c.setOutfit(ct->outfit);
        }
      } else {
        recordIfMissing(c.name, c.is_npc);
      }

      for (const auto &alt : c.alternatives) {
        recordIfMissing(alt.name, c.is_npc);
      }
    });
  });
}

int loadSplitSpawnSidecars(const std::filesystem::path &dir,
                           const std::string &stem,
                           Domain::ChunkedMap &map,
                           const std::function<bool()> &is_cancelled,
                           std::vector<std::string> &warnings) {
  const bool configured_from_monster = !map.getMonsterFile().empty();
  const std::string configured_spawn =
      configured_from_monster ? map.getMonsterFile() : map.getSpawnFile();
  const auto spawn_res = resolveSidecar(
      dir, configured_spawn,
      {stem + "-monster.xml", stem + "-monsters.xml", stem + "-spawn.xml",
       stem + "-spawns.xml"},
      warnings, "spawn/monster");
  if (!spawn_res.normalized_header_name.empty()) {
    if (configured_from_monster) {
      map.setMonsterFile(spawn_res.normalized_header_name);
    } else {
      map.setSpawnFile(spawn_res.normalized_header_name);
    }
  }
  if (configured_from_monster) {
    normalizeLegacyUtf8SidecarName(
        dir, map.getSpawnFile(),
        [&](const std::string &v) { map.setSpawnFile(v); });
  }

  const auto npc_res = resolveSidecar(
      dir, map.getNpcFile(),
      {stem + "-npc.xml", stem + "-npcs.xml", stem + "-spawn-npc.xml"},
      warnings, "NPC");
  if (!npc_res.normalized_header_name.empty()) {
    map.setNpcFile(npc_res.normalized_header_name);
  }

  const std::string spawn_filename =
      spawn_res.path.empty() ? std::string{}
                             : Utils::fromUtf8Path(spawn_res.path.filename());
  const bool monster_named =
      !spawn_filename.empty() &&
      (Utils::endsWithInsensitive(spawn_filename, "-monster.xml") ||
       Utils::endsWithInsensitive(spawn_filename, "-monsters.xml"));
  const std::string spawn_root_lower =
      spawn_res.path.empty()
          ? std::string{}
          : IO::XmlUtils::peekRootElement(spawn_res.path).root_name_lower;
  const bool force_monsters_only =
      monster_named || spawn_root_lower == "monsters";
  if (!configured_from_monster && !configured_spawn.empty() &&
      !spawn_res.relative_name.empty() && !spawn_res.used_fallback &&
      force_monsters_only && map.getMonsterFile().empty()) {
    map.setMonsterFile(spawn_res.relative_name);
  }

  int monsters_loaded = 0;
  int npcs_loaded = 0;

  auto loadNpcSidecar = [&]() {
    if (npc_res.path.empty() || (is_cancelled && is_cancelled())) {
      return;
    }
    if (npc_res.used_fallback && map.getNpcFile().empty()) {
      map.setNpcFile(npc_res.relative_name);
    }
    const auto res = IO::SpawnXmlReader::read(
        npc_res.path, map,
        makeSpawnReadOptions(map, IO::SpawnKindFilter::NpcsOnly, is_cancelled));
    Utils::appendUniqueStrings(warnings, res.warnings);
    if (is_cancelled && is_cancelled()) {
      return;
    }
    if (!res.success) {
      const std::string msg =
          std::format("Failed to load NPC XML '{}': {}",
                      Utils::fromUtf8Path(npc_res.path), res.error);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    } else {
      npcs_loaded = res.creatures_loaded;
    }
  };

  auto loadSpawnSidecar = [&](IO::SpawnKindFilter filter) {
    if (spawn_res.path.empty() || (is_cancelled && is_cancelled())) {
      return;
    }
    if (monster_named && map.getMonsterFile().empty()) {
      map.setMonsterFile(spawn_res.relative_name);
    } else if (!monster_named && spawn_res.used_fallback &&
               map.getSpawnFile().empty()) {
      map.setSpawnFile(spawn_res.relative_name);
    }
    const auto res = IO::SpawnXmlReader::read(
        spawn_res.path, map, makeSpawnReadOptions(map, filter, is_cancelled));
    Utils::appendUniqueStrings(warnings, res.warnings);
    if (is_cancelled && is_cancelled()) {
      return;
    }
    if (!res.success) {
      const std::string msg =
          std::format("Failed to load spawn/monster XML '{}': {}",
                      Utils::fromUtf8Path(spawn_res.path), res.error);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    } else {
      monsters_loaded = res.creatures_loaded;
    }
  };

  if (force_monsters_only || npc_res.path.empty()) {
    loadSpawnSidecar(force_monsters_only ? IO::SpawnKindFilter::MonstersOnly
                                         : IO::SpawnKindFilter::All);
    if (is_cancelled && is_cancelled()) {
      return monsters_loaded + npcs_loaded;
    }
    loadNpcSidecar();
  } else {
    loadNpcSidecar();
    if (is_cancelled && is_cancelled()) {
      return monsters_loaded + npcs_loaded;
    }
    loadSpawnSidecar(npcs_loaded > 0 ? IO::SpawnKindFilter::MonstersOnly
                                     : IO::SpawnKindFilter::All);
  }

  return monsters_loaded + npcs_loaded;
}

int loadSpawnSidecars(const std::filesystem::path &dir,
                      const std::string &stem,
                      Domain::ChunkedMap &map,
                      Domain::SpawnStorageMode spawn_mode,
                      const std::function<bool()> &is_cancelled,
                      std::vector<std::string> &warnings) {
  if (spawn_mode == Domain::SpawnStorageMode::SplitMonsterNpc) {
    return loadSplitSpawnSidecars(dir, stem, map, is_cancelled, warnings);
  }

  const auto spawn_res = resolveSidecar(
      dir, map.getSpawnFile(), {stem + "-spawn.xml", stem + "-spawns.xml"},
      warnings, "spawn");
  if (!spawn_res.normalized_header_name.empty()) {
    map.setSpawnFile(spawn_res.normalized_header_name);
  }
  normalizeLegacyUtf8SidecarName(
      dir, map.getMonsterFile(),
      [&](const std::string &v) { map.setMonsterFile(v); });
  normalizeLegacyUtf8SidecarName(
      dir, map.getNpcFile(),
      [&](const std::string &v) { map.setNpcFile(v); });

  if (spawn_res.path.empty() || (is_cancelled && is_cancelled())) {
    return 0;
  }
  if (spawn_res.used_fallback && map.getSpawnFile().empty()) {
    map.setSpawnFile(spawn_res.relative_name);
  }
  const auto res = IO::SpawnXmlReader::read(
      spawn_res.path, map,
      makeSpawnReadOptions(map, IO::SpawnKindFilter::All, is_cancelled));
  Utils::appendUniqueStrings(warnings, res.warnings);
  if (is_cancelled && is_cancelled()) {
    return 0;
  }
  if (!res.success) {
    const std::string msg =
        std::format("Failed to load spawn XML '{}': {}",
                    Utils::fromUtf8Path(spawn_res.path), res.error);
    spdlog::warn("{}", msg);
    warnings.push_back(msg);
    return 0;
  }
  return res.creatures_loaded;
}

void loadHouseSidecar(const std::filesystem::path &dir,
                      const std::string &stem,
                      Domain::ChunkedMap &map,
                      std::vector<std::string> &warnings) {
  const auto house_res =
      resolveSidecar(dir, map.getHouseFile(),
                     {stem + "-house.xml", stem + "-houses.xml"},
                     warnings, "house");
  if (!house_res.normalized_header_name.empty()) {
    map.setHouseFile(house_res.normalized_header_name);
  }
  if (house_res.path.empty()) {
    return;
  }
  if (house_res.used_fallback && map.getHouseFile().empty()) {
    map.setHouseFile(house_res.relative_name);
  }
  const auto res = IO::HouseXmlReader::read(house_res.path, map);
  Utils::appendUniqueStrings(warnings, res.warnings);
  if (!res.success) {
    const std::string msg =
        std::format("Failed to load house XML '{}': {}",
                    Utils::fromUtf8Path(house_res.path), res.error);
    spdlog::warn("{}", msg);
    warnings.push_back(msg);
  }
}

void loadZoneSidecars(const std::filesystem::path &dir,
                      const std::string &stem,
                      Domain::ChunkedMap &map,
                      const Domain::ZoneSystemId &zone_system_id,
                      const IO::ZoneCodecRegistry *zone_codecs,
                      std::vector<std::string> &warnings) {
  normalizeLegacyUtf8SidecarName(
      dir, map.getZoneFile(),
      [&](const std::string &v) { map.setZoneFile(v); });
  if (!zone_system_id.empty()) {
    if (!zone_codecs) {
      return;
    }
    if (!map.getZoneStore() ||
        map.getZoneStore()->systemId() != zone_system_id) {
      map.setZoneStore(zone_codecs->createEmptyStore(zone_system_id));
    }
    if (const auto *codec = zone_codecs->find(zone_system_id);
        codec && map.getZoneStore()) {
      codec->readSidecar(dir, stem, map, *map.getZoneStore(), warnings);
    }
  } else {
    map.setZoneStore(nullptr);
  }
}

void loadWaypoints(const std::filesystem::path &otbm_path,
                   Domain::ChunkedMap &map,
                   std::vector<std::string> &warnings) {
  const std::filesystem::path dir = otbm_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(otbm_path.stem());
  const auto wp_res = resolveSidecar(
      dir, map.getWaypointFile(),
      {stem + "-waypoint.xml", stem + "-waypoints.xml"},
      warnings, "waypoint");
  if (!wp_res.normalized_header_name.empty()) {
    map.setWaypointFile(wp_res.normalized_header_name);
  }

  if (map.getWaypoints().empty() && !wp_res.path.empty()) {
    if (wp_res.used_fallback && map.getWaypointFile().empty()) {
      map.setWaypointFile(wp_res.relative_name);
    }
    const auto result = IO::WaypointXmlReader::read(wp_res.path, map);
    Utils::appendUniqueStrings(warnings, result.warnings);
    if (!result.success) {
      const std::string msg =
          std::format("XML waypoint fallback failed for '{}': {}",
                      Utils::fromUtf8Path(wp_res.path), result.error);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    }
  }
}

} // namespace

SidecarLoadSummary MapSidecarLoader::loadAll(
    const std::filesystem::path &otbm_path,
    Domain::ChunkedMap &map,
    const SidecarLoadOptions &options,
    std::vector<std::string> &warnings) {
  SidecarLoadSummary summary;
  auto isCancelled = [&]() noexcept {
    return options.is_cancelled && options.is_cancelled();
  };
  if (isCancelled()) {
    summary.cancelled = true;
    return summary;
  }

  const std::filesystem::path dir = otbm_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(otbm_path.stem());
  const Domain::MapFormatProfile profile = map.getFormatProfile();

  if (options.scan_map_local_creatures) {
    scanMapLocalCreatureXmls(dir, summary.map_local_creatures,
                             options.is_cancelled, warnings);
    if (isCancelled()) {
      summary.cancelled = true;
      return summary;
    }
  }

  summary.loaded_creatures = loadSpawnSidecars(
      dir, stem, map, profile.spawn_mode, options.is_cancelled, warnings);
  if (isCancelled()) {
    summary.cancelled = true;
    return summary;
  }
  if (summary.loaded_creatures > 0) {
    collectMissingCreaturesAndStampReadOnly(map, options.client_data, summary);
  }
  if (isCancelled()) {
    summary.cancelled = true;
    return summary;
  }

  loadHouseSidecar(dir, stem, map, warnings);
  if (isCancelled()) {
    summary.cancelled = true;
    return summary;
  }
  loadZoneSidecars(dir, stem, map, profile.zone_system_id, options.zone_codecs,
                   warnings);
  if (isCancelled()) {
    summary.cancelled = true;
    return summary;
  }
  loadWaypoints(otbm_path, map, warnings);
  if (isCancelled()) {
    summary.cancelled = true;
  }
  return summary;
}

SidecarCreatureCommitResult MapSidecarLoader::applySidecarCreatureCommit(
    Domain::ChunkedMap &map,
    ClientDataService &client_data,
    const SidecarLoadSummary &summary) {
  SidecarCreatureCommitResult result;

  std::unordered_set<CreatureLookupKey, CreatureLookupKeyHash>
      upserted_local_keys;
  for (const auto &def : summary.map_local_creatures) {
    if (client_data.upsertCreatureType(def, /*standard=*/false) != nullptr) {
      ++result.map_local_upserted;
      result.catalog_mutated = true;
      upserted_local_keys.insert(makeCreatureLookupKey(def.name, def.is_npc));
    }
  }

  for (const auto &missing : summary.missing_creatures) {
    if (!missing.name.empty() &&
        client_data.getCreatureType(missing.name, missing.is_npc) == nullptr) {
      if (client_data.addMissingCreatureType(missing.name, missing.is_npc) !=
          nullptr) {
        ++result.missing_synthesized;
        result.catalog_mutated = true;
      }
    }
  }

  if (summary.loaded_creatures <= 0 && !result.catalog_mutated) {
    return result;
  }

  map.forEachTileMutable([&](Domain::Tile *tile) {
    if (!tile || !tile->hasCreature()) {
      return;
    }
    tile->forEachCreatureMutable([&](Domain::Creature &c) {
      const Domain::CreatureType *ct =
          client_data.getCreatureType(c.name, c.is_npc);
      if (!ct) {
        ct = client_data.addMissingCreatureType(c.name, c.is_npc);
        if (ct) {
          ++result.missing_synthesized;
          result.catalog_mutated = true;
        }
      }
      const bool from_local =
          upserted_local_keys.contains(makeCreatureLookupKey(c.name, c.is_npc));
      if (ct && (from_local || !Domain::hasAppearance(c.outfit))) {
        c.setOutfit(ct->outfit);
      }
      for (const auto &alt : c.alternatives) {
        if (!alt.name.empty() &&
            client_data.getCreatureType(alt.name, c.is_npc) == nullptr) {
          if (client_data.addMissingCreatureType(alt.name, c.is_npc) !=
              nullptr) {
            ++result.missing_synthesized;
            result.catalog_mutated = true;
          }
        }
      }
    });
  });

  return result;
}

SidecarCreatureCommitResult MapSidecarLoader::applyImportedCreatureCommit(
    Domain::ChunkedMap &target_map,
    ClientDataService &client_data,
    const SidecarLoadSummary &summary,
    std::span<const Domain::Position> merged_creature_positions) {
  SidecarCreatureCommitResult result;
  if (merged_creature_positions.empty()) {
    return result;
  }

  std::unordered_set<CreatureLookupKey, CreatureLookupKeyHash> merged_keys;
  for (const Domain::Position &pos : merged_creature_positions) {
    const Domain::Tile *tile = target_map.getTile(pos);
    if (!tile || !tile->hasCreature()) {
      continue;
    }
    tile->forEachCreature([&](const Domain::Creature &c) {
      if (!c.name.empty()) {
        merged_keys.insert(makeCreatureLookupKey(c.name, c.is_npc));
      }
      for (const auto &alt : c.alternatives) {
        if (!alt.name.empty()) {
          merged_keys.insert(makeCreatureLookupKey(alt.name, c.is_npc));
        }
      }
    });
  }
  if (merged_keys.empty()) {
    return result;
  }

  std::unordered_set<CreatureLookupKey, CreatureLookupKeyHash>
      upserted_local_keys;
  for (const auto &def : summary.map_local_creatures) {
    if (def.name.empty()) {
      continue;
    }
    const CreatureLookupKey key = makeCreatureLookupKey(def.name, def.is_npc);
    if (!merged_keys.contains(key)) {
      continue;
    }
    if (client_data.getCreatureType(def.name, def.is_npc) != nullptr) {
      continue;
    }
    if (client_data.upsertCreatureType(def, /*standard=*/false) != nullptr) {
      ++result.map_local_upserted;
      result.catalog_mutated = true;
      upserted_local_keys.insert(key);
    }
  }

  for (const auto &missing : summary.missing_creatures) {
    if (missing.name.empty()) {
      continue;
    }
    const CreatureLookupKey key =
        makeCreatureLookupKey(missing.name, missing.is_npc);
    if (!merged_keys.contains(key)) {
      continue;
    }
    if (client_data.getCreatureType(missing.name, missing.is_npc) == nullptr) {
      if (client_data.addMissingCreatureType(missing.name, missing.is_npc) !=
          nullptr) {
        ++result.missing_synthesized;
        result.catalog_mutated = true;
      }
    }
  }

  for (const Domain::Position &pos : merged_creature_positions) {
    Domain::Tile *tile = target_map.getTile(pos);
    if (!tile || !tile->hasCreature()) {
      continue;
    }
    bool tile_updated = false;
    tile->forEachCreatureMutable([&](Domain::Creature &c) {
      const CreatureLookupKey key = makeCreatureLookupKey(c.name, c.is_npc);
      const Domain::CreatureType *ct =
          client_data.getCreatureType(c.name, c.is_npc);
      if (!ct && !c.name.empty()) {
        ct = client_data.addMissingCreatureType(c.name, c.is_npc);
        if (ct) {
          ++result.missing_synthesized;
          result.catalog_mutated = true;
        }
      }
      const bool from_local = upserted_local_keys.contains(key);
      if (ct && (from_local || !Domain::hasAppearance(c.outfit)) &&
          c.outfit != ct->outfit) {
        c.setOutfit(ct->outfit);
        tile_updated = true;
      }
      for (const auto &alt : c.alternatives) {
        if (!alt.name.empty() &&
            client_data.getCreatureType(alt.name, c.is_npc) == nullptr) {
          if (client_data.addMissingCreatureType(alt.name, c.is_npc) !=
              nullptr) {
            ++result.missing_synthesized;
            result.catalog_mutated = true;
          }
        }
      }
    });
    if (tile_updated) {
      tile->markDirty();
    }
  }

  return result;
}

} // namespace MapEditor::Services
