#include "Services/Map/SpawnValidatorService.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/CreatureType.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"

#include <algorithm>
#include <format>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::Services {
namespace {

bool isMissingPlaceholder(const Domain::CreatureType *type) noexcept {
  return !type || (type->outfit.lookType == 0 && type->outfit.lookItem == 0);
}

struct TileRemovalPlan {
  bool remove_spawn = false;
  bool remove_monster = false;
  bool remove_npc = false;
  std::vector<uint32_t> monster_alt_indices;
  std::vector<uint32_t> npc_alt_indices;
};

struct VisitedCreatureKey {
  Domain::Position pos;
  bool is_npc = false;
  bool operator==(const VisitedCreatureKey &) const noexcept = default;
};

struct VisitedCreatureKeyHash {
  size_t operator()(const VisitedCreatureKey &k) const noexcept {
    const size_t h = k.pos.hash();
    return h ^
           (static_cast<size_t>(k.is_npc ? 0x9E3779B97F4A7C15ULL : 0ULL) +
            (h << 6) + (h >> 2));
  }
};

[[nodiscard]] int32_t
resolveEffectiveSpawnRadius(const Domain::Spawn &spawn) noexcept {
  return std::max<int32_t>(Config::Spawn::MIN_RADIUS, spawn.maxFiniteRadius());
}

struct SpawnScanContext {
  const Domain::ChunkedMap &map;
  const ClientDataService *client_data = nullptr;
  const SpawnValidationSettings &settings;
  int32_t min_time = Config::Spawn::MIN_SPAWN_TIME;
  int32_t max_time = Config::Spawn::MAX_SPAWN_TIME;
  uint32_t next_id = 1;
  std::vector<SpawnIssue> issues;
  std::unordered_set<VisitedCreatureKey, VisitedCreatureKeyHash> visited_creatures;

