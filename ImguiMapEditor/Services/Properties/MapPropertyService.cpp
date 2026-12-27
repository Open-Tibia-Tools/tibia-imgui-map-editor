#include "Services/Properties/MapPropertyService.h"

#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapFormatProfile.h"
#include "Services/ClientVersionRegistry.h"
#include <format>

namespace MapEditor::Services::Properties::MapPropertyService {

bool isSupported(const Domain::ChunkedMap &map) noexcept {
  return map.getFormatProfile().container_format ==
         Domain::MapContainerFormat::Otbm;
}

MapMetadataSummary
readMapMetadata(const Domain::ChunkedMap &map,
                const Services::ClientVersionRegistry *registry) {
  MapMetadataSummary summary{};
  summary.map_name = map.getName();
  summary.map_width = map.getWidth();
  summary.map_height = map.getHeight();

  const auto &ver = map.getVersion();
  summary.otbm_version = ver.otbm_version;
  summary.items_major = ver.items_major_version;
  summary.items_minor = ver.items_minor_version;

  summary.client_version_name = std::format("Unknown (v{})", ver.client_version);
  if (registry) {
    if (const auto *cv = registry->findBestMatch(ver.items_minor_version,
                                                 ver.items_major_version)) {
      summary.client_version_name =
          std::format("{} ({})", cv->getName(), cv->getVersion());
    }
  }

  const auto &profile = map.getFormatProfile();
  summary.spawn_format_label = profile.usesSplitSpawns()
                                   ? "Split (-monster.xml + -npc.xml)"
                                   : "Unified (-spawn.xml)";
  if (profile.zone_system_id.empty()) {
    summary.zone_system_label = "None";
  } else if (profile.zone_system_id == Domain::ZoneSystems::kCanary) {
    summary.zone_system_label = "Canary (zones.xml + TileZone)";
  } else if (profile.zone_system_id == Domain::ZoneSystems::kTfs) {
    summary.zone_system_label = "TFS (OTBM flag 0x0040 IDs)";
  } else {
    summary.zone_system_label = profile.zone_system_id;
  }

  return summary;
}

MapPropertyEdit readMapProperties(const Domain::ChunkedMap &map) {
  const auto &descriptions = map.getDescriptions();
  return MapPropertyEdit{
      .description = descriptions.empty() ? std::string{} : descriptions.front(),
      .house_file = map.getHouseFile(),
      .spawn_file = map.getSpawnFile(),
      .monster_file = map.getMonsterFile(),
      .npc_file = map.getNpcFile(),
      .zone_file = map.getZoneFile(),
      .waypoint_file = map.getWaypointFile(),
  };
}

MapPropertyPlan planMapProperties(const Domain::ChunkedMap &map,
                                  const MapPropertyEdit &edit) {
  MapPropertyPlan plan{};
  plan.supported = isSupported(map);
  if (!plan.supported) {
    return plan;
  }

  const auto &existing = map.getDescriptions();
  if (!edit.description.empty()) {
    plan.next_descriptions.push_back(edit.description);
    if (existing.size() > 1u) {
      plan.next_descriptions.insert(plan.next_descriptions.end(),
                                    existing.begin() + 1, existing.end());
    }
  } else if (existing.size() > 1u) {
    plan.next_descriptions.assign(existing.begin() + 1, existing.end());
  }

  plan.house_file = edit.house_file;
  plan.spawn_file = edit.spawn_file;
  plan.monster_file = edit.monster_file;
  plan.npc_file = edit.npc_file;
  plan.zone_file = edit.zone_file;
  plan.waypoint_file = edit.waypoint_file;

  plan.has_changes = plan.next_descriptions != existing ||
                     plan.house_file != map.getHouseFile() ||
                     plan.spawn_file != map.getSpawnFile() ||
                     plan.monster_file != map.getMonsterFile() ||
                     plan.npc_file != map.getNpcFile() ||
                     plan.zone_file != map.getZoneFile() ||
                     plan.waypoint_file != map.getWaypointFile();
  return plan;
}

bool applyMapProperties(Domain::ChunkedMap &map,
                        Domain::History::HistoryManager *history,
                        const MapPropertyPlan &plan) {
  if (!plan.supported || !plan.has_changes || !isSupported(map)) {
    return false;
  }

  if (history) {
    history->beginOperation("Edit map properties",
                            Domain::History::ActionType::Properties, nullptr);
    history->recordMapPropertiesBefore(&map);
  }

  map.setDescriptions(plan.next_descriptions);
  map.setHouseFile(plan.house_file);
  map.setSpawnFile(plan.spawn_file);
  map.setMonsterFile(plan.monster_file);
  map.setNpcFile(plan.npc_file);
  map.setZoneFile(plan.zone_file);
  map.setWaypointFile(plan.waypoint_file);
  map.markChanged();

  if (history) {
    history->endOperation(&map, nullptr);
  }
  return true;
}

bool applyMapProperties(Core::IMapDocumentView &document,
                        Core::ISessionHistoryView &history_view,
                        const MapPropertyPlan &plan) {
  Domain::ChunkedMap *map = document.getMap();
  if (!map) {
    return false;
  }
  const bool applied =
      applyMapProperties(*map, &history_view.getHistoryManager(), plan);
  if (applied) {
    document.setModified(true);
  }
  return applied;
}

} // namespace MapEditor::Services::Properties::MapPropertyService
