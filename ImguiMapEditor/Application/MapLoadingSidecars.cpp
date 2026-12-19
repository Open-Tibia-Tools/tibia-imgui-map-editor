#include "MapLoadingService.h"
#include "Domain/Tile.h"
#include "IO/HouseXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SidecarPathUtils.h"
#include "IO/SpawnXmlReader.h"
#include "IO/WaypointXmlReader.h"
#include "IO/ZonesXmlReader.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <initializer_list>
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

void synthesizeOrphanZones(Domain::ChunkedMap &map,
                           std::vector<std::string> &warnings) {
  std::unordered_set<uint16_t> seen;
  std::vector<uint16_t> missing_ids;
  const auto &defined = map.getZones();

  map.forEachTile([&](const Domain::Tile *tile) {
    if (!tile || !tile->hasZones()) {
      return;
    }
    for (uint16_t zid : tile->getZoneIds()) {
      if (zid == 0 || !seen.insert(zid).second) {
        continue;
      }
      if (defined.find(zid) == defined.end()) {
        missing_ids.push_back(zid);
      }
    }
  });

  if (missing_ids.empty()) {
    return;
  }

  std::sort(missing_ids.begin(), missing_ids.end());
  for (uint16_t zid : missing_ids) {
    const std::string placeholder = std::format("Zone {}", zid);
    map.addZone(zid, placeholder);
    spdlog::warn("Synthesized placeholder zone '{}' (id {}) from tile references",
                 placeholder, zid);
  }

  warnings.push_back(std::format(
      "Synthesized {} missing zone definition(s) from tile references",
      missing_ids.size()));
}

} // namespace

void MapLoadingService::loadSidecars(const std::filesystem::path &otbm_path,
                                     Domain::ChunkedMap &map,
                                     std::vector<std::string> &warnings) {
  const std::filesystem::path dir = otbm_path.parent_path();
  const std::string stem = IO::fromUtf8Path(otbm_path.stem());
  const bool is_otbm_v5 =
      (map.getVersion().otbm_version == static_cast<uint32_t>(IO::OtbmVersion::V5));

  // 1. NPCs first so mixed V5 spawn heuristic knows whether NPC XML actually loaded NPCs.
  const auto npc_res =
      resolveSidecar(dir, map.getNpcFile(), {stem + "-npc.xml"}, warnings, "NPC");
  int npcs_loaded = 0;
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

  const std::string &configured_spawn =
      (is_otbm_v5 && !map.getMonsterFile().empty()) ? map.getMonsterFile()
                                                    : map.getSpawnFile();
  const auto spawn_res = resolveSidecar(
      dir, configured_spawn,
      {stem + "-monster.xml", stem + "-spawn.xml", stem + "-spawns.xml"},
      warnings, "spawn/monster");

  const bool monster_named =
      !spawn_res.path.empty() &&
      toLowerCopy(IO::fromUtf8Path(spawn_res.path.filename())).ends_with("-monster.xml");

  if (!spawn_res.path.empty()) {
    if (spawn_res.used_fallback) {
      if (monster_named && map.getMonsterFile().empty()) {
        map.setMonsterFile(spawn_res.relative_name);
      } else if (!monster_named && map.getSpawnFile().empty()) {
        map.setSpawnFile(spawn_res.relative_name);
      }
    }

    // Do not drop NPCs from a combined -spawn.xml when -npc.xml exists empty.
    const auto filter = (monster_named || npcs_loaded > 0)
                            ? IO::SpawnKindFilter::MonstersOnly
                            : IO::SpawnKindFilter::All;
    const auto res = IO::SpawnXmlReader::read(spawn_res.path, map, filter);
    if (!res.success) {
      const std::string msg =
          std::format("Failed to load spawn/monster XML '{}': {}",
                      IO::fromUtf8Path(spawn_res.path), res.error);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    }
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

  // 3. Zones (OTBM 5)
  const auto zone_res =
      resolveSidecar(dir, map.getZoneFile(),
                     {stem + "-zones.xml", stem + "-zone.xml"},
                     warnings, "zones");
  if (!zone_res.path.empty()) {
    if (zone_res.used_fallback && map.getZoneFile().empty()) {
      map.setZoneFile(zone_res.relative_name);
    }
    const auto res = IO::ZonesXmlReader::read(zone_res.path, map);
    if (!res.success) {
      const std::string msg = std::format("Failed to load zones XML '{}': {}",
                                          IO::fromUtf8Path(zone_res.path), res.error);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    }
  }
  synthesizeOrphanZones(map, warnings);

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
  if (!version_data_path.empty()) {
    auto version_file = version_data_path / "creatures" / "creatures.xml";
    if (std::filesystem::exists(version_file) && load(version_file)) {
      spdlog::info("Loaded creatures.xml from version data folder");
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