  void pushIssue(std::string name, Domain::Position pos,
                 Domain::Position spawn_center, int32_t spawntime, bool is_npc,
                 SpawnIssueType type, std::string desc, bool is_alt = false,
                 uint32_t alt_idx = 0) {
    issues.push_back(SpawnIssue{
        .id = next_id++,
        .name = std::move(name),
        .pos = pos,
        .spawn_center = spawn_center,
        .spawntime = spawntime,
        .is_npc = is_npc,
        .is_alternative = is_alt,
        .alternative_index = alt_idx,
        .type = type,
        .description = std::move(desc),
    });
  }
};

void inspectCreatureDatabase(SpawnScanContext &ctx,
                             const Domain::Creature &creature,
                             const Domain::Position &check_pos,
                             const Domain::Position &spawn_pos) {
  if (!ctx.settings.check_unknown_creature || ctx.client_data == nullptr) {
    return;
  }

  const std::string &name = creature.name;
  const bool is_npc = creature.is_npc;
  const int32_t spawntime = creature.spawn_time;

  const Domain::CreatureType *type =
      ctx.client_data->getCreatureType(name, is_npc);
  if (isMissingPlaceholder(type)) {
    const Domain::CreatureType *any_kind =
        ctx.client_data->findCreatureTypeAnyKind(name);
    if (!isMissingPlaceholder(any_kind) && any_kind->is_npc != is_npc) {
      ctx.pushIssue(name, check_pos, spawn_pos, spawntime, is_npc,
                    SpawnIssueType::KindMismatch,
                    std::format("'{}' registered as {} but placed as {}.", name,
                                any_kind->is_npc ? "NPC" : "Monster",
                                is_npc ? "NPC" : "Monster"));
    } else {
      ctx.pushIssue(
          name, check_pos, spawn_pos, spawntime, is_npc,
          SpawnIssueType::UnknownCreature,
          std::format("Creature '{}' not found in loaded creature database.",
                      name));
    }
  }

  for (uint32_t alt_idx = 0;
       alt_idx < static_cast<uint32_t>(creature.alternatives.size());
       ++alt_idx) {
    const auto &alt = creature.alternatives[alt_idx];
    const Domain::CreatureType *alt_type =
        ctx.client_data->getCreatureType(alt.name, is_npc);
    if (isMissingPlaceholder(alt_type)) {
      const Domain::CreatureType *any_alt =
          ctx.client_data->findCreatureTypeAnyKind(alt.name);
      if (!isMissingPlaceholder(any_alt) && any_alt->is_npc != is_npc) {
        ctx.pushIssue(alt.name, check_pos, spawn_pos, spawntime, is_npc,
                      SpawnIssueType::KindMismatch,
                      std::format("Alternative #{} '{}' is registered as {}, not {}.",
                                  alt_idx + 1, alt.name,
                                  any_alt->is_npc ? "NPC" : "Monster",
                                  is_npc ? "NPC" : "Monster"),
                      true, alt_idx);
      } else {
        ctx.pushIssue(
            alt.name, check_pos, spawn_pos, spawntime, is_npc,
            SpawnIssueType::UnknownCreature,
            std::format("Alternative #{} creature '{}' not found in database.",
                        alt_idx + 1, alt.name),
            true, alt_idx);
      }
    }
  }
}

void inspectSingleCreature(SpawnScanContext &ctx, const Domain::Tile &tile,
                           const Domain::Creature &creature,
                           const Domain::Position &check_pos,
                           const Domain::Position &spawn_pos) {
  if (!ctx.visited_creatures.insert(VisitedCreatureKey{check_pos, creature.is_npc})
           .second) {
    return;
  }

  const bool has_ground = tile.hasGround();
  const bool is_blocking = tile.isBlocking();
  const bool is_pz = tile.hasFlag(Domain::TileFlag::ProtectionZone);
  const std::string &name = creature.name;
  const bool is_npc = creature.is_npc;
  const int32_t spawntime = creature.spawn_time;

  if (!has_ground) {
    if (ctx.settings.check_missing_or_empty_tiles) {
      ctx.pushIssue(name, check_pos, spawn_pos, spawntime, is_npc,
                    SpawnIssueType::EmptyTile,
                    "Tile has no ground; server voids or drops it on load.");
    }
  } else if (is_blocking) {
    if (ctx.settings.check_blocked_tiles) {
      ctx.pushIssue(name, check_pos, spawn_pos, spawntime, is_npc,
                    SpawnIssueType::BlockedTile,
                    "Tile is blocked by a wall or unpassable obstacle.");
    }
  } else if (!is_npc && is_pz) {
    if (ctx.settings.check_blocked_tiles) {
      ctx.pushIssue(
          name, check_pos, spawn_pos, spawntime, is_npc,
          SpawnIssueType::BlockedTile,
          "Monster placed in Protection Zone (monsters cannot spawn in PZ).");
    }
  }

  if (ctx.settings.check_invalid_spawntime) {
    if (spawntime < ctx.min_time || spawntime > ctx.max_time) {
      ctx.pushIssue(name, check_pos, spawn_pos, spawntime, is_npc,
                    SpawnIssueType::InvalidSpawntime,
                    std::format("Spawntime is {}s (valid range: [{}s, {}s]).",
                                spawntime, ctx.min_time, ctx.max_time));
    }
    for (uint32_t alt_idx = 0u; alt_idx < creature.alternatives.size();
         ++alt_idx) {
      const auto &alt = creature.alternatives[alt_idx];
      if (alt.spawn_time < ctx.min_time || alt.spawn_time > ctx.max_time) {
        ctx.pushIssue(
            alt.name, check_pos, spawn_pos, alt.spawn_time, is_npc,
            SpawnIssueType::InvalidSpawntime,
            std::format("Alternative '{}' spawntime is {}s (valid range: [{}s, {}s]).",
                        alt.name, alt.spawn_time, ctx.min_time, ctx.max_time),
            true, alt_idx);
      }
    }
  }

  if (ctx.settings.check_invalid_weight && !is_npc &&
      ctx.map.getFormatProfile().usesSplitSpawns()) {
    bool any_explicit = creature.weight.has_value();
    bool any_omitted = !creature.weight.has_value();
    uint64_t total_weight = creature.weight.value_or(0u);
    for (const auto &alt : creature.alternatives) {
      if (alt.weight.has_value()) {
        any_explicit = true;
        total_weight += *alt.weight;
      } else {
        any_omitted = true;
      }
    }
    if (any_explicit && !any_omitted && total_weight == 0u) {
      ctx.pushIssue(
          name, check_pos, spawn_pos, spawntime, false,
          SpawnIssueType::InvalidWeight,
          "Total explicit monster weight on tile is 0 (causes UINT32_MAX underflow on CrystalServer; set weight >= 1).");
    }
  }

  inspectCreatureDatabase(ctx, creature, check_pos, spawn_pos);
}

void inspectTileCreatures(SpawnScanContext &ctx, const Domain::Tile *tile,
                          const Domain::Position &check_pos,
                          const Domain::Position &spawn_pos,
                          const Domain::Spawn &spawn) {
  if (!tile || !tile->hasCreature()) {
    return;
  }
  const bool split_spawns = ctx.map.getFormatProfile().usesSplitSpawns();
  const int32_t dx = check_pos.x - spawn_pos.x;
  const int32_t dy = check_pos.y - spawn_pos.y;
  tile->forEachCreature([&](const Domain::Creature &cr) {
    const int32_t allowed_r = spawn.effectiveRadius(cr.is_npc, split_spawns);
    if (!Domain::Spawn::isValidRadius(allowed_r) ||
        !Domain::Spawn::isWithinRadius(allowed_r, dx, dy)) {
      return;
    }
    inspectSingleCreature(ctx, *tile, cr, check_pos, spawn_pos);
  });
}

void scanSpawnArea(SpawnScanContext &ctx, const Domain::Position &spawn_pos,
                   const Domain::Spawn &spawn) {
  const int32_t radius = resolveEffectiveSpawnRadius(spawn);
  const bool split_spawns = ctx.map.getFormatProfile().usesSplitSpawns();
  const bool spawn_has_monsters = spawn.hasMonsters();
  uint32_t walkable_non_pz_tiles = 0;
  uint32_t walkable_any_tiles = 0;
  uint32_t checked_tiles = 0;
  bool found_monster = false;
  bool found_npc = false;

  auto classifyTile = [&](const Domain::Tile *tile) noexcept {
    if (!tile || !tile->hasGround() || tile->isBlocking()) {
      return;
    }
    ++walkable_any_tiles;
    if (!tile->hasFlag(Domain::TileFlag::ProtectionZone)) {
      ++walkable_non_pz_tiles;
    }
  };
  auto trackKinds = [&](const Domain::Tile *tile,
                        const Domain::Position &check_pos) noexcept {
    if (!tile || !tile->hasCreature()) {
      return;
    }
    const int32_t dx = check_pos.x - spawn_pos.x;
    const int32_t dy = check_pos.y - spawn_pos.y;
    if (tile->hasMonster()) {
      const int32_t mr = spawn.effectiveRadius(false, split_spawns);
      if (Domain::Spawn::isValidRadius(mr) &&
          Domain::Spawn::isWithinRadius(mr, dx, dy)) {
        found_monster = true;
      }
    }
    if (tile->hasNpc()) {
      const int32_t nr = spawn.effectiveRadius(true, split_spawns);
      if (Domain::Spawn::isValidRadius(nr) &&
          Domain::Spawn::isWithinRadius(nr, dx, dy)) {
        found_npc = true;
      }
    }
  };

  const int32_t min_x = std::max<int32_t>(0, spawn_pos.x - radius);
  const int32_t min_y = std::max<int32_t>(0, spawn_pos.y - radius);
  const int32_t max_x =
      std::min<int32_t>(Config::Map::MAX_SIZE, spawn_pos.x + radius);
  const int32_t max_y =
      std::min<int32_t>(Config::Map::MAX_SIZE, spawn_pos.y + radius);
  const bool has_valid_bounds = (min_x <= max_x && min_y <= max_y);

  if (has_valid_bounds) {
    checked_tiles = 1u;
    std::vector<Domain::Chunk *> chunks;
    ctx.map.getVisibleChunks(min_x, min_y, max_x, max_y, spawn_pos.z, chunks);
    for (const Domain::Chunk *chunk : chunks) {
      if (!chunk || chunk->isEmpty()) {
        continue;
      }
      const int lx0 = std::max(0, min_x - chunk->world_x);
      const int ly0 = std::max(0, min_y - chunk->world_y);
      const int lx1 = std::min(Domain::Chunk::SIZE, max_x - chunk->world_x + 1);
      const int ly1 = std::min(Domain::Chunk::SIZE, max_y - chunk->world_y + 1);
      chunk->forEachTileInRegion(lx0, ly0, lx1, ly1, [&](const Domain::Tile *tile) {
        if (!tile) {
          return;
        }
        const Domain::Position check_pos = tile->getPosition();
        classifyTile(tile);
        trackKinds(tile, check_pos);
        inspectTileCreatures(ctx, tile, check_pos, spawn_pos, spawn);
      });
    }
  }

  const bool npc_only_effective =
      (!spawn_has_monsters) || (!split_spawns && found_npc && !found_monster);
  const uint32_t walkable_tiles =
      npc_only_effective ? walkable_any_tiles : walkable_non_pz_tiles;

  if (ctx.settings.check_unwalkable_zone && walkable_tiles == 0 &&
      checked_tiles > 0) {
    ctx.pushIssue("Spawn Area", spawn_pos, spawn_pos, 0,
                  npc_only_effective,
                  SpawnIssueType::UnwalkableZone,
                  std::format("Spawn radius {} contains 0 walkable tiles; creatures cannot spawn.",
                              radius));
  }
}

} // namespace

