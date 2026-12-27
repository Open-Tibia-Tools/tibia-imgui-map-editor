#include "Services/Map/MapParityValidator.h"

#include "Domain/Chunk.h"
#include "Domain/House.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapCleanupService.h"
#include "Services/Map/MapFormatChangeAnalyzer.h"
#include "Services/Map/MapParityFixer.h"
#include "Services/Map/MapParityRules.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <string_view>
#include <unordered_set>

namespace MapEditor::Services {
namespace {

constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;

void hashMixU64(uint64_t &h, uint64_t value) noexcept {
  h ^= value;
  h *= kFnvPrime;
}

void hashMixString(uint64_t &h, std::string_view text) noexcept {
  hashMixU64(h, text.size());
  for (char c : text) {
    h ^= static_cast<uint8_t>(c);
    h *= kFnvPrime;
  }
}

[[nodiscard]] bool spawnHasAnyCreature(const Domain::ChunkedMap &map,
                                       const Domain::Position &spawn_pos,
                                       const Domain::Spawn &spawn) {
  if (spawn.radius == -1 || spawn.npc_radius == -1) {
    bool found = false;
    map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
      if (!found && chunk && z == spawn_pos.z && chunk->hasCreatures()) {
        found = true;
      }
    });
    return found;
  }

  const int32_t radius =
      std::max<int32_t>(0, std::max(spawn.radius, spawn.npc_radius));
  if (radius == 0) {
    const Domain::Tile *tile = map.getTile(spawn_pos);
    return tile != nullptr && tile->hasCreature();
  }

  const int32_t min_x = std::max<int32_t>(0, spawn_pos.x - radius);
  const int32_t min_y = std::max<int32_t>(0, spawn_pos.y - radius);
  const int32_t max_x = spawn_pos.x + radius;
  const int32_t max_y = spawn_pos.y + radius;

  std::vector<Domain::Chunk *> chunks;
  map.getVisibleChunks(min_x, min_y, max_x, max_y, spawn_pos.z, chunks);
  for (const Domain::Chunk *chunk : chunks) {
    if (!chunk || !chunk->hasCreatures()) {
      continue;
    }
    const int lx_min = std::max(0, min_x - chunk->world_x);
    const int ly_min = std::max(0, min_y - chunk->world_y);
    const int lx_max =
        std::min(Domain::Chunk::SIZE, max_x - chunk->world_x + 1);
    const int ly_max =
        std::min(Domain::Chunk::SIZE, max_y - chunk->world_y + 1);
    bool found = false;
    chunk->forEachTileInRegion(lx_min, ly_min, lx_max, ly_max,
                               [&](const Domain::Tile *tile) {
                                 if (tile && tile->hasCreature()) {
                                   found = true;
                                 }
                               });
    if (found) {
      return true;
    }
  }
  return false;
}

void buildChunkTileMarkers(const std::vector<ParityIssue> &issues,
                           std::vector<TileParityMarker> &out_markers) {
  out_markers.clear();
  if (issues.empty()) {
    return;
  }
  std::unordered_map<Domain::Position, size_t> pos_to_idx;
  for (const ParityIssue &issue : issues) {
    if (!issue.position.has_value() ||
        issue.severity == ParitySeverity::Info) {
      continue;
    }
    const Domain::Position &pos = *issue.position;
    auto [it, inserted] = pos_to_idx.emplace(pos, out_markers.size());
    if (inserted) {
      out_markers.push_back(TileParityMarker{
          .x = pos.x,
          .y = pos.y,
          .z = pos.z,
          .worst_severity = issue.severity,
          .error_count = static_cast<uint16_t>(
              issue.severity == ParitySeverity::Error ? 1u : 0u),
          .warning_count = static_cast<uint16_t>(
              issue.severity == ParitySeverity::Warning ? 1u : 0u),
      });
    } else {
      TileParityMarker &marker = out_markers[it->second];
      if (issue.severity == ParitySeverity::Error) {
        marker.worst_severity = ParitySeverity::Error;
        if (marker.error_count < 0xFFFFu) {
          marker.error_count++;
        }
      } else if (marker.warning_count < 0xFFFFu) {
        marker.warning_count++;
      }
    }
  }
}

