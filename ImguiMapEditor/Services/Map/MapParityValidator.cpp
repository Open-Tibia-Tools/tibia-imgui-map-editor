#include "Services/Map/MapParityValidator.h"

#include "Domain/Chunk.h"
#include "Domain/House.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/ClientDataService.h" // Wave 6 merge hook: remove after w6d merge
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
  for (char c : text) hashMixU64(h, static_cast<uint8_t>(c));
}

[[nodiscard]] uint64_t
computeGlobalOverlayHash(std::span<const ParityIssue> global_issues) noexcept {
  uint64_t h = kFnvOffsetBasis;
  for (const ParityIssue &issue : global_issues) {
    if (!issue.position.has_value() || issue.severity == ParitySeverity::Info) {
      continue;
    }
    hashMixU64(h, issue.position->pack());
    hashMixU64(h, static_cast<uint64_t>(issue.severity));
  }
  return h;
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
    if (!chunk || !chunk->hasCreatures()) continue;
    const int lx0 = std::max(0, min_x - chunk->world_x);
    const int ly0 = std::max(0, min_y - chunk->world_y);
    const int lx1 = std::min(Domain::Chunk::SIZE, max_x - chunk->world_x + 1);
    const int ly1 = std::min(Domain::Chunk::SIZE, max_y - chunk->world_y + 1);
    bool found = false;
    chunk->forEachTileInRegion(lx0, ly0, lx1, ly1, [&](const Domain::Tile *t) {
      if (t && t->hasCreature()) found = true;
    });
    if (found) return true;
  }
  return false;
}

void accumulateTileMarker(
    std::vector<TileParityMarker> &markers,
    std::unordered_map<Domain::Position, size_t> &pos_to_idx,
    const Domain::Position &pos, ParitySeverity severity) {
  auto [it, inserted] = pos_to_idx.emplace(pos, markers.size());
  if (inserted) {
    const bool is_err = (severity == ParitySeverity::Error);
    markers.push_back(TileParityMarker{
        .x = pos.x, .y = pos.y, .z = pos.z, .worst_severity = severity,
        .error_count = static_cast<uint16_t>(is_err ? 1u : 0u),
        .warning_count = static_cast<uint16_t>(is_err ? 0u : 1u)});
    return;
  }
  TileParityMarker &marker = markers[it->second];
  if (severity == ParitySeverity::Error) {
    marker.worst_severity = ParitySeverity::Error;
    if (marker.error_count < 0xFFFFu) marker.error_count++;
  } else if (marker.warning_count < 0xFFFFu) {
    marker.warning_count++;
  }
}

void buildChunkTileMarkers(const std::vector<ParityIssue> &issues,
                           std::vector<TileParityMarker> &out_markers) {
  out_markers.clear();
  if (issues.empty()) return;
  std::unordered_map<Domain::Position, size_t> pos_to_idx;
  for (const ParityIssue &issue : issues) {
    if (issue.position.has_value() && issue.severity != ParitySeverity::Info) {
      accumulateTileMarker(out_markers, pos_to_idx, *issue.position,
                           issue.severity);
    }
  }
}

void emitIssue(std::vector<ParityIssue> &out, ParityRuleId rule,
               ParitySeverity severity, std::optional<Domain::Position> pos,
               uint32_t entity_id, std::string message,
               bool can_auto_fix = false) {
  out.push_back(ParityIssue{.rule = rule, .severity = severity,
                            .position = pos, .entity_id = entity_id,
                            .message = std::move(message),
                            .can_auto_fix = can_auto_fix});
}