std::string_view SpawnIssue::typeLabel() const noexcept {
  switch (type) {
  case SpawnIssueType::InvalidSpawntime: return "Invalid Spawntime";
  case SpawnIssueType::UnknownCreature:  return "Unknown Creature";
  case SpawnIssueType::KindMismatch:     return "Kind Mismatch";
  case SpawnIssueType::BlockedTile:      return "Blocked / Wall";
  case SpawnIssueType::MissingTile:      return "Missing Tile";
  case SpawnIssueType::EmptyTile:        return "Empty Tile";
  case SpawnIssueType::UnwalkableZone:   return "Unwalkable Spawn";
  case SpawnIssueType::InvalidWeight:    return "Invalid Weight";
  }
  return "Issue";
}

std::string_view SpawnIssue::kindLabel() const noexcept {
  return is_npc ? "NPC" : "Monster";
}

SpawnValidationSettings SpawnValidatorService::defaultSettingsForRules(
    const Domain::EffectiveFormatRules &rules) noexcept {
  SpawnValidationSettings s;
  s.min_spawntime = std::max<int32_t>(Config::Spawn::MIN_SPAWN_TIME,
                                      rules.min_spawn_time_sec);
  return s;
}

SpawnValidationSettings SpawnValidatorService::defaultSettingsForMap(
    const Domain::ChunkedMap &map,
    const Domain::ClientVersion *client) noexcept {
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      map.getFormatProfile(), client, map.getVersion().items_major_version,
      map.getVersion().items_minor_version);
  return defaultSettingsForRules(rules);
}

