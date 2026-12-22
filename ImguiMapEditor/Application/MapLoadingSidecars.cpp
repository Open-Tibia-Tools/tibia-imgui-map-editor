#include "MapLoadingService.h"
#include "Domain/Creature.h"
#include "Domain/Tile.h"
#include "IO/HouseXmlReader.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SidecarPathUtils.h"
#include "IO/SpawnXmlReader.h"
#include "IO/WaypointXmlReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <initializer_list>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace MapEditor {
namespace Services {

namespace {

bool fileExists(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec);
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
      const auto cand = dir / IO::toUtf8Path(header_file);
      if (fileExists(cand)) {
        return {cand, header_file, false};
      }
    }
  }
  for (const auto &fb : fallbacks) {
    if (!IO::isSafeSidecarPath(fb)) {
      continue;
    }
    const auto cand = dir / IO::toUtf8Path(fb);
    if (fileExists(cand)) {
      return {cand, fb, true};
    }
  }
  return {};
}

std::string toLowerCopy(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return s;
}

bool npcSidecarHasEntries(const std::filesystem::path &path) {
  if (!fileExists(path)) {
    return false;
  }
  pugi::xml_document doc;
  if (!doc.load_file(path.c_str())) {
    return false;
  }
  const pugi::xml_node root =
      doc.child("npcs") ? doc.child("npcs") : doc.child("spawns");
  if (!root) {
    return false;
  }
  for (pugi::xml_node spawnNode : root.children()) {
    for (pugi::xml_node child : spawnNode.children()) {
      if (child.type() == pugi::node_element) {
        return true;
      }
    }
  }
  return false;
}

} // namespace

