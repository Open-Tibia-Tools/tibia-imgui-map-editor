#include "Services/Properties/MapPropertyService.h"

#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapFormatProfile.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Map/MapParityFixer.h"
#include <format>

namespace MapEditor::Services::Properties::MapPropertyService {

namespace {

[[nodiscard]] std::string
resolveSpawnCodecId(const Domain::MapFormatProfile &cur_profile,
                    Domain::SpawnStorageMode next_mode,
                    const std::string &requested_codec_id) {
  auto defaultFor = [](Domain::SpawnStorageMode mode) -> std::string {
    return mode == Domain::SpawnStorageMode::SplitMonsterNpc
               ? std::string(Domain::SpawnCodecs::kCanarySplit)
               : std::string(Domain::SpawnCodecs::kTfsUnified);
  };
  if (requested_codec_id.empty()) {
    return defaultFor(next_mode);
  }
  const bool is_standard_codec =
      requested_codec_id == Domain::SpawnCodecs::kTfsUnified ||
      requested_codec_id == Domain::SpawnCodecs::kCanarySplit;
  if (next_mode != cur_profile.spawn_mode &&
      requested_codec_id == cur_profile.spawn_codec_id && is_standard_codec) {
    return defaultFor(next_mode);
  }
  return requested_codec_id;
}

} // namespace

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
  const auto &profile = map.getFormatProfile();
  summary.server_family = profile.server_family;
  summary.otbm_version = profile.otbm_version;
  summary.items_major = ver.items_major_version;
  summary.items_minor = ver.items_minor_version;
  summary.compress_gzip = profile.compress_gzip;
  summary.use_attribute_map = profile.use_attribute_map;
  summary.spawn_mode = profile.spawn_mode;
  summary.spawn_codec_id = profile.spawn_codec_id;
  summary.zone_system_id = profile.zone_system_id;
  summary.fluid_mapping = profile.fluid_mapping;
  summary.server_family_label =
      std::string(Domain::serverFamilyDisplayName(profile.server_family));