void appendHeaderAndMetadataIssues(const Domain::ChunkedMap &map,
                                   const Domain::MapFormatProfile &profile,
                                   const Domain::EffectiveFormatRules &rules,
                                   std::vector<ParityIssue> &out_issues) {
  const auto &ver = map.getVersion();

  if (profile.otbm_version == Domain::OtbmVersion::V1) {
    emitIssue(out_issues, ParityRuleId::OtbmV1Deprecated, ParitySeverity::Warning,
              std::nullopt, 0u,
              "OTBM V1 (raw=0) is deprecated and desynchronizes inline counts on modern servers.");
  }

  std::string header_reason;
  if (!rules.validateHeaderItems(ver.items_major_version, ver.items_minor_version,
                                 rules.default_otbm_version, &header_reason) ||
      !rules.validateHeaderItems(ver.items_major_version, ver.items_minor_version,
                                 profile.otbm_version, &header_reason)) {
    emitIssue(out_issues, ParityRuleId::InvalidHeaderItemsVersion,
              ParitySeverity::Error, std::nullopt, 0u,
              std::move(header_reason), true);
  }

  if (profile.compress_gzip && rules.warns_on_gzip_compression) {
    emitIssue(out_issues, ParityRuleId::GzipUnsupportedOnTfs, ParitySeverity::Error,
              std::nullopt, 0u,
              std::format("GZIP compression is enabled, but {} servers cannot read GZIP OTBM files.",
                          Domain::serverFamilyDisplayName(rules.server_family)),
              true);
  }

  for (const auto &desc : map.getDescriptions()) {
    MapParityRules::inspectStringConstraints(desc, "Map description", rules,
                                             std::nullopt, 0u, out_issues);
  }
  for (const auto &town : map.getTowns()) {
    if (town.name.empty()) {
      emitIssue(out_issues, ParityRuleId::InvalidTownMetadata, ParitySeverity::Warning,
                std::nullopt, town.id, std::format("Town {} has an empty name.", town.id));
    } else {
      MapParityRules::inspectStringConstraints(town.name, "Town name", rules,
                                               std::nullopt, town.id, out_issues);
    }
    const Domain::Position &tp = town.temple_position;
    if ((tp.x == 0 && tp.y == 0 && tp.z == 0) ||
        tp.z < Domain::ChunkedMap::FLOOR_MIN ||
        tp.z > Domain::ChunkedMap::FLOOR_MAX) {
      emitIssue(out_issues, ParityRuleId::InvalidTownMetadata, ParitySeverity::Warning,
                std::nullopt, town.id,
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
  const bool check_flag_only = Domain::hasFlag(
      rules.house_policy, Domain::HouseTilePolicy::DropFlagOnlyTiles);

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

    if (!canary_zones->empty() &&
        (!profile.hasZones() || !rules.allow_canary_tile_zone_19 ||
         profile.zone_system_id != Domain::ZoneSystems::kCanary)) {
      emitIssue(out_issues, ParityRuleId::InvalidZoneConfiguration,
                ParitySeverity::Warning, std::nullopt, 0u,
                std::format("Map contains {} Canary zone tile(s) without an active Canary zone system.",
                            canary_zones->spatialIndex().tileCount()));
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
        if (ids.empty()) continue;
        const Domain::Tile *tile = map.getTile(pos);
        const bool already_flagged =
            tile != nullptr && MapCleanupService::isFlagOnlyTile(*tile);
        const bool empty_geometry =
            tile == nullptr || (!tile->hasGround() && tile->getItemCount() == 0u);
        if (empty_geometry && !already_flagged) {
          emitIssue(out_issues, ParityRuleId::FlagOnlyTile, ParitySeverity::Warning,
                    pos, ids.front(),
                    "Zone-only tile has no ground and no items under Canary.");
        }
      }
    }
  }

  if (const auto *tfs_zones = map.getTfsZoneStore();
      tfs_zones && !tfs_zones->empty() &&
      (!profile.hasZones() || !rules.allow_tfs_zone_flag_0x0040 ||
       profile.zone_system_id != Domain::ZoneSystems::kTfs)) {
    emitIssue(out_issues, ParityRuleId::InvalidZoneConfiguration,
              ParitySeverity::Warning, std::nullopt, 0u,
              std::format("Map contains {} TFS zone tile(s) (0x0040) without an active TFS zone system.",
                          tfs_zones->spatialIndex().tileCount()));
  }
}

} // namespace

