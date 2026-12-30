#include "Services/Map/MapParityValidator.h"

#include "Domain/Chunk.h"
#include "Domain/House.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/Map/MapCleanupService.h"
#include "Services/Map/MapParityFixer.h"
#include "Services/Map/MapParityRules.h"
#include "Services/Map/MixedSpawnExtractor.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <string_view>
#include <unordered_set>

namespace MapEditor::Services {
namespace {

[[nodiscard]] bool spawnHasAnyCreature(const Domain::ChunkedMap &map,
                                       const Domain::Position &spawn_pos,
                                       const Domain::Spawn &spawn) {
  const bool split = map.getFormatProfile().usesSplitSpawns();
  auto tileMatchesSpawn = [&](const Domain::Tile *t) noexcept {
    if (!t || !t->hasCreature()) return false;
    const int32_t dx = t->getX() - spawn_pos.x;
    const int32_t dy = t->getY() - spawn_pos.y;
    if (t->hasMonster()) {
      const int32_t mr = spawn.effectiveRadius(false, split);
      if (Domain::Spawn::isValidRadius(mr) &&
          Domain::Spawn::isWithinRadius(mr, dx, dy)) {
        return true;
      }
    }
    if (t->hasNpc()) {
      const int32_t nr = spawn.effectiveRadius(true, split);
      if (Domain::Spawn::isValidRadius(nr) &&
          Domain::Spawn::isWithinRadius(nr, dx, dy)) {
        return true;
      }
    }
    return false;
  };

  const int32_t radius = spawn.maxFiniteRadius();
  if (radius < Config::Spawn::MIN_RADIUS) {
    return tileMatchesSpawn(map.getTile(spawn_pos));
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
      if (!found && tileMatchesSpawn(t)) found = true;
    });
    if (found) return true;
  }
  return false;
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
  } else if (rules.server_family == Domain::ServerFamily::Tfs) {
    if (rules.expected_client_otb_major > 0u &&
        ver.items_major_version > rules.expected_client_otb_major) {
      emitIssue(
          out_issues, ParityRuleId::InvalidHeaderItemsVersion,
          ParitySeverity::Warning, std::nullopt, 0u,
          std::format(
              "Header items version {}.{} exceeds active client OTB major {} "
              "(strict TFS servers such as 8.00 reject major > {}).",
              ver.items_major_version, ver.items_minor_version,
              rules.expected_client_otb_major, rules.expected_client_otb_major),
          true);
    } else if (rules.expected_client_version == 800u &&
               ver.items_minor_version < 7u) {
      emitIssue(
          out_issues, ParityRuleId::InvalidHeaderItemsVersion,
          ParitySeverity::Warning, std::nullopt, 0u,
          std::format(
              "Header items minor {} is below 7 for 8.00 client "
              "(strict TFS 8.00 servers require items >= 2.7).",
              ver.items_minor_version),
          true);
    }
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
  uint64_t h = Utils::kFnv64OffsetBasis;
  const uint64_t flags =
      (profile.compress_gzip ? 1ULL << 0 : 0ULL) |
      (rules.warns_on_non_utf8_0xfd ? 1ULL << 1 : 0ULL) |
      (rules.warns_on_deprecated_items ? 1ULL << 2 : 0ULL) |
      (rules.warns_on_deequip_transforms ? 1ULL << 3 : 0ULL) |
      (rules.hides_zero_client_id_items ? 1ULL << 4 : 0ULL) |
      (rules.allow_canary_tile_zone_19 ? 1ULL << 5 : 0ULL) |
      (rules.allow_tfs_zone_flag_0x0040 ? 1ULL << 6 : 0ULL) |
      (catalog_available ? 1ULL << 7 : 0ULL);

  h = Utils::fnv1a64Mix(h, flags);
  h = Utils::fnv1a64Mix(h, static_cast<uint64_t>(profile.server_family));
  h = Utils::fnv1a64Mix(h, static_cast<uint64_t>(profile.otbm_version));
  h = Utils::fnv1a64Mix(h, static_cast<uint64_t>(profile.spawn_mode));
  Utils::fnv1a64MixString(h, profile.zone_system_id);
  h = Utils::fnv1a64Mix(h, static_cast<uint64_t>(profile.fluid_mapping));
  h = Utils::fnv1a64Mix(h, static_cast<uint64_t>(rules.allowed_item_attrs));
  h = Utils::fnv1a64Mix(h, static_cast<uint64_t>(rules.podium_encoding));
  h = Utils::fnv1a64Mix(h, rules.max_string_bytes);
  h = Utils::fnv1a64Mix(h, rules.max_tile_visible_things);
  h = Utils::fnv1a64Mix(
      h, static_cast<uint64_t>(static_cast<uint32_t>(rules.min_spawn_time_sec)));
  h = Utils::fnv1a64Mix(h, static_cast<uint64_t>(rules.house_policy));
  h = Utils::fnv1a64Mix(h, rules.expected_client_otb_major);
  h = Utils::fnv1a64Mix(h, rules.expected_client_otb_minor);
  h = Utils::fnv1a64Mix(h, rules.expected_client_version);
  for (const auto &rule : rules.custom_native_attrs) {
    h = Utils::fnv1a64Mix(h, rule.wire_id);
    h = Utils::fnv1a64Mix(h, static_cast<uint64_t>(rule.format));
  }
  return h;
}