void MapLoadingService::loadSidecars(const std::filesystem::path &otbm_path,
                                     Domain::ChunkedMap &map,
                                     std::vector<std::string> &warnings) {
  const std::filesystem::path dir = otbm_path.parent_path();
  const std::string stem = IO::fromUtf8Path(otbm_path.stem());
  const std::unique_ptr<IO::ZoneCodecRegistry> owned_default_codecs =
      zone_codecs_ ? nullptr
                   : std::make_unique<IO::ZoneCodecRegistry>(
                         IO::ZoneCodecRegistry::createDefault());
  const IO::ZoneCodecRegistry &effective_codecs =
      zone_codecs_ ? *zone_codecs_ : *owned_default_codecs;

  IO::SpawnProbeInput spawn_probe;
  spawn_probe.otbm_path = otbm_path;
  spawn_probe.stem = stem;
  spawn_probe.otbm_version = map.getVersion().otbm_version;
  spawn_probe.header_spawn_file = map.getSpawnFile();
  spawn_probe.header_monster_file = map.getMonsterFile();
  spawn_probe.header_npc_file = map.getNpcFile();
  spawn_probe.has_ext_spawn_npc_file = last_has_ext_spawn_npc_file_;
  const Domain::SpawnStorageMode detected_spawn_mode =
      IO::MapFormatDetector::detectSpawnMode(spawn_probe);
  const bool split_spawns =
      (detected_spawn_mode == Domain::SpawnStorageMode::SplitMonsterNpc);

  int monsters_loaded = 0;
  int npcs_loaded = 0;

  if (!split_spawns) {
    // Unified spawn storage: load combined spawn XML only and ignore stale npc_file.
    const auto spawn_res = resolveSidecar(
        dir, map.getSpawnFile(), {stem + "-spawn.xml", stem + "-spawns.xml"},
        warnings, "spawn");
    if (!spawn_res.path.empty()) {
      if (spawn_res.used_fallback && map.getSpawnFile().empty()) {
        map.setSpawnFile(spawn_res.relative_name);
      }
      const auto res =
          IO::SpawnXmlReader::read(spawn_res.path, map, IO::SpawnKindFilter::All);
      if (!res.success) {
        const std::string msg =
            std::format("Failed to load spawn XML '{}': {}",
                        IO::fromUtf8Path(spawn_res.path), res.error);
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
      } else {
        monsters_loaded = res.creatures_loaded;
      }
    }
  } else {
    // Split spawn storage: resolve ExtSpawnFile fallback for monster_file, then
    // load monster/spawn XML BEFORE NPC XML (matching RME Redux load order).
    const std::string &configured_spawn =
        !map.getMonsterFile().empty() ? map.getMonsterFile() : map.getSpawnFile();
    const auto spawn_res = resolveSidecar(
        dir, configured_spawn,
        {stem + "-monster.xml", stem + "-spawn.xml", stem + "-spawns.xml"},
        warnings, "spawn/monster");
    const auto npc_res =
        resolveSidecar(dir, map.getNpcFile(), {stem + "-npc.xml"}, warnings, "NPC");

    const bool monster_named =
        !spawn_res.path.empty() &&
        toLowerCopy(IO::fromUtf8Path(spawn_res.path.filename())).ends_with("-monster.xml");
    const bool npc_has_entries =
        !npc_res.path.empty() && npcSidecarHasEntries(npc_res.path);

    if (!spawn_res.path.empty()) {
      if (map.getMonsterFile().empty() &&
          (monster_named || !spawn_res.used_fallback)) {
        map.setMonsterFile(spawn_res.relative_name);
      } else if (spawn_res.used_fallback && !monster_named &&
                 map.getSpawnFile().empty()) {
        map.setSpawnFile(spawn_res.relative_name);
      }

      // Do not drop NPCs from a combined -spawn.xml when -npc.xml exists empty.
      const auto filter = (monster_named || npc_has_entries)
                              ? IO::SpawnKindFilter::MonstersOnly
                              : IO::SpawnKindFilter::All;
      const auto res = IO::SpawnXmlReader::read(spawn_res.path, map, filter);
      if (!res.success) {
        const std::string msg =
            std::format("Failed to load spawn/monster XML '{}': {}",
                        IO::fromUtf8Path(spawn_res.path), res.error);
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
      } else {
        monsters_loaded = res.creatures_loaded;
      }
    }

    if (!npc_res.path.empty()) {
      if (npc_res.used_fallback && map.getNpcFile().empty()) {
        map.setNpcFile(npc_res.relative_name);
      }
      const auto res =
          IO::SpawnXmlReader::read(npc_res.path, map, IO::SpawnKindFilter::NpcsOnly);
      if (!res.success) {
        const std::string msg = std::format("Failed to load NPC XML '{}': {}",
                                            IO::fromUtf8Path(npc_res.path), res.error);
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
      } else {
        npcs_loaded = res.creatures_loaded;
      }
    }
  }

  // Synthesize placeholder CreatureTypes for creatures referenced by sidecars
  // that are absent from the loaded creature XML definitions.
  if (client_data_service_ && (npcs_loaded > 0 || monsters_loaded > 0)) {
    map.forEachTile([this](const Domain::Tile *tile) {
      const auto *c = tile ? tile->getCreature() : nullptr;
      if (!c) {
        return;
      }
      if (!client_data_service_->getCreatureType(c->name, c->is_npc)) {
        client_data_service_->addMissingCreatureType(c->name, c->is_npc);
      }
      for (const auto &alt : c->alternatives) {
        if (!client_data_service_->getCreatureType(alt.name, false)) {
          client_data_service_->addMissingCreatureType(alt.name, false);
        }
      }
    });
  }

  // 2. Houses
  const auto house_res =
      resolveSidecar(dir, map.getHouseFile(),
                     {stem + "-house.xml", stem + "-houses.xml"},
                     warnings, "house");
  if (!house_res.path.empty()) {
    if (house_res.used_fallback && map.getHouseFile().empty()) {
      map.setHouseFile(house_res.relative_name);
    }
    const auto res = IO::HouseXmlReader::read(house_res.path, map);
    if (!res.success) {
      const std::string msg = std::format("Failed to load house XML '{}': {}",
                                          IO::fromUtf8Path(house_res.path), res.error);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    }
  }

  // 3. Pluggable Zones (auto-detect via ZoneCodecRegistry + MapFormatDetector)
  IO::ZoneProbeContext zctx;
  zctx.otbm_path = otbm_path;
  zctx.stem = stem;
  zctx.otbm_version = map.getVersion().otbm_version;
  zctx.header_zone_file = map.getZoneFile();
  zctx.saw_canary_tile_zones = last_saw_canary_zones_;
  zctx.saw_tfs_tile_zones = last_saw_tfs_zones_;
  zctx.seen_custom_zone_systems = last_seen_custom_zones_;
  zctx.warnings = &warnings;
  std::string detected_sidecar;
  const Domain::ZoneSystemId detected_zone_sys =
      IO::MapFormatDetector::detectZoneSystem(effective_codecs, zctx, warnings,
                                              &detected_sidecar);

  Domain::MapFormatProfile profile = map.getFormatProfile();
  profile.otbm_version = map.getVersion().otbm_version;
  profile.spawn_mode = detected_spawn_mode;
  profile.zone_system_id = detected_zone_sys;

  if (!detected_zone_sys.empty()) {
    if (!map.getZoneStore() ||
        map.getZoneStore()->systemId() != detected_zone_sys) {
      map.setZoneStore(effective_codecs.createEmptyStore(detected_zone_sys));
    }
    if (const auto *codec = effective_codecs.find(detected_zone_sys);
        codec && map.getZoneStore()) {
      codec->readSidecar(dir, stem, map, *map.getZoneStore(), warnings);
    }
  } else {
    map.setZoneStore(nullptr);
  }
  map.setFormatProfile(profile);

  // 4. Waypoints
  loadWaypoints(otbm_path, map, warnings);
}