uint64_t MapParityValidator::computeFormatRulesHash(
    const Domain::MapFormatProfile &profile,
    const Domain::EffectiveFormatRules &rules,
    bool catalog_available) noexcept {
  uint64_t h = kFnvOffsetBasis;
  const uint64_t flags =
      (profile.compress_gzip ? 1ULL << 0 : 0ULL) |
      (profile.use_attribute_map ? 1ULL << 1 : 0ULL) |
      (rules.encode_desc_in_attribute_map ? 1ULL << 2 : 0ULL) |
      (rules.encode_tier_in_attribute_map ? 1ULL << 3 : 0ULL) |
      (rules.podium_supports_look_type_ex ? 1ULL << 4 : 0ULL) |
      (rules.warns_on_non_utf8_0xfd ? 1ULL << 5 : 0ULL) |
      (rules.warns_on_deprecated_items ? 1ULL << 6 : 0ULL) |
      (rules.warns_on_deequip_transforms ? 1ULL << 7 : 0ULL) |
      (rules.hides_zero_client_id_items ? 1ULL << 8 : 0ULL) |
      (rules.allow_canary_tile_zone_19 ? 1ULL << 9 : 0ULL) |
      (rules.allow_tfs_zone_flag_0x0040 ? 1ULL << 10 : 0ULL) |
      (catalog_available ? 1ULL << 11 : 0ULL);

  hashMixU64(h, flags);
  hashMixU64(h, static_cast<uint64_t>(profile.server_family));
  hashMixU64(h, static_cast<uint64_t>(profile.otbm_version));
  hashMixU64(h, static_cast<uint64_t>(profile.spawn_mode));
  hashMixString(h, profile.zone_system_id);
  hashMixU64(h, static_cast<uint64_t>(profile.fluid_mapping));
  hashMixU64(h, static_cast<uint64_t>(rules.allowed_item_attrs));
  hashMixU64(h, static_cast<uint64_t>(rules.podium_encoding));
  hashMixU64(h, rules.max_string_bytes);
  hashMixU64(h, rules.max_tile_visible_things);
  hashMixU64(h, static_cast<uint64_t>(static_cast<uint32_t>(rules.min_spawn_time_sec)));
  hashMixU64(h, static_cast<uint64_t>(rules.house_policy));
  for (const auto &rule : rules.custom_native_attrs) {
    hashMixU64(h, rule.wire_id);
    hashMixU64(h, static_cast<uint64_t>(rule.format));
    hashMixString(h, rule.generic_key);
  }
  return h;
}

void MapParityValidator::clearCache() noexcept {
  cached_map_instance_id_ = 0;
  cached_format_rules_hash_ = 0;
  cached_catalog_epoch_ = 0;
  cached_global_overlay_hash_ = 0;
  scan_generation_ = 0;
  overlay_rebuild_count_ = 0;
  chunk_cache_.clear();
  tile_worst_severity_.clear();
  for (auto &vec : global_floor_markers_) vec.clear();
  floor_marker_counts_.fill(0u);
  last_report_ = ParityScanReport{};
}

size_t MapParityValidator::getFloorMarkerCount(int16_t floor) const noexcept {
  return (floor >= Domain::ChunkedMap::FLOOR_MIN &&
          floor <= Domain::ChunkedMap::FLOOR_MAX)
             ? floor_marker_counts_[static_cast<size_t>(floor)]
             : 0u;
}

std::optional<ParitySeverity>
MapParityValidator::getTileWorstSeverity(const Domain::Position &pos) const noexcept {
  const auto it = tile_worst_severity_.find(pos);
  return it != tile_worst_severity_.end() ? std::optional(it->second) : std::nullopt;
}

std::span<const TileParityMarker> MapParityValidator::getChunkTileMarkers(
    int32_t cx, int32_t cy, int16_t floor) const noexcept {
  const auto it = chunk_cache_.find(ChunkKey{.cx = cx, .cy = cy, .floor = floor});
  return it != chunk_cache_.end() ? std::span<const TileParityMarker>(it->second.tile_markers)
                                  : std::span<const TileParityMarker>{};
}