void emitIssue(std::vector<ParityIssue> &out, ParityRuleId rule,
               ParitySeverity severity, std::optional<Domain::Position> pos,
               uint32_t entity_id, std::string message,
               bool can_auto_fix = false) {
  out.push_back(ParityIssue{
      .rule = rule,
      .severity = severity,
      .position = pos,
      .entity_id = entity_id,
      .message = std::move(message),
      .can_auto_fix = can_auto_fix,
  });
}

void appendHeaderAndMetadataIssues(const Domain::ChunkedMap &map,
                                   const Domain::MapFormatProfile &profile,
                                   const Domain::EffectiveFormatRules &rules,
                                   std::vector<ParityIssue> &out_issues) {
  const auto &ver = map.getVersion();

  // P1-06: OTBM V1 deprecation / compatibility warning
  if (profile.otbm_version == Domain::OtbmVersion::V1) {
    emitIssue(out_issues, ParityRuleId::OtbmV1Deprecated,
              ParitySeverity::Warning, std::nullopt, 0u,
              "OTBM V1 (raw=0) is deprecated and desynchronizes inline counts on modern servers.");
  }

  // P0-17: OTBM header items_major / items_minor & supported OTBM version
  std::string header_reason;
  if (!rules.validateHeaderItems(ver.items_major_version,
                                 ver.items_minor_version,
                                 rules.default_otbm_version, &header_reason)) {
    emitIssue(out_issues, ParityRuleId::InvalidHeaderItemsVersion,
              ParitySeverity::Error, std::nullopt, 0u, std::move(header_reason),
              true);
  } else if (!rules.validateHeaderItems(ver.items_major_version,
                                        ver.items_minor_version,
                                        profile.otbm_version, &header_reason)) {
    emitIssue(out_issues, ParityRuleId::InvalidHeaderItemsVersion,
              ParitySeverity::Error, std::nullopt, 0u, std::move(header_reason),
              true);
  }

  // P1-09: GZIP compression under TFS / SRV
  if (profile.compress_gzip && rules.supports_gzip_warning_on_tfs) {
    emitIssue(out_issues, ParityRuleId::GzipUnsupportedOnTfs,
              ParitySeverity::Error, std::nullopt, 0u,
              std::format("GZIP compression is enabled, but {} servers cannot read GZIP OTBM files.",
                          Domain::serverFamilyDisplayName(rules.server_family)),
              true);
  }

  // P2-10: Map description strings & Towns metadata
  for (const auto &desc : map.getDescriptions()) {
    MapParityRules::inspectStringConstraints(desc, "Map description", rules,
                                             std::nullopt, 0u, out_issues);
  }
  for (const auto &town : map.getTowns()) {
    if (town.name.empty()) {
      emitIssue(out_issues, ParityRuleId::InvalidTownMetadata,
                ParitySeverity::Warning, std::nullopt, town.id,
                std::format("Town {} has an empty name.", town.id));
    } else {
      MapParityRules::inspectStringConstraints(town.name, "Town name", rules,
                                               std::nullopt, town.id,
                                               out_issues);
    }
    const Domain::Position &tp = town.temple_position;
    if ((tp.x == 0 && tp.y == 0 && tp.z == 0) ||
        tp.z < Domain::ChunkedMap::FLOOR_MIN ||
        tp.z > Domain::ChunkedMap::FLOOR_MAX) {
      emitIssue(out_issues, ParityRuleId::InvalidTownMetadata,
                ParitySeverity::Warning, std::nullopt, town.id,
                std::format("Town {} ('{}') has invalid temple position ({},{},{}).",
                            town.id, town.name, tp.x, tp.y, tp.z));
    }
  }
  for (const auto &wp : map.getWaypoints()) {
    MapParityRules::inspectStringConstraints(wp.name, "Waypoint name", rules,
                                             wp.position, 0u, out_issues);
  }
}