void MapParityValidator::clearCache() noexcept {
  cancelScan();
  cached_map_instance_id_ = 0;
  cached_format_rules_hash_ = 0;
  cached_catalog_epoch_ = 0;
  scan_generation_ = 0;
  chunk_cache_.clear();
  last_report_ = ParityScanReport{};
  last_report_.revision = next_report_revision_++;
}

void MapParityValidator::cancelScan() noexcept { active_scan_ = {}; }

ParityScanProgress MapParityValidator::getScanProgress() const noexcept {
  return ParityScanProgress{
      .chunks_scanned = active_scan_.cursor,
      .chunks_total = active_scan_.chunks.size(),
      .issues_found = active_scan_.issues_found_so_far,
      .active = active_scan_.active,
  };
}

void MapParityValidator::scanChunk(const Domain::Chunk &chunk, int16_t floor,
                                   const Domain::MapFormatProfile &profile,
                                   const Domain::EffectiveFormatRules &rules,
                                   const Domain::ItemDefinitionStore *catalog,
                                   bool catalog_available,
                                   ChunkParitySummary &out) {
  out.issues.clear();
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
      if (!spawn) {
        continue;
      }
      if (!spawnHasAnyCreature(map, spawn_pos, *spawn)) {
        const int32_t display_radius = spawn->effectiveRadius(
            spawn->isNpcOnly(), profile.usesSplitSpawns());
        emitIssue(out_issues, ParityRuleId::EmptySpawnRegion, ParitySeverity::Info,
                  spawn_pos, 0u,
                  std::format("Spawn region at ({},{},{}) with radius {} contains 0 creatures.",
                              spawn_pos.x, spawn_pos.y, spawn_pos.z,
                              display_radius));
      }
      if (profile.usesSplitSpawns() &&
          MixedSpawnExtractor::hasMixedOrOrphanNpcInSpawn(map, spawn_pos,
                                                          *spawn)) {
        emitIssue(
            out_issues, ParityRuleId::MixedMonsterNpcSpawn,
            ParitySeverity::Warning, spawn_pos, 0u,
            std::format(
                "Monster spawn at ({},{},{}) shares center or covers NPC(s) "
                "without a dedicated NPC spawn; extract NPC(s) into separate NPC spawn(s).",
                spawn_pos.x, spawn_pos.y, spawn_pos.z),
            true);
      }
    }
  }

  appendZoneIssues(map, profile, rules, out_issues);
}

size_t MapParityValidator::scanOrReuseChunk(
    const Domain::Chunk &chunk, int16_t z,
    const Domain::MapFormatProfile &profile,
    const Domain::EffectiveFormatRules &rules,
    const Domain::ItemDefinitionStore *catalog, bool catalog_available,
    uint64_t rules_hash, uint64_t catalog_epoch, uint64_t gen,
    ParityScanStats &stats) {
  stats.chunks_total++;
  const uint64_t key = Domain::packChunkKey(
      Domain::floorDivChunk(chunk.world_x),
      Domain::floorDivChunk(chunk.world_y), z);
  const uint32_t version = chunk.getContentVersion();
  auto [it, inserted] = chunk_cache_.try_emplace(key);
  ChunkParitySummary &entry = it->second;

  if (!inserted && entry.content_version == version &&
      entry.format_rules_hash == rules_hash &&
      entry.catalog_epoch == catalog_epoch) {
    entry.last_seen_scan_gen = gen;
    stats.chunks_reused++;
    return entry.issues.size();
  }

  scanChunk(chunk, z, profile, rules, catalog, catalog_available, entry);
  entry.content_version = version;
  entry.format_rules_hash = rules_hash;
  entry.catalog_epoch = catalog_epoch;
  entry.last_seen_scan_gen = gen;
  stats.chunks_rescanned++;
  return entry.issues.size();
}