  summary.client_version_name = std::format("Unknown (v{})", ver.client_version);
  if (registry) {
    if (const auto *cv = registry->findBestMatch(ver.items_minor_version,
                                                 ver.items_major_version)) {
      summary.client_version_name =
          std::format("{} ({})", cv->getName(), cv->getVersion());
    }
  }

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
  const auto &profile = map.getFormatProfile();
  const auto &ver = map.getVersion();
  return MapPropertyEdit{
      .description = descriptions.empty() ? std::string{} : descriptions.front(),
      .house_file = map.getHouseFile(),
      .spawn_file = map.getSpawnFile(),
      .monster_file = map.getMonsterFile(),
      .npc_file = map.getNpcFile(),
      .zone_file = map.getZoneFile(),
      .waypoint_file = map.getWaypointFile(),
      .server_family = profile.server_family,
      .otbm_version = profile.otbm_version,
      .compress_gzip = profile.compress_gzip,
      .use_attribute_map = profile.use_attribute_map,
      .spawn_mode = profile.spawn_mode,
      .spawn_codec_id = profile.spawn_codec_id,
      .zone_system_id = profile.zone_system_id,
      .fluid_mapping = profile.fluid_mapping,
      .items_major = ver.items_major_version,
      .items_minor = ver.items_minor_version,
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

  const auto &cur_profile = map.getFormatProfile();
  Domain::MapFormatProfile next_profile = cur_profile;
  next_profile.server_family = edit.server_family;
  next_profile.otbm_version = edit.otbm_version;
  next_profile.compress_gzip = edit.compress_gzip;
  next_profile.use_attribute_map = edit.use_attribute_map;
  next_profile.spawn_mode = edit.spawn_mode;
  next_profile.spawn_codec_id =
      resolveSpawnCodecId(cur_profile, edit.spawn_mode, edit.spawn_codec_id);
  next_profile.zone_system_id = edit.zone_system_id;
  next_profile.fluid_mapping = edit.fluid_mapping;

  const bool format_changed =
      next_profile.server_family != cur_profile.server_family ||
      next_profile.otbm_version != cur_profile.otbm_version ||
      next_profile.compress_gzip != cur_profile.compress_gzip ||
      next_profile.use_attribute_map != cur_profile.use_attribute_map ||
      next_profile.spawn_mode != cur_profile.spawn_mode ||
      next_profile.spawn_codec_id != cur_profile.spawn_codec_id ||
      next_profile.zone_system_id != cur_profile.zone_system_id ||
      next_profile.fluid_mapping != cur_profile.fluid_mapping;
  if (format_changed) {
    next_profile.source = Domain::FormatDetectionSource::ExplicitUser;
  }

  plan.next_format_profile = std::move(next_profile);
  plan.next_items_major = edit.items_major;
  plan.next_items_minor = edit.items_minor;

  const auto &cur_ver = map.getVersion();
  const bool version_changed =
      plan.next_items_major != cur_ver.items_major_version ||
      plan.next_items_minor != cur_ver.items_minor_version ||
      Domain::toRawOtbmVersion(plan.next_format_profile.otbm_version) !=
          cur_ver.otbm_version;

  plan.has_changes = plan.next_descriptions != existing ||
                     plan.house_file != map.getHouseFile() ||
                     plan.spawn_file != map.getSpawnFile() ||
                     plan.monster_file != map.getMonsterFile() ||
                     plan.npc_file != map.getNpcFile() ||
                     plan.zone_file != map.getZoneFile() ||
                     plan.waypoint_file != map.getWaypointFile() ||
                     format_changed || version_changed;
  return plan;
}

MapPropertyApplyResult applyMapProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const MapPropertyPlan &plan, const MapPropertyApplyOptions &options) {
  MapPropertyApplyResult result{};
  if (!plan.supported || !isSupported(map)) {
    return result;
  }

  const bool apply_props = plan.has_changes;
  const bool remap_requested =
      options.fluid_remap.has_value() && options.fluid_remap->isActive();
  std::vector<Domain::Position> remap_positions;
  if (remap_requested) {
    remap_positions = MapParityFixer::collectFluidRemapPositions(
        map, options.fluid_remap->catalog, options.fluid_remap->from,
        options.fluid_remap->to);
  }

  if (!apply_props && remap_positions.empty()) {
    return result;
  }

  if (history) {
    history->beginOperation(
        !remap_positions.empty() ? "Edit map properties & remap fluids"
                                 : "Edit map properties",
        Domain::History::ActionType::Properties, nullptr);
    if (apply_props) {
      history->recordMapPropertiesBefore(&map);
    }
    if (!remap_positions.empty()) {
      history->reserveTiles(remap_positions.size());
      for (const auto &pos : remap_positions) {
        history->recordTileBefore(pos, map.getTile(pos));
      }
    }
  }

  if (apply_props) {
    // Update map-level metadata and 3-axis format profile only; never mutates
    // tile/item generic_attributes or opaque_attributes in memory.
    map.setDescriptions(plan.next_descriptions);
    map.setHouseFile(plan.house_file);
    map.setSpawnFile(plan.spawn_file);
    map.setMonsterFile(plan.monster_file);
    map.setNpcFile(plan.npc_file);
    map.setZoneFile(plan.zone_file);
    map.setWaypointFile(plan.waypoint_file);
    map.setFormatProfile(plan.next_format_profile);

    if (options.zone_codecs) {
      const IO::ZoneCodecRegistry *codecs = options.zone_codecs;
      map.ensureZoneStoreForProfile(
          [codecs](std::string_view id) {
            return codecs->createEmptyStore(id);
          });
    } else {
      map.ensureZoneStoreForProfile();
    }

    auto next_ver = map.getVersion();
    next_ver.otbm_version =
        Domain::toRawOtbmVersion(plan.next_format_profile.otbm_version);
    next_ver.items_major_version = plan.next_items_major;
    next_ver.items_minor_version = plan.next_items_minor;
    map.setVersion(next_ver);
    result.properties_applied = true;
  }

  if (!remap_positions.empty()) {
    result.fluid_items_remapped = MapParityFixer::remapFluidsOnPositions(
        map, options.fluid_remap->catalog, remap_positions,
        options.fluid_remap->from, options.fluid_remap->to,
        &result.affected_positions);
  }

  if (result.anyChanged()) {
    map.markChanged();
    if (history) {
      history->endOperation(&map, nullptr);
    }
  } else if (history) {
    history->cancelOperation();
  }
  return result;
}

MapPropertyApplyResult applyMapProperties(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history_view,
    const MapPropertyPlan &plan, const MapPropertyApplyOptions &options) {
  Domain::ChunkedMap *map = document.getMap();
  if (!map) {
    return {};
  }
  MapPropertyApplyOptions eff_options = options;
  if (eff_options.fluid_remap.has_value() &&
      eff_options.fluid_remap->catalog == nullptr) {
    if (const auto *cd = document.getClientData()) {
      eff_options.fluid_remap->catalog = &cd->getItemDefinitionStore();
    }
  }
  const MapPropertyApplyResult result = applyMapProperties(
      *map, &history_view.getHistoryManager(), plan, eff_options);
  if (result.anyChanged()) {
    document.setModified(true);
    if (!result.affected_positions.empty()) {
      document.notifyTilesMutated(result.affected_positions);
    }
  }
  return result;
}

bool applyMapProperties(Domain::ChunkedMap &map,
                        Domain::History::HistoryManager *history,
                        const MapPropertyPlan &plan) {
  return applyMapProperties(map, history, plan, MapPropertyApplyOptions{})
      .properties_applied;
}

bool applyMapProperties(Core::IMapDocumentView &document,
                        Core::ISessionHistoryView &history_view,
                        const MapPropertyPlan &plan) {
  return applyMapProperties(document, history_view, plan,
                            MapPropertyApplyOptions{})
      .properties_applied;
}

} // namespace MapEditor::Services::Properties::MapPropertyService