void appendZoneIssues(const Domain::ChunkedMap &map,
                      const Domain::MapFormatProfile &profile,
                      const Domain::EffectiveFormatRules &rules,
                      std::vector<ParityIssue> &out_issues) {
  const bool check_flag_only =
      Domain::hasFlag(rules.house_policy,
                      Domain::HouseTilePolicy::DropFlagOnlyTiles);

  if (const auto *canary_zones = map.getCanaryZoneStore()) {
    if (rules.rejects_default_zone_name) {
      for (const auto &[zid, zname] : canary_zones->getZones()) {
        if (Utils::equalsIgnoreCaseAscii(zname, "default")) {
          emitIssue(out_issues, ParityRuleId::InvalidZoneConfiguration,
                    ParitySeverity::Error, std::nullopt, zid,
                    std::format("Canary zone {} uses reserved name '{}' (rejected by server).",
                                zid, zname));
        }
      }
    }

    const size_t painted_tiles = canary_zones->spatialIndex().tileCount();
    if (!canary_zones->empty() &&
        (!profile.hasZones() || !rules.allow_canary_tile_zone_19 ||
         profile.zone_system_id != Domain::ZoneSystems::kCanary)) {
      emitIssue(out_issues, ParityRuleId::InvalidZoneConfiguration,
                ParitySeverity::Warning, std::nullopt, 0u,
                std::format("Map contains {} Canary zone tile(s) without an active Canary zone system.",
                            painted_tiles));
    }

    for (uint16_t zid : canary_zones->getUsedZoneIds()) {
      if (canary_zones->getZoneName(zid).empty()) {
        emitIssue(out_issues, ParityRuleId::InvalidZoneConfiguration,
                  ParitySeverity::Warning, std::nullopt, zid,
                  std::format("Canary zone ID {} is painted on tiles but has no definition in zones.xml.",
                              zid));
      }
    }

    if (check_flag_only) {
      for (const auto &[pos, ids] : canary_zones->spatialIndex().allTileZones()) {
        if (ids.empty()) {
          continue;
        }
        const Domain::Tile *tile = map.getTile(pos);
        const bool already_flagged =
            tile != nullptr && MapCleanupService::isFlagOnlyTile(*tile);
        const bool empty_geometry =
            tile == nullptr || (!tile->hasGround() && tile->getItemCount() == 0u);
        if (empty_geometry && !already_flagged) {
          emitIssue(out_issues, ParityRuleId::FlagOnlyTile,
                    ParitySeverity::Warning, pos, ids.front(),
                    "Zone-only tile has no ground and no items under Canary.");
        }
      }
    }
  }

  if (const auto *tfs_zones = map.getTfsZoneStore();
      tfs_zones && !tfs_zones->empty()) {
    if (!profile.hasZones() || !rules.allow_tfs_zone_flag_0x0040 ||
        profile.zone_system_id != Domain::ZoneSystems::kTfs) {
      emitIssue(out_issues, ParityRuleId::InvalidZoneConfiguration,
                ParitySeverity::Warning, std::nullopt, 0u,
                std::format("Map contains {} TFS zone tile(s) (0x0040) without an active TFS zone system.",
                            tfs_zones->spatialIndex().tileCount()));
    }
  }
}

} // namespace

uint64_t MapParityValidator::computeFormatRulesHash(
    const Domain::MapFormatProfile &profile,
    const Domain::EffectiveFormatRules &rules,
    bool catalog_available) noexcept {
  uint64_t h = kFnvOffsetBasis;
  hashMixU64(h, static_cast<uint64_t>(profile.server_family));
  hashMixU64(h, static_cast<uint64_t>(profile.otbm_version));
  hashMixU64(h, profile.compress_gzip ? 1u : 0u);
  hashMixU64(h, profile.use_attribute_map ? 1u : 0u);
  hashMixU64(h, static_cast<uint64_t>(profile.spawn_mode));
  hashMixString(h, profile.zone_system_id);
  hashMixU64(h, static_cast<uint64_t>(profile.fluid_mapping));

  hashMixU64(h, static_cast<uint64_t>(rules.allowed_item_attrs));
  hashMixU64(h, static_cast<uint64_t>(rules.podium_encoding));
  hashMixU64(h, rules.encode_desc_in_attribute_map ? 1u : 0u);
  hashMixU64(h, rules.encode_tier_in_attribute_map ? 1u : 0u);
  hashMixU64(h, rules.podium_supports_look_type_ex ? 1u : 0u);
  hashMixU64(h, rules.max_string_bytes);
  hashMixU64(h, rules.warns_on_non_utf8_0xfd ? 1u : 0u);
  hashMixU64(h, rules.max_tile_visible_things);
  hashMixU64(h, static_cast<uint64_t>(
                    static_cast<uint32_t>(rules.min_spawn_time_sec)));
  hashMixU64(h, static_cast<uint64_t>(rules.house_policy));
  hashMixU64(h, rules.warns_on_deprecated_items ? 1u : 0u);
  hashMixU64(h, rules.warns_on_deequip_transforms ? 1u : 0u);
  hashMixU64(h, rules.hides_zero_client_id_items ? 1u : 0u);
  hashMixU64(h, rules.allow_canary_tile_zone_19 ? 1u : 0u);
  hashMixU64(h, rules.allow_tfs_zone_flag_0x0040 ? 1u : 0u);
  hashMixU64(h, catalog_available ? 1u : 0u);
  for (const auto &rule : rules.custom_native_attrs) {
    hashMixU64(h, rule.wire_id);
    hashMixU64(h, static_cast<uint64_t>(rule.format));
    hashMixString(h, rule.generic_key);
  }
  return h;
}