std::vector<SpawnIssue>
SpawnValidatorService::scanMap(const Domain::ChunkedMap &map,
                               const ClientDataService *client_data,
                               const SpawnValidationSettings &settings) {
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      map.getFormatProfile(), nullptr, map.getVersion().items_major_version,
      map.getVersion().items_minor_version);
  return scanMap(map, client_data, rules, settings);
}

std::vector<SpawnIssue>
SpawnValidatorService::scanMap(const Domain::ChunkedMap &map,
                               const ClientDataService *client_data,
                               const Domain::EffectiveFormatRules &rules,
                               const SpawnValidationSettings &settings) {
  const int32_t effective_min =
      settings.use_format_rules_min_spawntime
          ? std::max(settings.min_spawntime, rules.min_spawn_time_sec)
          : settings.min_spawntime;
  SpawnScanContext ctx{
      .map = map,
      .client_data = client_data,
      .settings = settings,
      .min_time = std::min(effective_min, settings.max_spawntime),
      .max_time = std::max(effective_min, settings.max_spawntime),
  };

  std::map<Domain::Position, const Domain::Spawn *> spawn_map;
  map.forEachChunk([&](const Domain::Chunk *chunk, int16_t /*z*/) {
    if (!chunk || !chunk->hasSpawns()) return;
    for (const Domain::Tile *tile : chunk->getSpawnTiles()) {
      if (tile && tile->getSpawn()) {
        spawn_map[tile->getPosition()] = tile->getSpawn();
      }
    }
  });

  for (const auto &[spawn_pos, spawn] : spawn_map) {
    if (spawn) {
      scanSpawnArea(ctx, spawn_pos, *spawn);
    }
  }
  return ctx.issues;
}

