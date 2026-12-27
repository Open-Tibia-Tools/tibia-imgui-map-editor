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
  bool remove_creature = false;
  std::vector<uint32_t> alt_indices;
};

[[nodiscard]] int32_t
resolveEffectiveSpawnRadius(const Domain::Spawn &spawn) noexcept {
  if (spawn.radius == -1 || spawn.npc_radius == -1) {
    return -1;
  }
  return std::max({1, spawn.radius, spawn.npc_radius});
}

struct SpawnScanContext {
  const Domain::ChunkedMap &map;
  const ClientDataService *client_data = nullptr;
  const SpawnValidationSettings &settings;
  int32_t min_time = Config::Spawn::MIN_SPAWN_TIME;
  int32_t max_time = Config::Spawn::MAX_SPAWN_TIME;
  uint32_t next_id = 1;
  std::vector<SpawnIssue> issues;
  std::unordered_set<Domain::Position> visited_creatures;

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
        ctx.client_data->getCreatureType(alt.name, false);
    if (isMissingPlaceholder(alt_type)) {
      const Domain::CreatureType *any_alt =
          ctx.client_data->findCreatureTypeAnyKind(alt.name);
      if (!isMissingPlaceholder(any_alt) && any_alt->is_npc) {
        ctx.pushIssue(alt.name, check_pos, spawn_pos, spawntime, false,
                      SpawnIssueType::KindMismatch,
                      std::format("Alternative #{} '{}' is an NPC, not a monster.",
                                  alt_idx + 1, alt.name),
                      true, alt_idx);
      } else {
        ctx.pushIssue(
            alt.name, check_pos, spawn_pos, spawntime, false,
            SpawnIssueType::UnknownCreature,
            std::format("Alternative #{} creature '{}' not found in database.",
                        alt_idx + 1, alt.name),
            true, alt_idx);
      }
    }
  }
}

void inspectTileCreature(SpawnScanContext &ctx, const Domain::Tile *tile,
                         const Domain::Position &check_pos,
                         const Domain::Position &spawn_pos) {
  if (!tile || !tile->hasCreature() ||
      !ctx.visited_creatures.insert(check_pos).second) {
    return;
  }
  const Domain::Creature *creature = tile->getCreature();
  if (!creature) {
    return;
  }

  const bool has_ground = tile->hasGround();
  const bool is_blocking = tile->isBlocking();
  const bool is_pz = tile->hasFlag(Domain::TileFlag::ProtectionZone);
  const std::string &name = creature->name;
  const bool is_npc = creature->is_npc;
  const int32_t spawntime = creature->spawn_time;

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

  if (ctx.settings.check_invalid_spawntime &&
      (spawntime < ctx.min_time || spawntime > ctx.max_time)) {
    ctx.pushIssue(name, check_pos, spawn_pos, spawntime, is_npc,
                  SpawnIssueType::InvalidSpawntime,
                  std::format("Spawntime is {}s (valid range: [{}s, {}s]).",
                              spawntime, ctx.min_time, ctx.max_time));
  }

  inspectCreatureDatabase(ctx, *creature, check_pos, spawn_pos);
}

void scanSpawnArea(SpawnScanContext &ctx, const Domain::Position &spawn_pos,
                   const Domain::Spawn &spawn) {
  const int32_t radius = resolveEffectiveSpawnRadius(spawn);
  const bool spawn_has_monsters = spawn.hasMonsters();
  uint32_t walkable_tiles = 0;
  uint32_t checked_tiles = 0;

  auto isTileWalkable = [spawn_has_monsters](const Domain::Tile *tile) noexcept {
    if (!tile || !tile->hasGround() || tile->isBlocking()) {
      return false;
    }
    return !spawn_has_monsters ||
           !tile->hasFlag(Domain::TileFlag::ProtectionZone);
  };

  if (radius == -1) {
    ctx.map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
      if (!chunk || z != spawn_pos.z) return;
      chunk->forEachTile([&](const Domain::Tile *tile) {
        if (!tile) return;
        ++checked_tiles;
        if (isTileWalkable(tile)) {
          ++walkable_tiles;
        }
        if (tile->hasCreature()) {
          inspectTileCreature(ctx, tile, tile->getPosition(), spawn_pos);
        }
      });
    });
  } else {
    for (int32_t dy = -radius; dy <= radius; ++dy) {
      for (int32_t dx = -radius; dx <= radius; ++dx) {
        const int32_t tx = spawn_pos.x + dx;
        const int32_t ty = spawn_pos.y + dy;
        if (tx < 0 || ty < 0) continue;
        const Domain::Position check_pos{tx, ty, spawn_pos.z};
        ++checked_tiles;
        const Domain::Tile *tile = ctx.map.getTile(check_pos);
        if (isTileWalkable(tile)) {
          ++walkable_tiles;
        }
        inspectTileCreature(ctx, tile, check_pos, spawn_pos);
      }
    }
  }

  if (ctx.settings.check_unwalkable_zone && walkable_tiles == 0 &&
      checked_tiles > 0) {
    ctx.pushIssue("Spawn Area", spawn_pos, spawn_pos, 0,
                  spawn.hasNpcs() && !spawn.hasMonsters(),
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
  const SpawnIssue single[1] = {issue};
  return removeIssues(map, history, single, out_affected) > 0;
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
      plans[issue.pos].remove_creature = true;
    } else {
      plans[issue.pos].alt_indices.push_back(issue.alternative_index);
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
    if (plan.remove_creature && tile->hasCreature()) {
      tile->removeCreature();
      tile_changed = true;
      ++removed_count;
    } else if (!plan.alt_indices.empty() && tile->hasCreature()) {
      if (Domain::Creature *creature = tile->getCreature()) {
        std::sort(plan.alt_indices.begin(), plan.alt_indices.end(),
                  std::greater<uint32_t>{});
        plan.alt_indices.erase(
            std::unique(plan.alt_indices.begin(), plan.alt_indices.end()),
            plan.alt_indices.end());
        auto &alts = creature->alternatives;
        for (uint32_t idx : plan.alt_indices) {
          if (idx < alts.size()) {
            alts.erase(alts.begin() + static_cast<ptrdiff_t>(idx));
            tile_changed = true;
            ++removed_count;
          }
        }
      }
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
  const SpawnIssue single[1] = {issue};
  return fixAllSpawntimeIssues(map, history, single, clamped_spawntime,
                               clamped_spawntime, out_affected) > 0;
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

  std::unordered_set<Domain::Position> target_positions;
  for (const auto &issue : issues) {
    if (issue.type == SpawnIssueType::InvalidSpawntime &&
        !issue.is_alternative) {
      target_positions.insert(issue.pos);
    }
  }
  if (target_positions.empty()) return 0;

  if (history) {
    history->beginOperation(target_positions.size() == 1
                                ? "Fix creature spawntime"
                                : "Fix invalid spawntimes",
                            Domain::History::ActionType::Properties, nullptr);
    for (const auto &pos : target_positions) {
      history->recordTileBefore(pos, map.getTile(pos));
    }
  }

  size_t fixed_count = 0;
  for (const auto &pos : target_positions) {
    Domain::Tile *tile = map.getTile(pos);
    Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
    if (!creature) continue;
    const int32_t clamped = std::clamp(creature->spawn_time, lo, hi);
    if (clamped != creature->spawn_time) {
      creature->spawn_time = clamped;
      tile->markDirty();
      ++fixed_count;
      if (out_affected) out_affected->push_back(pos);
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