void MapParityValidator::clearCache() noexcept {
  cached_map_ = nullptr;
  cached_format_rules_hash_ = 0;
  cached_catalog_epoch_ = 0;
  scan_generation_ = 0;
  chunk_cache_.clear();
  tile_worst_severity_.clear();
  for (auto &vec : global_floor_markers_) {
    vec.clear();
  }
  floor_marker_counts_.fill(0u);
  last_report_ = ParityScanReport{};
}

size_t MapParityValidator::getFloorMarkerCount(int16_t floor) const noexcept {
  if (floor < Domain::ChunkedMap::FLOOR_MIN ||
      floor > Domain::ChunkedMap::FLOOR_MAX) {
    return 0u;
  }
  return floor_marker_counts_[static_cast<size_t>(floor)];
}

std::optional<ParitySeverity>
MapParityValidator::getTileWorstSeverity(
    const Domain::Position &pos) const noexcept {
  if (auto it = tile_worst_severity_.find(pos);
      it != tile_worst_severity_.end()) {
    return it->second;
  }
  return std::nullopt;
}

std::span<const TileParityMarker> MapParityValidator::getChunkTileMarkers(
    int32_t cx, int32_t cy, int16_t floor) const noexcept {
  const ChunkKey key{.cx = cx, .cy = cy, .floor = floor};
  if (auto it = chunk_cache_.find(key); it != chunk_cache_.end()) {
    return it->second.tile_markers;
  }
  return {};
}

std::span<const TileParityMarker>
MapParityValidator::getGlobalFloorMarkers(int16_t floor) const noexcept {
  if (floor < Domain::ChunkedMap::FLOOR_MIN ||
      floor > Domain::ChunkedMap::FLOOR_MAX) {
    return {};
  }
  return global_floor_markers_[static_cast<size_t>(floor)];
}

void MapParityValidator::scanChunk(const Domain::Chunk &chunk, int16_t floor,
                                   const Domain::MapFormatProfile &profile,
                                   const Domain::EffectiveFormatRules &rules,
                                   const Domain::ItemDefinitionStore *catalog,
                                   bool catalog_available,
                                   ChunkParitySummary &out) {
  out.issues.clear();
  out.tile_markers.clear();
  out.live_house_ids.clear();
  out.spawn_positions.clear();

  std::unordered_set<uint32_t> chunk_houses;
  chunk.forEachTile([&](const Domain::Tile *tile) {
    if (!tile) {
      return;
    }
    if (tile->isHouseTile()) {
      chunk_houses.insert(tile->getHouseId());
    }
    if (tile->hasSpawn()) {
      out.spawn_positions.push_back(
          Domain::Position{tile->getX(), tile->getY(), floor});
    }
    MapParityRules::inspectTileParity(*tile, floor, profile, rules, catalog,
                                      catalog_available, out.issues);
  });

  out.live_house_ids.assign(chunk_houses.begin(), chunk_houses.end());
  buildChunkTileMarkers(out.issues, out.tile_markers);
}