std::span<const TileParityMarker>
MapParityValidator::getGlobalFloorMarkers(int16_t floor) const noexcept {
  return (floor >= Domain::ChunkedMap::FLOOR_MIN &&
          floor <= Domain::ChunkedMap::FLOOR_MAX)
             ? std::span<const TileParityMarker>(
                   global_floor_markers_[static_cast<size_t>(floor)])
             : std::span<const TileParityMarker>{};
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
    if (!tile) return;
    if (tile->isHouseTile()) chunk_houses.insert(tile->getHouseId());
    if (tile->hasSpawn()) {
      out.spawn_positions.push_back(Domain::Position{tile->getX(), tile->getY(), floor});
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

  if (Domain::hasFlag(rules.house_policy,
                      Domain::HouseTilePolicy::DisallowZeroTileHouses) &&
      !map.getHouses().empty()) {
    std::unordered_set<uint32_t> live_houses;
    for (const auto &[key, summary] : chunk_cache_) {
      (void)key;
      live_houses.insert(summary.live_house_ids.begin(),
                         summary.live_house_ids.end());
    }
    for (const auto &[house_id, house_ptr] : map.getHouses()) {
      if (!house_ptr || live_houses.contains(house_id)) continue;
      emitIssue(out_issues, ParityRuleId::ZeroTileHouse, ParitySeverity::Error,
                std::nullopt, house_id,
                std::format("House {} ('{}') has 0 tiles and aborts Houses::loadHousesXML().",
                            house_id, house_ptr->name),
                true);
    }
  }

  for (const auto &[key, summary] : chunk_cache_) {
    (void)key;
    for (const Domain::Position &spawn_pos : summary.spawn_positions) {
      const Domain::Tile *tile = map.getTile(spawn_pos);
      const Domain::Spawn *spawn = tile ? tile->getSpawn() : nullptr;
      if (spawn && !spawnHasAnyCreature(map, spawn_pos, *spawn)) {
        emitIssue(out_issues, ParityRuleId::EmptySpawnRegion, ParitySeverity::Info,
                  spawn_pos, 0u,
                  std::format("Spawn region at ({},{},{}) with radius {} contains 0 creatures.",
                              spawn_pos.x, spawn_pos.y, spawn_pos.z, spawn->radius));
      }
    }
  }

  appendZoneIssues(map, profile, rules, out_issues);
}

void MapParityValidator::rebuildOverlayIndices() {
  ++overlay_rebuild_count_;
  tile_worst_severity_.clear();
  for (auto &vec : global_floor_markers_) vec.clear();
  floor_marker_counts_.fill(0u);

  for (const auto &[key, summary] : chunk_cache_) {
    if (key.floor >= Domain::ChunkedMap::FLOOR_MIN &&
        key.floor <= Domain::ChunkedMap::FLOOR_MAX) {
      floor_marker_counts_[static_cast<size_t>(key.floor)] += summary.tile_markers.size();
    }
    for (const TileParityMarker &marker : summary.tile_markers) {
      const Domain::Position pos{marker.x, marker.y, marker.z};
      auto [it, inserted] = tile_worst_severity_.emplace(pos, marker.worst_severity);
      if (!inserted &&
          static_cast<uint8_t>(marker.worst_severity) > static_cast<uint8_t>(it->second)) {
        it->second = marker.worst_severity;
      }
    }
  }

  std::unordered_map<Domain::Position, size_t> global_marker_idx;
  for (const ParityIssue &issue : last_report_.issues) {
    if (!issue.position.has_value() || issue.severity == ParitySeverity::Info) continue;
    const Domain::Position &pos = *issue.position;
    if (pos.z < Domain::ChunkedMap::FLOOR_MIN || pos.z > Domain::ChunkedMap::FLOOR_MAX) {
      continue;
    }
    auto [it, inserted] = tile_worst_severity_.emplace(pos, issue.severity);
    const bool already_in_chunk =
        !inserted && static_cast<uint8_t>(it->second) >= static_cast<uint8_t>(issue.severity);
    if (!inserted && static_cast<uint8_t>(issue.severity) > static_cast<uint8_t>(it->second)) {
      it->second = issue.severity;
    }
    if (already_in_chunk) continue;
    auto &floor_vec = global_floor_markers_[static_cast<size_t>(pos.z)];
    const size_t prev_count = floor_vec.size();
    accumulateTileMarker(floor_vec, global_marker_idx, pos, issue.severity);
    if (floor_vec.size() > prev_count) floor_marker_counts_[static_cast<size_t>(pos.z)]++;
  }
}

const ParityScanReport &MapParityValidator::scan(
    const Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    uint64_t catalog_epoch, const Domain::ClientVersion *client) {
  const auto &ver = map.getVersion();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      map.getFormatProfile(), client, ver.items_major_version, ver.items_minor_version);
  return scanWithRules(map, rules, catalog, catalog_epoch);
}