bool MapLoadingService::tryLoadCreatures(
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &version_data_path) {
  const auto load = [this](const std::filesystem::path &path) {
    return client_data_service_->loadCreatureData(path);
  };

  if (tryLoadResource("creatures.xml", map_dir, client_path, load)) {
    return true;
  }
  if (tryLoadResource(std::filesystem::path("creatures") / "creatures.xml",
                      map_dir, client_path, load)) {
    return true;
  }
  const bool local_monsters = tryLoadResource(
      std::filesystem::path("creatures") / "monsters.xml", map_dir, client_path,
      load);
  const bool local_npcs = tryLoadResource(
      std::filesystem::path("creatures") / "npcs.xml", map_dir, client_path,
      load);
  if (local_monsters || local_npcs) {
    return true;
  }
  if (!version_data_path.empty()) {
    auto version_file = version_data_path / "creatures" / "creatures.xml";
    if (fileExists(version_file) && load(version_file)) {
      spdlog::info("Loaded creatures.xml from version data folder");
      return true;
    }
    const auto version_monsters =
        version_data_path / "creatures" / "monsters.xml";
    const auto version_npcs = version_data_path / "creatures" / "npcs.xml";
    const bool loaded_monsters =
        fileExists(version_monsters) && load(version_monsters);
    const bool loaded_npcs = fileExists(version_npcs) && load(version_npcs);
    if (loaded_monsters || loaded_npcs) {
      spdlog::info("Loaded split creatures XML from version data folder");
      return true;
    }
  }
  return false;
}

bool MapLoadingService::tryLoadItems(
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &version_data_path,
    const std::filesystem::path &custom_items_xml_path) {
  const auto load = [this](const std::filesystem::path &path) {
    return client_data_service_->loadItemData(path);
  };

  if (!custom_items_xml_path.empty() && fileExists(custom_items_xml_path) &&
      load(custom_items_xml_path)) {
    spdlog::info("Loaded custom items.xml from: {}",
                 IO::fromUtf8Path(custom_items_xml_path));
    return true;
  }
  if (tryLoadResource("items.xml", map_dir, client_path, load)) {
    return true;
  }
  if (tryLoadResource(std::filesystem::path("items") / "items.xml", map_dir,
                      client_path, load)) {
    return true;
  }
  if (!version_data_path.empty()) {
    const auto version_items_file = version_data_path / "items" / "items.xml";
    if (fileExists(version_items_file) && load(version_items_file)) {
      spdlog::info("Loaded items.xml from version data folder");
      return true;
    }
    const auto version_root_file = version_data_path / "items.xml";
    if (fileExists(version_root_file) && load(version_root_file)) {
      spdlog::info("Loaded items.xml from version data root");
      return true;
    }
  }
  return false;
}

void MapLoadingService::loadWaypoints(const std::filesystem::path &otbm_path,
                                      Domain::ChunkedMap &map,
                                      std::vector<std::string> &warnings) {
  const std::filesystem::path dir = otbm_path.parent_path();
  const std::string stem = IO::fromUtf8Path(otbm_path.stem());
  // Redux default singular -waypoint.xml first, plural -waypoints.xml fallback.
  const auto wp_res = resolveSidecar(
      dir, map.getWaypointFile(),
      {stem + "-waypoint.xml", stem + "-waypoints.xml"},
      warnings, "waypoint");

  if (otbm_settings_.waypoint_read == Domain::OtbmReadSource::Otbm) {
    if (map.getWaypoints().empty() && !wp_res.path.empty()) {
      if (wp_res.used_fallback && map.getWaypointFile().empty()) {
        map.setWaypointFile(wp_res.relative_name);
      }
      auto result = IO::WaypointXmlReader::read(wp_res.path, map);
      if (!result.success) {
        const std::string msg =
            std::format("XML waypoint fallback failed for '{}': {}",
                        IO::fromUtf8Path(wp_res.path), result.error);
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
      }
    }
  } else if (!wp_res.path.empty()) {
    if (wp_res.used_fallback && map.getWaypointFile().empty()) {
      map.setWaypointFile(wp_res.relative_name);
    }
    map.clearWaypoints();
    auto result = IO::WaypointXmlReader::read(wp_res.path, map);
    if (!result.success) {
      const std::string msg =
          std::format("XML waypoint load failed for '{}': {}",
                      IO::fromUtf8Path(wp_res.path), result.error);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    }
  }
}

} // namespace Services
} // namespace MapEditor