void MapParityValidator::appendGlobalAndEntityIssues(
    const Domain::ChunkedMap &map, const Domain::MapFormatProfile &profile,
    const Domain::EffectiveFormatRules &rules,
    std::vector<ParityIssue> &out_issues) const {
  appendHeaderAndMetadataIssues(map, profile, rules, out_issues);

  // P0-09: 0-tile houses (uses live_house_ids cached per chunk)
  if (Domain::hasFlag(rules.house_policy,
                      Domain::HouseTilePolicy::DisallowZeroTileHouses) &&
      !map.getHouses().empty()) {
    std::unordered_set<uint32_t> live_houses;
    for (const auto &[key, summary] : chunk_cache_) {
      (void)key;
      for (uint32_t hid : summary.live_house_ids) {
        live_houses.insert(hid);
      }
    }
    for (const auto &[house_id, house_ptr] : map.getHouses()) {
      if (!house_ptr || live_houses.contains(house_id)) {
        continue;
      }
      out_issues.push_back(ParityIssue{
          .rule = ParityRuleId::ZeroTileHouse,
          .severity = ParitySeverity::Error,
          .position = std::nullopt,
          .entity_id = house_id,
          .message = std::format(
              "House {} ('{}') has 0 tiles and aborts Houses::loadHousesXML().",
              house_id, house_ptr->name),
          .can_auto_fix = true,
      });
    }
  }

  // P2-08: Empty spawn regions (uses spawn_positions cached per chunk)
  for (const auto &[key, summary] : chunk_cache_) {
    (void)key;
    for (const Domain::Position &spawn_pos : summary.spawn_positions) {
      const Domain::Tile *tile = map.getTile(spawn_pos);
      const Domain::Spawn *spawn = tile ? tile->getSpawn() : nullptr;
      if (spawn && !spawnHasAnyCreature(map, spawn_pos, *spawn)) {
        out_issues.push_back(ParityIssue{
            .rule = ParityRuleId::EmptySpawnRegion,
            .severity = ParitySeverity::Info,
            .position = spawn_pos,
            .entity_id = 0u,
            .message = std::format(
                "Spawn region at ({},{},{}) with radius {} contains 0 creatures.",
                spawn_pos.x, spawn_pos.y, spawn_pos.z, spawn->radius),
            .can_auto_fix = false,
        });
      }
    }
  }

  appendZoneIssues(map, profile, rules, out_issues);
}

void MapParityValidator::rebuildOverlayIndices() {
  tile_worst_severity_.clear();
  for (auto &vec : global_floor_markers_) {
    vec.clear();
  }
  floor_marker_counts_.fill(0u);

  for (const auto &[key, summary] : chunk_cache_) {
    if (key.floor >= Domain::ChunkedMap::FLOOR_MIN &&
        key.floor <= Domain::ChunkedMap::FLOOR_MAX) {
      floor_marker_counts_[static_cast<size_t>(key.floor)] +=
          summary.tile_markers.size();
    }
    for (const TileParityMarker &marker : summary.tile_markers) {
      const Domain::Position pos{marker.x, marker.y, marker.z};
      auto [it, inserted] =
          tile_worst_severity_.emplace(pos, marker.worst_severity);
      if (!inserted &&
          static_cast<uint8_t>(marker.worst_severity) >
              static_cast<uint8_t>(it->second)) {
        it->second = marker.worst_severity;
      }
    }
  }

  std::unordered_map<Domain::Position, size_t> global_marker_idx;
  for (const ParityIssue &issue : last_report_.issues) {
    if (!issue.position.has_value() ||
        issue.severity == ParitySeverity::Info) {
      continue;
    }
    const Domain::Position &pos = *issue.position;
    if (pos.z < Domain::ChunkedMap::FLOOR_MIN ||
        pos.z > Domain::ChunkedMap::FLOOR_MAX) {
      continue;
    }
    auto existing_it = tile_worst_severity_.find(pos);
    const bool already_in_chunk =
        existing_it != tile_worst_severity_.end() &&
        static_cast<uint8_t>(existing_it->second) >=
            static_cast<uint8_t>(issue.severity);
    if (existing_it == tile_worst_severity_.end()) {
      tile_worst_severity_.emplace(pos, issue.severity);
    } else if (static_cast<uint8_t>(issue.severity) >
               static_cast<uint8_t>(existing_it->second)) {
      existing_it->second = issue.severity;
    }
    if (already_in_chunk) {
      continue;
    }
    auto &floor_vec = global_floor_markers_[static_cast<size_t>(pos.z)];
    auto [git, inserted] = global_marker_idx.emplace(pos, floor_vec.size());
    if (inserted) {
      floor_vec.push_back(TileParityMarker{
          .x = pos.x,
          .y = pos.y,
          .z = pos.z,
          .worst_severity = issue.severity,
          .error_count = static_cast<uint16_t>(
              issue.severity == ParitySeverity::Error ? 1u : 0u),
          .warning_count = static_cast<uint16_t>(
              issue.severity == ParitySeverity::Warning ? 1u : 0u),
      });
      floor_marker_counts_[static_cast<size_t>(pos.z)]++;
    } else {
      TileParityMarker &m = floor_vec[git->second];
      if (issue.severity == ParitySeverity::Error) {
        m.worst_severity = ParitySeverity::Error;
        if (m.error_count < 0xFFFFu) m.error_count++;
      } else if (m.warning_count < 0xFFFFu) {
        m.warning_count++;
      }
    }
  }
}