const ParityScanReport &MapParityValidator::scanWithRules(
    const Domain::ChunkedMap &map, const Domain::EffectiveFormatRules &rules,
    const Domain::ItemDefinitionStore *catalog, uint64_t catalog_epoch) {
  const auto start_clock = std::chrono::steady_clock::now();

  const Domain::MapFormatProfile &profile = map.getFormatProfile();
  const bool catalog_available = catalog != nullptr && !catalog->getItemTypes().empty();
  const uint64_t rules_hash = computeFormatRulesHash(profile, rules, catalog_available);
  const uint64_t map_instance_id = map.getInstanceId();

  const bool first_scan_for_map =
      (cached_map_instance_id_ != map_instance_id) ||
      (cached_format_rules_hash_ != rules_hash) ||
      (cached_catalog_epoch_ != catalog_epoch);
  if (first_scan_for_map) {
    chunk_cache_.clear();
    cached_map_instance_id_ = map_instance_id;
    cached_format_rules_hash_ = rules_hash;
    cached_catalog_epoch_ = catalog_epoch;
  }

  const uint64_t gen = ++scan_generation_;
  ParityScanStats stats;

  map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
    if (!chunk || chunk->isEmpty()) return;
    stats.chunks_total++;
    const ChunkKey key{.cx = chunk->world_x >> 5, .cy = chunk->world_y >> 5, .floor = z};
    const uint32_t version = chunk->getContentVersion();
    auto [it, inserted] = chunk_cache_.try_emplace(key);
    ChunkParitySummary &entry = it->second;

    if (!inserted && entry.content_version == version &&
        entry.format_rules_hash == rules_hash && entry.catalog_epoch == catalog_epoch) {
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
  const uint64_t global_overlay_hash = computeGlobalOverlayHash(report.issues);

  for (const auto &[key, summary] : chunk_cache_) {
    (void)key;
    report.issues.insert(report.issues.end(), summary.issues.begin(), summary.issues.end());
  }

  uint32_t next_id = 1u;
  for (ParityIssue &issue : report.issues) {
    issue.id = next_id++;
    switch (issue.severity) {
    case ParitySeverity::Error:   report.error_count++; break;
    case ParitySeverity::Warning: report.warning_count++; break;
    case ParitySeverity::Info:    report.info_count++; break;
    }
    if (issue.can_auto_fix) report.fixable_count++;
  }

  stats.scan_time_ms = std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now() - start_clock)
                           .count();
  report.stats = stats;

  last_report_ = std::move(report);
  const bool need_overlay_rebuild =
      first_scan_for_map || stats.chunks_rescanned > 0u ||
      stats.chunks_purged > 0u || global_overlay_hash != cached_global_overlay_hash_;
  if (need_overlay_rebuild) {
    cached_global_overlay_hash_ = global_overlay_hash;
    rebuildOverlayIndices();
  }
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
    const Domain::EffectiveFormatRules &rules, std::span<const ParityIssue> issues,
    Domain::History::HistoryManager *history) const {
  return MapParityFixer::fixAllSafe(map, catalog, rules, issues, history);
}

ParityFixResult MapParityValidator::fixAllSafe(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    uint64_t catalog_epoch, const Domain::ClientVersion *client,
    Domain::History::HistoryManager *history) {
  if (cached_map_instance_id_ != map.getInstanceId()) {
    (void)scan(map, catalog, catalog_epoch, client);
  }
  const auto &ver = map.getVersion();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      map.getFormatProfile(), client, ver.items_major_version, ver.items_minor_version);
  return MapParityFixer::fixAllSafe(map, catalog, rules, last_report_.issues, history);
}

ParityFixResult MapParityValidator::remapFluidSubtypes(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    Domain::FluidMapping from_mapping, Domain::FluidMapping to_mapping,
    Domain::History::HistoryManager *history) {
  return MapParityFixer::remapFluidSubtypes(map, catalog, from_mapping, to_mapping, history);
}

// Wave 6 merge hook: remove after w6d merge
ParityFixResult MapParityValidator::remapFluidSubtypes(
    Domain::ChunkedMap &map, const ClientDataService *client_data,
    Domain::FluidMapping from_mapping, Domain::FluidMapping to_mapping,
    Domain::History::HistoryManager *history) {
  const auto *catalog = client_data ? &client_data->getItemDefinitionStore() : nullptr;
  return remapFluidSubtypes(map, catalog, from_mapping, to_mapping, history);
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

// Wave 6 merge hook: remove after w6d merge
FormatChangeAnalysis MapParityValidator::analyzeFormatChange(
    const Domain::ChunkedMap &map, const ClientDataService *client_data,
    const Domain::MapFormatProfile &current_profile,
    const Domain::MapFormatProfile &proposed_profile,
    const Domain::ClientVersion *client_version,
    const Domain::MapFormatProfile *workspace_intent,
    uint32_t proposed_items_major, uint32_t proposed_items_minor) {
  const auto *catalog = client_data ? &client_data->getItemDefinitionStore() : nullptr;
  return analyzeFormatChange(map, catalog, current_profile, proposed_profile,
                             client_version, workspace_intent,
                             proposed_items_major, proposed_items_minor);
}

} // namespace MapEditor::Services
