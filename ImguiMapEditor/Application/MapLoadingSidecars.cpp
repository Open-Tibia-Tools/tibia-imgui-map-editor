#include "MapLoadingService.h"
#include "IO/HouseXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SpawnXmlReader.h"
#include "IO/WaypointXmlReader.h"
#include "IO/ZonesXmlReader.h"
#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>

namespace MapEditor {
namespace Services {

namespace {

bool fileExists(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec);
}

std::filesystem::path resolveSidecar(const std::filesystem::path &dir,
                                     const std::string &header_file,
                                     std::initializer_list<std::string> fallbacks) {
  if (!header_file.empty()) {
    const auto cand = dir / header_file;
    if (fileExists(cand)) {
      return cand;
    }
  }
  for (const auto &fb : fallbacks) {
    const auto cand = dir / fb;
    if (fileExists(cand)) {
      return cand;
    }
  }
  return {};
}

std::string toLowerCopy(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return s;
}

} // namespace

void MapLoadingService::loadSidecars(const std::filesystem::path &otbm_path,
                                     Domain::ChunkedMap &map) {
  const std::filesystem::path dir = otbm_path.parent_path();
  const std::string stem = otbm_path.stem().string();

  // 1. Spawns / Monsters / NPCs
  const auto npc_path = resolveSidecar(dir, map.getNpcFile(), {stem + "-npc.xml"});
  const auto spawn_path = resolveSidecar(
      dir, map.getSpawnFile(),
      {stem + "-monster.xml", stem + "-spawn.xml", stem + "-spawns.xml"});

  const bool has_npc_split = !npc_path.empty() || !map.getNpcFile().empty();
  const bool monster_named =
      !spawn_path.empty() &&
      toLowerCopy(spawn_path.filename().string()).ends_with("-monster.xml");

  if (!spawn_path.empty()) {
    const auto filter = (has_npc_split || monster_named)
                            ? IO::SpawnKindFilter::MonstersOnly
                            : IO::SpawnKindFilter::All;
    const auto res = IO::SpawnXmlReader::read(spawn_path, map, filter);
    if (!res.success) {
      spdlog::warn("Failed to load spawn/monster XML '{}': {}",
                   spawn_path.string(), res.error);
    }
  }

  if (!npc_path.empty()) {
    const auto res =
        IO::SpawnXmlReader::read(npc_path, map, IO::SpawnKindFilter::NpcsOnly);
    if (!res.success) {
      spdlog::warn("Failed to load NPC XML '{}': {}", npc_path.string(), res.error);
    }
  }

  // 2. Houses
  const auto house_path =
      resolveSidecar(dir, map.getHouseFile(), {stem + "-house.xml", stem + "-houses.xml"});
  if (!house_path.empty()) {
    const auto res = IO::HouseXmlReader::read(house_path, map);
    if (!res.success) {
      spdlog::warn("Failed to load house XML '{}': {}", house_path.string(), res.error);
    }
  }

  // 3. Zones (OTBM 5)
  const auto zone_path =
      resolveSidecar(dir, map.getZoneFile(), {stem + "-zones.xml", stem + "-zone.xml"});
  if (!zone_path.empty()) {
    const auto res = IO::ZonesXmlReader::read(zone_path, map);
    if (!res.success) {
      spdlog::warn("Failed to load zones XML '{}': {}", zone_path.string(), res.error);
    }
  }

  // 4. Waypoints
  loadWaypoints(otbm_path, map);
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
    spdlog::info("Loaded custom items.xml from: {}", custom_items_xml_path.string());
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
                                      Domain::ChunkedMap &map) {
  const std::filesystem::path dir = otbm_path.parent_path();
  const std::string stem = otbm_path.stem().string();
  const auto waypoint_path =
      resolveSidecar(dir, {}, {stem + "-waypoints.xml", stem + "-waypoint.xml"});

  if (otbm_settings_.waypoint_read == Domain::OtbmReadSource::Otbm) {
    if (map.getWaypoints().empty() && !waypoint_path.empty()) {
      auto result = IO::WaypointXmlReader::read(waypoint_path, map);
      if (!result.success) {
        spdlog::warn("XML waypoint fallback failed for {}: {}",
                     waypoint_path.string(), result.error);
      }
    }
  } else if (!waypoint_path.empty()) {
    map.clearWaypoints();
    auto result = IO::WaypointXmlReader::read(waypoint_path, map);
    if (!result.success) {
      spdlog::warn("XML waypoint load failed for {}: {}",
                   waypoint_path.string(), result.error);
    }
  }
}

} // namespace Services
} // namespace MapEditor