const ParityScanReport &MapParityValidator::scan(
    const Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    uint64_t catalog_epoch, const Domain::ClientVersion *client) {
  const auto &ver = map.getVersion();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      map.getFormatProfile(), client, ver.items_major_version,
      ver.items_minor_version);
  return scanWithRules(map, rules, catalog, catalog_epoch);
}

const ParityScanReport &MapParityValidator::scan(
    const Domain::ChunkedMap &map, const ClientDataService *client_data,
    const Domain::ClientVersion *client) {
  const Domain::ItemDefinitionStore *catalog =
      client_data ? &client_data->getItemDefinitionStore() : nullptr;
  const uint64_t epoch = client_data ? client_data->getCatalogEpoch() : 0u;
  return scan(map, catalog, epoch, client);
}

const ParityScanReport &MapParityValidator::scanWithRules(
    const Domain::ChunkedMap &map, const Domain::EffectiveFormatRules &rules,
    const Domain::ItemDefinitionStore *catalog, uint64_t catalog_epoch) {
  const auto start_clock = std::chrono::steady_clock::now();

  const Domain::MapFormatProfile &profile = map.getFormatProfile();
  const bool catalog_available =
      catalog != nullptr && !catalog->getItemTypes().empty();
  const uint64_t rules_hash =
      computeFormatRulesHash(profile, rules, catalog_available);

  if (cached_map_ != &map || cached_format_rules_hash_ != rules_hash ||
      cached_catalog_epoch_ != catalog_epoch) {
    chunk_cache_.clear();
    cached_map_ = &map;
    cached_format_rules_hash_ = rules_hash;
    cached_catalog_epoch_ = catalog_epoch;
  }

  const uint64_t gen = ++scan_generation_;
  ParityScanStats stats;

  map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
    if (!chunk || chunk->isEmpty()) {
      return;
    }
    stats.chunks_total++;
    const ChunkKey key{
        .cx = chunk->world_x >> 5,
        .cy = chunk->world_y >> 5,
        .floor = z,
    };
    const uint32_t version = chunk->getContentVersion();
    auto [it, inserted] = chunk_cache_.try_emplace(key);
    ChunkParitySummary &entry = it->second;

    if (!inserted && entry.content_version == version &&
        entry.format_rules_hash == rules_hash &&
        entry.catalog_epoch == catalog_epoch) {
      entry.last_seen_scan_gen = gen;
      stats.chunks_reused++;
      return;
    }

    scanChunk(*chunk, z, profile, rules, catalog, catalog_available, entry);
    entry.content_version = version;
    entry.format_rules_hash = rules_hash;
    entry.catalog_epoch = catalog_epoch;
    entry.last_seen_scan_gen = gen;
    stats.chunks_rescanned++;
  });

  if (chunk_cache_.size() > stats.chunks_total) {
    for (auto it = chunk_cache_.begin(); it != chunk_cache_.end();) {
      if (it->second.last_seen_scan_gen != gen) {
        it = chunk_cache_.erase(it);
        stats.chunks_purged++;
      } else {
        ++it;
      }
    }
  }

  ParityScanReport report;
  appendGlobalAndEntityIssues(map, profile, rules, report.issues);
  for (const auto &[key, summary] : chunk_cache_) {
    (void)key;
    report.issues.insert(report.issues.end(), summary.issues.begin(),
                         summary.issues.end());
  }

  uint32_t next_id = 1u;
  for (ParityIssue &issue : report.issues) {
    issue.id = next_id++;
    switch (issue.severity) {
    case ParitySeverity::Error:   report.error_count++; break;
    case ParitySeverity::Warning: report.warning_count++; break;
    case ParitySeverity::Info:    report.info_count++; break;
    }
    if (issue.can_auto_fix) {
      report.fixable_count++;
    }
  }

  const auto end_clock = std::chrono::steady_clock::now();
  stats.scan_time_ms =
      std::chrono::duration<double, std::milli>(end_clock - start_clock).count();
  report.stats = stats;

  last_report_ = std::move(report);
  rebuildOverlayIndices();
  return last_report_;
}