bool SpawnValidatorService::removeIssue(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const SpawnIssue &issue, std::vector<Domain::Position> *out_affected) {
  return removeIssues(map, history, std::span<const SpawnIssue>(&issue, 1),
                      out_affected) > 0;
}

size_t SpawnValidatorService::removeIssues(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    std::span<const SpawnIssue> issues,
    std::vector<Domain::Position> *out_affected) {
  if (issues.empty()) return 0;

  std::unordered_map<Domain::Position, TileRemovalPlan> plans;
  for (const auto &issue : issues) {
    if (issue.type == SpawnIssueType::UnwalkableZone) {
      plans[issue.spawn_center].remove_spawn = true;
    } else if (!issue.is_alternative) {
      if (issue.is_npc) {
        plans[issue.pos].remove_npc = true;
      } else {
        plans[issue.pos].remove_monster = true;
      }
    } else {
      if (issue.is_npc) {
        plans[issue.pos].npc_alt_indices.push_back(issue.alternative_index);
      } else {
        plans[issue.pos].monster_alt_indices.push_back(issue.alternative_index);
      }
    }
  }

  std::vector<Domain::Position> candidate_positions;
  candidate_positions.reserve(plans.size());
  for (const auto &[pos, _] : plans) {
    if (map.getTile(pos) != nullptr) {
      candidate_positions.push_back(pos);
    }
  }
  if (candidate_positions.empty()) return 0;

  if (history) {
    history->beginOperation(
        issues.size() == 1 ? "Remove spawn issue" : "Remove spawn issues",
        Domain::History::ActionType::Delete, nullptr);
    for (const auto &pos : candidate_positions) {
      history->recordTileBefore(pos, map.getTile(pos));
    }
  }

  size_t removed_count = 0;
  for (const auto &pos : candidate_positions) {
    Domain::Tile *tile = map.getTile(pos);
    if (!tile) continue;
    auto &plan = plans[pos];
    bool tile_changed = false;

    if (plan.remove_spawn && tile->hasSpawn()) {
      tile->removeSpawn();
      tile_changed = true;
      ++removed_count;
    }
    auto removeSlotAlts = [&](Domain::Creature *creature,
                              std::vector<uint32_t> &indices) {
      if (!creature || indices.empty()) return;
      std::sort(indices.begin(), indices.end(), std::greater<uint32_t>{});
      indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
      auto &alts = creature->alternatives;
      for (uint32_t idx : indices) {
        if (idx < alts.size()) {
          alts.erase(alts.begin() + static_cast<ptrdiff_t>(idx));
          tile_changed = true;
          ++removed_count;
        }
      }
    };

    if (plan.remove_monster && tile->hasMonster()) {
      tile->removeMonster();
      tile_changed = true;
      ++removed_count;
    } else {
      removeSlotAlts(tile->getMonster(), plan.monster_alt_indices);
    }

    if (plan.remove_npc && tile->hasNpc()) {
      tile->removeNpc();
      tile_changed = true;
      ++removed_count;
    } else {
      removeSlotAlts(tile->getNpc(), plan.npc_alt_indices);
    }
    if (tile_changed) {
      tile->markDirty();
      if (out_affected) out_affected->push_back(pos);
    }
  }

  if (removed_count > 0) {
    map.markChanged();
    if (history) history->endOperation(&map, nullptr);
  } else if (history) {
    history->cancelOperation();
  }
  return removed_count;
}

