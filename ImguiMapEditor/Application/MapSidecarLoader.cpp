#include "MapSidecarLoader.h"
#include "Application/MapClientDataSynchronizer.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Outfit.h"
#include "Domain/Tile.h"
#include "IO/HouseXmlReader.h"
#include "IO/SidecarPathUtils.h"
#include "IO/SpawnXmlReader.h"
#include "IO/WaypointXmlReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <format>
#include <initializer_list>
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor {
namespace AppLogic {

namespace {

bool fileExists(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec) && !ec;
}

struct ResolvedSidecar {
  std::filesystem::path path;
  std::string relative_name;
  bool used_fallback = false;
};

ResolvedSidecar resolveSidecar(const std::filesystem::path &dir,
                               const std::string &header_file,
                               std::initializer_list<std::string> fallbacks,
                               std::vector<std::string> &warnings,
                               const char *label) {
  if (!header_file.empty()) {
    if (!IO::isSafeSidecarPath(header_file)) {
      const std::string msg =
          std::format("Ignored unsafe {} sidecar path '{}'", label, header_file);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    } else {
      const auto cand = dir / Utils::toUtf8Path(header_file);
      if (fileExists(cand)) {
        return {cand, header_file, false};
      }
    }
  }
  for (const auto &fb : fallbacks) {
    if (!IO::isSafeSidecarPath(fb)) {
      continue;
    }
    const auto cand = dir / Utils::toUtf8Path(fb);
    if (fileExists(cand)) {
      return {cand, fb, true};
    }
  }
  return {};
}

bool stampSidecarCreatureOutfits(Domain::ChunkedMap &map,
                                 Services::ClientDataService &client_data) {
  // Synthesize placeholder CreatureTypes for creatures referenced by sidecars
  // that are absent from the loaded creature XML definitions, and stamp
  // resolved outfits using (name, is_npc) so colliding NPCs render accurately.
  bool synthesized_any = false;
  map.forEachTileMutable([&client_data, &synthesized_any](Domain::Tile *tile) {
    if (!tile || !tile->hasCreature()) {
      return;
    }
    tile->forEachCreatureMutable([&](Domain::Creature &c) {
      const Domain::CreatureType *ct =
          client_data.getCreatureType(c.name, c.is_npc);
      if (!ct) {
        ct = client_data.addMissingCreatureType(c.name, c.is_npc);
        synthesized_any = true;
      }
      if (ct && !Domain::hasAppearance(c.outfit)) {
        c.setOutfit(ct->outfit);
      }
      for (const auto &alt : c.alternatives) {
        if (!client_data.getCreatureType(alt.name, c.is_npc)) {
          client_data.addMissingCreatureType(alt.name, c.is_npc);
          synthesized_any = true;
        }
      }
    });
  });
  return synthesized_any;
}

int loadSplitSpawnSidecars(const std::filesystem::path &dir,
                           const std::string &stem,
                           Domain::ChunkedMap &map,
                           std::vector<std::string> &warnings) {
  // Resolve ExtSpawnFile fallback for monster_file. Standard -monster.xml +
  // -npc.xml loads monsters first (RME Redux order). Hybrid -spawn.xml +
  // -npc.xml reads -npc.xml once first so an empty -npc.xml does not drop
  // NPCs embedded in -spawn.xml without double-parsing; when -npc.xml has
  // NPCs (npcs_loaded > 0), it is authoritative and -spawn.xml loads
  // MonstersOnly so legacy NPCs in -spawn.xml are ignored.
  const std::string &configured_spawn =
      !map.getMonsterFile().empty() ? map.getMonsterFile() : map.getSpawnFile();
  const auto spawn_res = resolveSidecar(
      dir, configured_spawn,
      {stem + "-monster.xml", stem + "-monsters.xml", stem + "-spawn.xml",
       stem + "-spawns.xml"},
      warnings, "spawn/monster");
  const auto npc_res = resolveSidecar(
      dir, map.getNpcFile(),
      {stem + "-npc.xml", stem + "-npcs.xml", stem + "-spawn-npc.xml"},
      warnings, "NPC");

  const std::string spawn_filename =
      spawn_res.path.empty() ? std::string{}
                             : Utils::fromUtf8Path(spawn_res.path.filename());
  const bool monster_named =
      !spawn_filename.empty() &&
      (Utils::endsWithInsensitive(spawn_filename, "-monster.xml") ||
       Utils::endsWithInsensitive(spawn_filename, "-monsters.xml"));

  int monsters_loaded = 0;
  int npcs_loaded = 0;

  auto loadNpcSidecar = [&]() {
    if (npc_res.path.empty()) {
      return;
    }
    if (npc_res.used_fallback && map.getNpcFile().empty()) {
      map.setNpcFile(npc_res.relative_name);
    }
    const auto res =
        IO::SpawnXmlReader::read(npc_res.path, map, IO::SpawnKindFilter::NpcsOnly);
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
    if (spawn_res.path.empty()) {
      return;
    }
    if (map.getMonsterFile().empty() &&
        (monster_named || !spawn_res.used_fallback)) {
      map.setMonsterFile(spawn_res.relative_name);
    } else if (spawn_res.used_fallback && !monster_named &&
               map.getSpawnFile().empty()) {
      map.setSpawnFile(spawn_res.relative_name);
    }
    const auto res = IO::SpawnXmlReader::read(spawn_res.path, map, filter);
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

  if (monster_named || npc_res.path.empty()) {
    loadSpawnSidecar(monster_named ? IO::SpawnKindFilter::MonstersOnly
                                   : IO::SpawnKindFilter::All);
    loadNpcSidecar();
  } else {
    loadNpcSidecar();
    loadSpawnSidecar(npcs_loaded > 0 ? IO::SpawnKindFilter::MonstersOnly
                                     : IO::SpawnKindFilter::All);
  }

  return monsters_loaded + npcs_loaded;
}

} // namespace

MapSidecarLoader::MapSidecarLoader(
    const MapClientDataSynchronizer &client_data_sync,
    const IO::ZoneCodecRegistry *zone_codecs)
    : client_data_sync_(client_data_sync), zone_codecs_(zone_codecs) {}

void MapSidecarLoader::setZoneCodecRegistry(
    const IO::ZoneCodecRegistry *zone_codecs) noexcept {
  zone_codecs_ = zone_codecs;
}

int MapSidecarLoader::loadSpawnSidecars(const std::filesystem::path &dir,
                                        const std::string &stem,
                                        Domain::ChunkedMap &map,
                                        Domain::SpawnStorageMode spawn_mode,
                                        std::vector<std::string> &warnings) const {
  if (spawn_mode == Domain::SpawnStorageMode::SplitMonsterNpc) {
    return loadSplitSpawnSidecars(dir, stem, map, warnings);
  }

  // Unified spawn storage: load combined spawn XML only and ignore stale
  // npc_file.
  const auto spawn_res = resolveSidecar(
      dir, map.getSpawnFile(), {stem + "-spawn.xml", stem + "-spawns.xml"},
      warnings, "spawn");
  if (spawn_res.path.empty()) {
    return 0;
  }
  if (spawn_res.used_fallback && map.getSpawnFile().empty()) {
    map.setSpawnFile(spawn_res.relative_name);
  }
  const auto res =
      IO::SpawnXmlReader::read(spawn_res.path, map, IO::SpawnKindFilter::All);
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

void MapSidecarLoader::loadHouseSidecar(const std::filesystem::path &dir,
                                        const std::string &stem,
                                        Domain::ChunkedMap &map,
                                        std::vector<std::string> &warnings) const {
  const auto house_res =
      resolveSidecar(dir, map.getHouseFile(),
                     {stem + "-house.xml", stem + "-houses.xml"},
                     warnings, "house");
  if (house_res.path.empty()) {
    return;
  }
  if (house_res.used_fallback && map.getHouseFile().empty()) {
    map.setHouseFile(house_res.relative_name);
  }
  const auto res = IO::HouseXmlReader::read(house_res.path, map);
  if (!res.success) {
    const std::string msg =
        std::format("Failed to load house XML '{}': {}",
                    Utils::fromUtf8Path(house_res.path), res.error);
    spdlog::warn("{}", msg);
    warnings.push_back(msg);
  }
}

void MapSidecarLoader::loadZoneSidecars(
    const std::filesystem::path &dir,
    const std::string &stem,
    Domain::ChunkedMap &map,
    const Domain::ZoneSystemId &zone_system_id,
    std::vector<std::string> &warnings) const {
  if (!zone_system_id.empty()) {
    if (!zone_codecs_) {
      return;
    }
    if (!map.getZoneStore() ||
        map.getZoneStore()->systemId() != zone_system_id) {
      map.setZoneStore(zone_codecs_->createEmptyStore(zone_system_id));
    }
    if (const auto *codec = zone_codecs_->find(zone_system_id);
        codec && map.getZoneStore()) {
      codec->readSidecar(dir, stem, map, *map.getZoneStore(), warnings);
    }
  } else {
    map.setZoneStore(nullptr);
  }
}

void MapSidecarLoader::loadWaypoints(const std::filesystem::path &otbm_path,
                                     Domain::ChunkedMap &map,
                                     std::vector<std::string> &warnings) const {
  const std::filesystem::path dir = otbm_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(otbm_path.stem());
  // Redux default singular -waypoint.xml first, plural -waypoints.xml fallback.
  const auto wp_res = resolveSidecar(
      dir, map.getWaypointFile(),
      {stem + "-waypoint.xml", stem + "-waypoints.xml"},
      warnings, "waypoint");

  if (map.getWaypoints().empty() && !wp_res.path.empty()) {
    if (wp_res.used_fallback && map.getWaypointFile().empty()) {
      map.setWaypointFile(wp_res.relative_name);
    }
    auto result = IO::WaypointXmlReader::read(wp_res.path, map);
    if (!result.success) {
      const std::string msg =
          std::format("XML waypoint fallback failed for '{}': {}",
                      Utils::fromUtf8Path(wp_res.path), result.error);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    }
  }
}

void MapSidecarLoader::loadAll(const std::filesystem::path &otbm_path,
                               Domain::ChunkedMap &map,
                               Services::ClientDataService *client_data,
                               std::vector<std::string> &warnings) const {
  const std::filesystem::path dir = otbm_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(otbm_path.stem());
  const Domain::MapFormatProfile profile = map.getFormatProfile();

  const int loaded_creatures =
      loadSpawnSidecars(dir, stem, map, profile.spawn_mode, warnings);
  if (client_data && loaded_creatures > 0) {
    if (stampSidecarCreatureOutfits(map, *client_data)) {
      client_data_sync_.syncCreatureBrushesAndTilesets(*client_data);
    }
  }

  loadHouseSidecar(dir, stem, map, warnings);
  loadZoneSidecars(dir, stem, map, profile.zone_system_id, warnings);
  loadWaypoints(otbm_path, map, warnings);
}

} // namespace AppLogic
} // namespace MapEditor