void MapParityValidator::finalizeScanReport(
    const Domain::ChunkedMap &map, const Domain::MapFormatProfile &profile,
    const Domain::EffectiveFormatRules &rules, uint64_t gen,
    ParityScanStats stats, std::chrono::steady_clock::time_point start_clock) {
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
    if (issue.can_auto_fix) report.fixable_count++;
  }

  stats.scan_time_ms = std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now() - start_clock)
                           .count();
  report.stats = stats;
  report.revision = next_report_revision_++;

  last_report_ = std::move(report);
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
  cancelScan();
  const auto start_clock = std::chrono::steady_clock::now();

  const Domain::MapFormatProfile &profile = map.getFormatProfile();
  const bool catalog_available =
      catalog != nullptr && !catalog->getItemTypes().empty();
  const uint64_t rules_hash =
      computeFormatRulesHash(profile, rules, catalog_available);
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
    (void)scanOrReuseChunk(*chunk, z, profile, rules, catalog,
                           catalog_available, rules_hash, catalog_epoch, gen,
                           stats);
  });

  finalizeScanReport(map, profile, rules, gen, stats, start_clock);
  return last_report_;
}

void MapParityValidator::startScan(const Domain::ChunkedMap &map,
                                   const Domain::ItemDefinitionStore *catalog,
                                   uint64_t catalog_epoch,
                                   const Domain::ClientVersion *client) {
  const auto &ver = map.getVersion();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      map.getFormatProfile(), client, ver.items_major_version,
      ver.items_minor_version);
  startScanWithRules(map, rules, catalog, catalog_epoch);
}

void MapParityValidator::startScanWithRules(
    const Domain::ChunkedMap &map, const Domain::EffectiveFormatRules &rules,
    const Domain::ItemDefinitionStore *catalog, uint64_t catalog_epoch) {
  cancelScan();

  const Domain::MapFormatProfile &profile = map.getFormatProfile();
  const bool catalog_available =
      catalog != nullptr && !catalog->getItemTypes().empty();
  const uint64_t rules_hash =
      computeFormatRulesHash(profile, rules, catalog_available);
  const uint64_t map_instance_id = map.getInstanceId();

  const bool cache_invalid =
      (cached_map_instance_id_ != map_instance_id) ||
      (cached_format_rules_hash_ != rules_hash) ||
      (cached_catalog_epoch_ != catalog_epoch);
  if (cache_invalid) {
    chunk_cache_.clear();
    cached_map_instance_id_ = map_instance_id;
    cached_format_rules_hash_ = rules_hash;
    cached_catalog_epoch_ = catalog_epoch;
  }

  active_scan_.active = true;
  active_scan_.map = &map;
  active_scan_.catalog = catalog;
  active_scan_.catalog_available = catalog_available;
  active_scan_.profile = profile;
  active_scan_.rules = rules;
  active_scan_.rules_hash = rules_hash;
  active_scan_.catalog_epoch = catalog_epoch;
  active_scan_.scan_gen = ++scan_generation_;
  active_scan_.start_clock = std::chrono::steady_clock::now();
  active_scan_.cursor = 0u;
  active_scan_.stats = {};
  active_scan_.issues_found_so_far = 0u;
  active_scan_.chunks.clear();

  map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
    if (!chunk || chunk->isEmpty()) return;
    active_scan_.chunks.push_back(Domain::ChunkCoord{
        Domain::floorDivChunk(chunk->world_x),
        Domain::floorDivChunk(chunk->world_y),
        z,
    });
  });
}

bool MapParityValidator::step(std::chrono::steady_clock::duration budget) {
  if (!active_scan_.active) {
    return true;
  }
  if (!active_scan_.map) {
    cancelScan();
    return true;
  }

  using Clock = std::chrono::steady_clock;
  const auto deadline = Clock::now() + budget;

  while (active_scan_.cursor < active_scan_.chunks.size()) {
    const Domain::ChunkCoord coord = active_scan_.chunks[active_scan_.cursor++];
    if (const Domain::Chunk *chunk =
            active_scan_.map->getChunk(coord.x, coord.y, coord.z);
        chunk && !chunk->isEmpty()) {
      active_scan_.issues_found_so_far += scanOrReuseChunk(
          *chunk, coord.z, active_scan_.profile, active_scan_.rules,
          active_scan_.catalog, active_scan_.catalog_available,
          active_scan_.rules_hash, active_scan_.catalog_epoch,
          active_scan_.scan_gen, active_scan_.stats);
    }
    if (budget <= Clock::duration::zero() || Clock::now() >= deadline) {
      break;
    }
  }

  if (active_scan_.cursor < active_scan_.chunks.size()) {
    return false;
  }

  finalizeScanReport(*active_scan_.map, active_scan_.profile,
                     active_scan_.rules, active_scan_.scan_gen,
                     active_scan_.stats, active_scan_.start_clock);
  active_scan_ = {};
  return true;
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

ParityFixResult MapParityValidator::remapFluidSubtypes(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    Domain::FluidMapping from_mapping, Domain::FluidMapping to_mapping,
    Domain::History::HistoryManager *history) {
  return MapParityFixer::remapFluidSubtypes(map, catalog, from_mapping, to_mapping, history);
}

} // namespace MapEditor::Services