bool SpawnValidatorService::fixSpawntimeIssue(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const SpawnIssue &issue, int32_t clamped_spawntime,
    std::vector<Domain::Position> *out_affected) {
  return fixAllSpawntimeIssues(map, history,
                               std::span<const SpawnIssue>(&issue, 1),
                               clamped_spawntime, clamped_spawntime,
                               out_affected) > 0;
}

size_t SpawnValidatorService::fixAllSpawntimeIssues(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    std::span<const SpawnIssue> issues, int32_t min_spawntime,
    int32_t max_spawntime, std::vector<Domain::Position> *out_affected) {
  const int32_t lo = std::clamp(std::min(min_spawntime, max_spawntime),
                                Config::Spawn::MIN_SPAWN_TIME,
                                Config::Spawn::MAX_SPAWN_TIME);
  const int32_t hi = std::clamp(std::max(min_spawntime, max_spawntime),
                                Config::Spawn::MIN_SPAWN_TIME,
                                Config::Spawn::MAX_SPAWN_TIME);

  struct SpawntimeFixPlan {
    bool fix_primary = false;
    std::vector<uint32_t> alt_indices;
  };
  std::unordered_map<VisitedCreatureKey, SpawntimeFixPlan,
                     VisitedCreatureKeyHash>
      plans;
  std::unordered_set<Domain::Position> target_positions;
  for (const auto &issue : issues) {
    if (issue.type != SpawnIssueType::InvalidSpawntime) {
      continue;
    }
    auto &plan = plans[VisitedCreatureKey{issue.pos, issue.is_npc}];
    if (issue.is_alternative) {
      plan.alt_indices.push_back(issue.alternative_index);
    } else {
      plan.fix_primary = true;
    }
    target_positions.insert(issue.pos);
  }
  if (plans.empty()) return 0;

  if (history) {
    history->beginOperation(plans.size() == 1
                                ? "Fix creature spawntime"
                                : "Fix invalid spawntimes",
                            Domain::History::ActionType::Properties, nullptr);
    for (const auto &pos : target_positions) {
      history->recordTileBefore(pos, map.getTile(pos));
    }
  }

  size_t fixed_count = 0;
  for (auto &[key, plan] : plans) {
    Domain::Tile *tile = map.getTile(key.pos);
    Domain::Creature *creature =
        tile ? tile->getCreatureByKind(key.is_npc) : nullptr;
    if (!creature) continue;
    bool tile_changed = false;
    if (plan.fix_primary) {
      const int32_t clamped = std::clamp(creature->spawn_time, lo, hi);
      if (clamped != creature->spawn_time) {
        creature->spawn_time = clamped;
        tile_changed = true;
        ++fixed_count;
      }
    }
    if (!plan.alt_indices.empty()) {
      std::sort(plan.alt_indices.begin(), plan.alt_indices.end());
      plan.alt_indices.erase(
          std::unique(plan.alt_indices.begin(), plan.alt_indices.end()),
          plan.alt_indices.end());
      for (uint32_t alt_idx : plan.alt_indices) {
        if (alt_idx >= creature->alternatives.size()) continue;
        auto &alt = creature->alternatives[alt_idx];
        const int32_t alt_clamped = std::clamp(alt.spawn_time, lo, hi);
        if (alt_clamped != alt.spawn_time) {
          alt.spawn_time = alt_clamped;
          tile_changed = true;
          ++fixed_count;
        }
      }
    }
    if (tile_changed) {
      tile->markDirty();
      if (out_affected) out_affected->push_back(key.pos);
    }
  }

  if (fixed_count > 0) {
    map.markChanged();
    if (history) history->endOperation(&map, nullptr);
  } else if (history) {
    history->cancelOperation();
  }
  return fixed_count;
}

size_t SpawnValidatorService::fixAllSpawntimeIssues(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    std::span<const SpawnIssue> issues,
    const Domain::EffectiveFormatRules &rules,
    std::vector<Domain::Position> *out_affected) {
  return fixAllSpawntimeIssues(
      map, history, issues,
      std::max<int32_t>(Config::Spawn::MIN_SPAWN_TIME, rules.min_spawn_time_sec),
      Config::Spawn::MAX_SPAWN_TIME, out_affected);
}

} // namespace MapEditor::Services