ParityFixResult MapParityValidator::fixIssue(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    const Domain::EffectiveFormatRules &rules, const ParityIssue &issue,
    Domain::History::HistoryManager *history) const {
  return MapParityFixer::fixIssue(map, catalog, rules, issue, history);
}

ParityFixResult MapParityValidator::fixAllSafe(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    const Domain::EffectiveFormatRules &rules,
    std::span<const ParityIssue> issues,
    Domain::History::HistoryManager *history) const {
  return MapParityFixer::fixAllSafe(map, catalog, rules, issues, history);
}

ParityFixResult MapParityValidator::fixAllSafe(
    Domain::ChunkedMap &map, const ClientDataService *client_data,
    const Domain::ClientVersion *client,
    Domain::History::HistoryManager *history) {
  if (cached_map_ != &map) {
    scan(map, client_data, client);
  }
  const auto &ver = map.getVersion();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      map.getFormatProfile(), client, ver.items_major_version,
      ver.items_minor_version);
  return MapParityFixer::fixAllSafe(map, client_data, rules,
                                    last_report_.issues, history);
}

ParityFixResult MapParityValidator::remapFluidSubtypes(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    Domain::FluidMapping from_mapping, Domain::FluidMapping to_mapping,
    Domain::History::HistoryManager *history) {
  return MapParityFixer::remapFluidSubtypes(map, catalog, from_mapping,
                                            to_mapping, history);
}

ParityFixResult MapParityValidator::remapFluidSubtypes(
    Domain::ChunkedMap &map, const ClientDataService *client_data,
    Domain::FluidMapping from_mapping, Domain::FluidMapping to_mapping,
    Domain::History::HistoryManager *history) {
  return MapParityFixer::remapFluidSubtypes(map, client_data, from_mapping,
                                            to_mapping, history);
}

FormatChangeAnalysis MapParityValidator::analyzeFormatChange(
    const Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    const Domain::MapFormatProfile &current_profile,
    const Domain::MapFormatProfile &proposed_profile,
    const Domain::ClientVersion *client_version,
    const Domain::MapFormatProfile *workspace_intent,
    uint32_t proposed_items_major, uint32_t proposed_items_minor) {
  return MapFormatChangeAnalyzer::analyze(
      map, catalog, current_profile, proposed_profile, client_version,
      workspace_intent, proposed_items_major, proposed_items_minor);
}

FormatChangeAnalysis MapParityValidator::analyzeFormatChange(
    const Domain::ChunkedMap &map, const ClientDataService *client_data,
    const Domain::MapFormatProfile &current_profile,
    const Domain::MapFormatProfile &proposed_profile,
    const Domain::ClientVersion *client_version,
    const Domain::MapFormatProfile *workspace_intent,
    uint32_t proposed_items_major, uint32_t proposed_items_minor) {
  return MapFormatChangeAnalyzer::analyze(
      map, client_data, current_profile, proposed_profile, client_version,
      workspace_intent, proposed_items_major, proposed_items_minor);
}

} // namespace MapEditor::Services
