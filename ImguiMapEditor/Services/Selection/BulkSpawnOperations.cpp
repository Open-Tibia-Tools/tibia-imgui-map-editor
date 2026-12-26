#include "Services/Selection/BulkSpawnOperations.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryEntry.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Selection/SelectionBucket.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Selection/SelectionService.h"
#include <algorithm>
#include <vector>

namespace MapEditor::Services::Selection::BulkSpawnOperations {

namespace {

using TileSelectionState =
    Domain::Selection::SelectionBucket::TileSelectionState;

[[nodiscard]] constexpr bool positionLess(const Domain::Position &a,
                                          const Domain::Position &b) noexcept {
  if (a.z != b.z) {
    return a.z < b.z;
  }
  if (a.y != b.y) {
    return a.y < b.y;
  }
  return a.x < b.x;
}

void accumulateSummaryValue(size_t &count, std::optional<int32_t> &common,
                            int32_t &initial, int32_t value,
                            bool internally_mixed = false) noexcept {
  if (count == 0u) {
    initial = value;
    common = internally_mixed ? std::nullopt : std::optional<int32_t>(value);
  } else if (internally_mixed || (common.has_value() && *common != value)) {
    common.reset();
  }
  ++count;
}

struct SpawnRadiusUpdate {
  Domain::Position pos;
  int32_t next_radius = 0;
  int32_t next_npc_radius = 0;
};

[[nodiscard]] std::optional<SpawnRadiusUpdate>
computeSpawnRadiusUpdate(const Domain::Position &pos,
                         const Domain::Spawn &spawn, int32_t clamped_size,
                         bool uses_split_spawns,
                         BulkSpawnSizeTarget target) noexcept {
  if (!uses_split_spawns) {
    if (spawn.radius == clamped_size && spawn.npc_radius <= clamped_size) {
      return std::nullopt;
    }
    return SpawnRadiusUpdate{
        .pos = pos,
        .next_radius = clamped_size,
        .next_npc_radius = 0,
    };
  }

  int32_t next_radius = spawn.radius;
  int32_t next_npc_radius = spawn.npc_radius;

  switch (target) {
  case BulkSpawnSizeTarget::Both:
    if ((!spawn.hasMonsters() || spawn.effectiveRadius(false) == clamped_size) &&
        (!spawn.hasNpcs() || spawn.effectiveRadius(true) == clamped_size) &&
        spawn.radius == clamped_size &&
        (spawn.hasNpcs() || spawn.npc_radius == 0)) {
      return std::nullopt;
    }
    next_radius = clamped_size;
    next_npc_radius =
        (spawn.npc_radius > 0 || spawn.hasNpcs()) ? clamped_size : 0;
    break;
  case BulkSpawnSizeTarget::MonsterOnly:
    if (!spawn.hasMonsters() || spawn.effectiveRadius(false) == clamped_size) {
      return std::nullopt;
    }
    if (spawn.hasNpcs() && next_npc_radius == 0) {
      next_npc_radius = spawn.effectiveRadius(true);
    }
    next_radius = clamped_size;
    break;
  case BulkSpawnSizeTarget::NpcOnly:
    if (!spawn.hasNpcs() ||
        (spawn.effectiveRadius(true) == clamped_size &&
         (spawn.hasMonsters() || spawn.radius == clamped_size))) {
      return std::nullopt;
    }
    if (spawn.hasMonsters() && next_radius == 0) {
      next_radius = spawn.effectiveRadius(false);
    }
    next_npc_radius = clamped_size;
    if (!spawn.hasMonsters()) {
      next_radius = clamped_size;
    }
    break;
  }

  if (next_radius == spawn.radius && next_npc_radius == spawn.npc_radius) {
    return std::nullopt;
  }
  return SpawnRadiusUpdate{
      .pos = pos,
      .next_radius = next_radius,
      .next_npc_radius = next_npc_radius,
  };
}

[[nodiscard]] bool creatureNeedsTimerUpdate(const Domain::Creature &creature,
                                            int32_t clamped_timer,
                                            bool include_alternatives) noexcept {
  if (creature.spawn_time != clamped_timer) {
    return true;
  }
  if (!include_alternatives) {
    return false;
  }
  return std::ranges::any_of(
      creature.alternatives, [clamped_timer](const auto &alt) noexcept {
        return alt.spawn_time != clamped_timer;
      });
}

} // namespace

int32_t clampSpawnSize(int32_t value, int32_t max_radius) noexcept {
  const int32_t effective_max = std::max(kMinSpawnSize, max_radius);
  return std::clamp(value, kMinSpawnSize, effective_max);
}

int32_t clampSpawnTimer(int32_t value) noexcept {
  return std::clamp(value, kMinSpawnTimerSeconds, kMaxSpawnTimerSeconds);
}

bool hasSelectedSpawn(const Domain::ChunkedMap &map,
                      const SelectionService &selection) noexcept {
  if (!selection.hasSelectedSpawns()) {
    return false;
  }
  bool found = false;
  selection.forEachSelectedTileState(
      [&](const Domain::Position &pos, const TileSelectionState &state) {
        if (found || !state.spawn) {
          return;
        }
        if (const Domain::Tile *tile = map.getTile(pos);
            tile && tile->hasSpawn()) {
          found = true;
        }
      });
  return found;
}

bool hasSelectedMonster(const Domain::ChunkedMap &map,
                        const SelectionService &selection) noexcept {
  if (!selection.hasSelectedCreatures()) {
    return false;
  }
  bool found = false;
  selection.forEachSelectedTileState(
      [&](const Domain::Position &pos, const TileSelectionState &state) {
        if (found || !state.creature) {
          return;
        }
        if (const Domain::Tile *tile = map.getTile(pos);
            tile && tile->hasCreature()) {
          if (const Domain::Creature *creature = tile->getCreature();
              creature && !creature->is_npc) {
            found = true;
          }
        }
      });
  return found;
}

BulkSpawnSelectionSummary
summarizeSelectedSpawnsAndCreatures(const Domain::ChunkedMap &map,
                                    const SelectionService &selection) {
  BulkSpawnSelectionSummary summary{};
  if (!selection.hasSelectedSpawns() && !selection.hasSelectedCreatures()) {
    return summary;
  }

  std::vector<Domain::Position> spawn_positions;
  std::vector<Domain::Position> creature_positions;
  selection.forEachSelectedTileState(
      [&](const Domain::Position &pos, const TileSelectionState &state) {
        if (state.spawn) {
          spawn_positions.push_back(pos);
        }
        if (state.creature) {
          creature_positions.push_back(pos);
        }
      });

  std::ranges::sort(spawn_positions, positionLess);
  std::ranges::sort(creature_positions, positionLess);

  const bool uses_split_spawns = map.getFormatProfile().usesSplitSpawns();

  for (const Domain::Position &pos : spawn_positions) {
    const Domain::Tile *tile = map.getTile(pos);
    const Domain::Spawn *spawn = tile ? tile->getSpawn() : nullptr;
    if (!spawn) {
      continue;
    }

    const bool has_split_diff = uses_split_spawns && spawn->hasMonsters() &&
                                spawn->hasNpcs() && spawn->npc_radius > 0 &&
                                spawn->npc_radius != spawn->radius;
    if (has_split_diff) {
      summary.has_split_npc_radii = true;
    }

    const int32_t both_value =
        uses_split_spawns
            ? (spawn->hasMonsters() ? spawn->effectiveRadius(false)
                                    : spawn->effectiveRadius(true))
            : std::max(spawn->radius, spawn->npc_radius);
    accumulateSummaryValue(summary.spawn_count, summary.common_spawn_size,
                           summary.initial_spawn_size, both_value,
                           has_split_diff);

    if (spawn->hasMonsters()) {
      accumulateSummaryValue(summary.monster_spawn_count,
                             summary.common_monster_spawn_size,
                             summary.initial_monster_spawn_size,
                             spawn->effectiveRadius(false));
    }
    if (spawn->hasNpcs()) {
      accumulateSummaryValue(summary.npc_spawn_count,
                             summary.common_npc_spawn_size,
                             summary.initial_npc_spawn_size,
                             spawn->effectiveRadius(true));
    }
  }

  for (const Domain::Position &pos : creature_positions) {
    const Domain::Tile *tile = map.getTile(pos);
    const Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
    if (!creature || creature->is_npc) {
      continue;
    }

    accumulateSummaryValue(summary.monster_count,
                           summary.common_monster_spawntime,
                           summary.initial_monster_spawntime,
                           creature->spawn_time);
    summary.alternative_monster_count += creature->alternatives.size();
  }

  return summary;
}

BulkSpawnEditResult applyBulkSpawnSize(
    Domain::ChunkedMap &map, const SelectionService &selection,
    Domain::History::HistoryManager *history, int32_t new_size,
    int32_t max_radius, BulkSpawnSizeTarget target,
    Domain::Selection::ISelectionSnapshotProvider *selection_snapshot) {
  const int32_t clamped_size = clampSpawnSize(new_size, max_radius);
  BulkSpawnEditResult result{.updated_count = 0,
                             .applied_value = clamped_size,
                             .mutated_positions = {}};
  if (!selection.hasSelectedSpawns()) {
    return result;
  }

  std::vector<Domain::Position> positions;
  selection.forEachSelectedTileState(
      [&](const Domain::Position &pos, const TileSelectionState &state) {
        if (state.spawn) {
          positions.push_back(pos);
        }
      });
  std::ranges::sort(positions, positionLess);

  const bool uses_split_spawns = map.getFormatProfile().usesSplitSpawns();
  std::vector<SpawnRadiusUpdate> updates;
  updates.reserve(positions.size());
  for (const Domain::Position &pos : positions) {
    const Domain::Tile *tile = map.getTile(pos);
    const Domain::Spawn *spawn = tile ? tile->getSpawn() : nullptr;
    if (!spawn) {
      continue;
    }
    if (auto upd = computeSpawnRadiusUpdate(pos, *spawn, clamped_size,
                                            uses_split_spawns, target)) {
      updates.push_back(*upd);
    }
  }

  if (updates.empty()) {
    return result;
  }

  if (history) {
    history->beginOperation("Change spawn size",
                            Domain::History::ActionType::Properties,
                            selection_snapshot);
    history->reserveTiles(updates.size());
  }

  result.mutated_positions.reserve(updates.size());
  for (const SpawnRadiusUpdate &upd : updates) {
    Domain::Tile *tile = map.getTile(upd.pos);
    Domain::Spawn *spawn = tile ? tile->getSpawn() : nullptr;
    if (!tile || !spawn) {
      continue;
    }
    if (history) {
      history->recordTileBefore(upd.pos, tile);
    }
    spawn->radius = upd.next_radius;
    spawn->npc_radius = upd.next_npc_radius;
    if (auto *chunk = tile->getParentChunk()) {
      chunk->invalidateSpawns();
    }
    tile->markDirty();
    result.mutated_positions.push_back(upd.pos);
  }

  result.updated_count = result.mutated_positions.size();
  if (result.updated_count > 0u) {
    map.markChanged();
    if (history) {
      history->endOperation(&map, selection_snapshot);
    }
  } else if (history) {
    history->cancelOperation();
  }

  return result;
}

BulkSpawnEditResult applyBulkMonsterSpawnTimer(
    Domain::ChunkedMap &map, const SelectionService &selection,
    Domain::History::HistoryManager *history, int32_t new_timer,
    bool include_alternatives,
    Domain::Selection::ISelectionSnapshotProvider *selection_snapshot) {
  const int32_t clamped_timer = clampSpawnTimer(new_timer);
  BulkSpawnEditResult result{.updated_count = 0,
                             .applied_value = clamped_timer,
                             .mutated_positions = {}};
  if (!selection.hasSelectedCreatures()) {
    return result;
  }

  std::vector<Domain::Position> positions;
  selection.forEachSelectedTileState(
      [&](const Domain::Position &pos, const TileSelectionState &state) {
        if (state.creature) {
          positions.push_back(pos);
        }
      });
  std::ranges::sort(positions, positionLess);

  std::vector<Domain::Position> targets;
  targets.reserve(positions.size());
  for (const Domain::Position &pos : positions) {
    const Domain::Tile *tile = map.getTile(pos);
    const Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
    if (!creature || creature->is_npc) {
      continue;
    }
    if (creatureNeedsTimerUpdate(*creature, clamped_timer,
                                 include_alternatives)) {
      targets.push_back(pos);
    }
  }

  if (targets.empty()) {
    return result;
  }

  if (history) {
    history->beginOperation("Change spawn timer",
                            Domain::History::ActionType::Properties,
                            selection_snapshot);
    history->reserveTiles(targets.size());
  }

  result.mutated_positions.reserve(targets.size());
  for (const Domain::Position &pos : targets) {
    Domain::Tile *tile = map.getTile(pos);
    Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
    if (!tile || !creature || creature->is_npc) {
      continue;
    }
    if (history) {
      history->recordTileBefore(pos, tile);
    }
    creature->spawn_time = clamped_timer;
    if (include_alternatives) {
      for (auto &alt : creature->alternatives) {
        alt.spawn_time = clamped_timer;
      }
    }
    tile->markDirty();
    result.mutated_positions.push_back(pos);
  }

  result.updated_count = result.mutated_positions.size();
  if (result.updated_count > 0u) {
    map.markChanged();
    if (history) {
      history->endOperation(&map, selection_snapshot);
    }
  } else if (history) {
    history->cancelOperation();
  }

  return result;
}

BulkSpawnEditResult applyBulkSpawnSize(Core::IMapDocumentView &document,
                                       Core::ISessionHistoryView &history_view,
                                       int32_t new_size, int32_t max_radius,
                                       BulkSpawnSizeTarget target) {
  Domain::ChunkedMap *map = document.getMap();
  if (!map) {
    return {.updated_count = 0,
            .applied_value = clampSpawnSize(new_size, max_radius),
            .mutated_positions = {}};
  }
  auto &selection = history_view.getSelectionService();
  auto result = applyBulkSpawnSize(*map, selection,
                                   &history_view.getHistoryManager(), new_size,
                                   max_radius, target, &selection);
  if (!result.mutated_positions.empty()) {
    document.notifyTilesMutated(result.mutated_positions);
  }
  return result;
}

BulkSpawnEditResult applyBulkMonsterSpawnTimer(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history_view,
    int32_t new_timer, bool include_alternatives) {
  Domain::ChunkedMap *map = document.getMap();
  if (!map) {
    return {.updated_count = 0,
            .applied_value = clampSpawnTimer(new_timer),
            .mutated_positions = {}};
  }
  auto &selection = history_view.getSelectionService();
  auto result = applyBulkMonsterSpawnTimer(*map, selection,
                                           &history_view.getHistoryManager(),
                                           new_timer, include_alternatives,
                                           &selection);
  if (!result.mutated_positions.empty()) {
    document.notifyTilesMutated(result.mutated_positions);
  }
  return result;
}

} // namespace MapEditor::Services::Selection::BulkSpawnOperations
