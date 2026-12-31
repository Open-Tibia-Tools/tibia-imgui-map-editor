#include "Services/Map/MixedSpawnExtractor.h"

#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/SpawnQueries.h"
#include "Domain/Tile.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <optional>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Services {
namespace {

[[nodiscard]] bool hasDedicatedPureNpcSpawnCovering(
    const Domain::ChunkedMap &map, const Domain::Position &npc_pos,
    const std::unordered_set<Domain::Position> &excluded_centers) {
  bool covered = false;
  Domain::forEachCoveringSpawn(
      map, npc_pos, /*isNpc=*/true,
      [&](const Domain::Tile *spawn_tile, const Domain::Spawn *spawn) {
        if (covered || !spawn_tile || !spawn) {
          return;
        }
        if (excluded_centers.contains(spawn_tile->getPosition())) {
          return;
        }
        if (spawn->isNpcOnly()) {
          covered = true;
        }
      });
  return covered;
}

[[nodiscard]] bool isCoveredByPlannedNpcSpawn(
    const Domain::Position &npc_pos,
    const std::vector<MixedSpawnMutation> &mutations) noexcept {
  for (const auto &mut : mutations) {
    if (!mut.next_spawn.isNpcOnly() || mut.pos.z != npc_pos.z) {
      continue;
    }
    const int32_t r = mut.next_spawn.effectiveRadius(true, true);
    if (r >= Config::Spawn::MIN_RADIUS &&
        Domain::Spawn::isWithinRadius(r, npc_pos.x - mut.pos.x,
                                      npc_pos.y - mut.pos.y)) {
      return true;
    }
  }
  return false;
}

template <typename Callback>
void forEachCreatureTileInRadius(const Domain::ChunkedMap &map,
                                 const Domain::Position &center,
                                 int32_t radius, Callback &&fn) {
  if (radius < Config::Spawn::MIN_RADIUS) {
    if (const Domain::Tile *t = map.getTile(center); t && t->hasCreature()) {
      fn(*t);
    }
    return;
  }
  const int32_t min_x = std::max<int32_t>(0, center.x - radius);
  const int32_t min_y = std::max<int32_t>(0, center.y - radius);
  const int32_t max_x =
      std::min<int32_t>(Config::Map::MAX_SIZE - 1, center.x + radius);
  const int32_t max_y =
      std::min<int32_t>(Config::Map::MAX_SIZE - 1, center.y + radius);

  std::vector<Domain::Chunk *> chunks;
  map.getVisibleChunks(min_x, min_y, max_x, max_y, center.z, chunks);
  for (const Domain::Chunk *chunk : chunks) {
    if (!chunk || !chunk->hasCreatures()) {
      continue;
    }
    const int lx0 = std::max(0, min_x - chunk->world_x);
    const int ly0 = std::max(0, min_y - chunk->world_y);
    const int lx1 = std::min(Domain::Chunk::SIZE, max_x - chunk->world_x + 1);
    const int ly1 = std::min(Domain::Chunk::SIZE, max_y - chunk->world_y + 1);
    chunk->forEachTileInRegion(lx0, ly0, lx1, ly1, [&](const Domain::Tile *t) {
      if (t && t->hasCreature()) {
        fn(*t);
      }
    });
  }
}

[[nodiscard]] std::optional<Domain::Position> findPlacementTileForNpcSpawn(
    const Domain::ChunkedMap &map, const Domain::Position &npc_pos,
    const std::unordered_set<Domain::Position> &occupied_centers) {
  auto isFree = [&](const Domain::Position &cand) -> bool {
    if (!cand.isValid() || cand.x < 0 || cand.y < 0 ||
        cand.x >= Config::Map::MAX_SIZE || cand.y >= Config::Map::MAX_SIZE) {
      return false;
    }
    if (occupied_centers.contains(cand)) {
      return false;
    }
    const Domain::Tile *t = map.getTile(cand);
    return !t || !t->hasSpawn();
  };

  if (isFree(npc_pos)) {
    return npc_pos;
  }

  constexpr std::array<std::pair<int32_t, int32_t>, 8> kOffsets = {{
      {1, 0}, {-1, 0}, {0, 1}, {0, -1},
      {1, 1}, {-1, 1}, {1, -1}, {-1, -1},
  }};
  std::optional<Domain::Position> fallback_any;
  for (const auto &[dx, dy] : kOffsets) {
    const Domain::Position cand{npc_pos.x + dx, npc_pos.y + dy, npc_pos.z};
    if (!isFree(cand)) {
      continue;
    }
    const Domain::Tile *t = map.getTile(cand);
    if (t && t->hasGround() && !t->isBlocking()) {
      return cand;
    }
    if (!fallback_any.has_value()) {
      fallback_any = cand;
    }
  }
  return fallback_any;
}

} // namespace

bool MixedSpawnExtractor::hasMixedOrOrphanNpcInSpawn(
    const Domain::ChunkedMap &map, const Domain::Position &spawn_pos,
    const Domain::Spawn &spawn) {
  if (!map.getFormatProfile().usesSplitSpawns()) {
    return false;
  }
  if (spawn.isDualKind()) {
    return true;
  }
  if (!spawn.isMonsterOnly()) {
    return false;
  }
  const int32_t monster_r = spawn.effectiveRadius(false, true);
  if (monster_r < Config::Spawn::MIN_RADIUS) {
    return false;
  }
  const std::unordered_set<Domain::Position> empty_excl;
  bool found_orphan_npc = false;
  forEachCreatureTileInRadius(map, spawn_pos, monster_r, [&](const Domain::Tile &t) {
    if (found_orphan_npc || !t.hasNpc()) {
      return;
    }
    if (!hasDedicatedPureNpcSpawnCovering(map, t.getPosition(), empty_excl)) {
      found_orphan_npc = true;
    }
  });
  return found_orphan_npc;
}

MixedSpawnExtractionPlan MixedSpawnExtractor::planExtraction(
    const Domain::ChunkedMap &map,
    std::span<const Domain::Position> spawn_positions) {
  MixedSpawnExtractionPlan plan;
  if (!map.getFormatProfile().usesSplitSpawns() || spawn_positions.empty()) {
    return plan;
  }

  std::vector<Domain::Position> sorted_spawns(spawn_positions.begin(),
                                              spawn_positions.end());
  std::ranges::sort(sorted_spawns, [](const Domain::Position &a,
                                      const Domain::Position &b) noexcept {
    if (a.z != b.z) return a.z < b.z;
    if (a.y != b.y) return a.y < b.y;
    return a.x < b.x;
  });
  sorted_spawns.erase(std::unique(sorted_spawns.begin(), sorted_spawns.end()),
                      sorted_spawns.end());

  std::unordered_set<Domain::Position> dual_centers;
  for (const auto &pos : sorted_spawns) {
    const Domain::Tile *t = map.getTile(pos);
    if (t && t->hasSpawn() && t->getSpawn()->isDualKind()) {
      dual_centers.insert(pos);
    }
  }

  std::unordered_set<Domain::Position> occupied_centers;
  std::unordered_set<Domain::Position> touched_seen;
  auto recordTouched = [&](const Domain::Position &p) {
    if (touched_seen.insert(p).second) {
      plan.touched_tiles.push_back(p);
    }
  };

  for (const Domain::Position &spawn_pos : sorted_spawns) {
    const Domain::Tile *tile = map.getTile(spawn_pos);
    const Domain::Spawn *spawn = tile ? tile->getSpawn() : nullptr;
    if (!spawn || (!spawn->isDualKind() && !spawn->isMonsterOnly())) {
      continue;
    }

    const int32_t monster_r =
        std::max<int32_t>(Config::Spawn::MIN_RADIUS, spawn->effectiveRadius(false, true));
    const int32_t npc_r = spawn->isDualKind()
                              ? std::max<int32_t>(Config::Spawn::MIN_RADIUS,
                                                  spawn->effectiveRadius(true, true))
                              : monster_r;
    const int32_t scan_r = std::max(monster_r, npc_r);

    bool has_any_monster = false;
    std::vector<Domain::Position> npc_positions;
    forEachCreatureTileInRadius(map, spawn_pos, scan_r, [&](const Domain::Tile &t) {
      const Domain::Position pos = t.getPosition();
      const int32_t dx = pos.x - spawn_pos.x;
      const int32_t dy = pos.y - spawn_pos.y;
      if (t.hasMonster() && Domain::Spawn::isWithinRadius(monster_r, dx, dy)) {
        has_any_monster = true;
      }
      if (t.hasNpc() && Domain::Spawn::isWithinRadius(npc_r, dx, dy)) {
        npc_positions.push_back(pos);
      }
    });

    if (spawn->isDualKind() && !has_any_monster) {
      Domain::Spawn converted = *spawn;
      converted.kinds = Domain::SpawnKind::Npc;
      converted.radius = 0;
      converted.npc_radius = npc_r;
      plan.mutations.push_back(MixedSpawnMutation{
          .pos = spawn_pos,
          .next_spawn = converted,
          .create_tile_if_missing = false,
      });
      occupied_centers.insert(spawn_pos);
      recordTouched(spawn_pos);
      ++plan.resolved_source_spawns;
      continue;
    }

    if (spawn->isDualKind()) {
      Domain::Spawn monster_only = *spawn;
      monster_only.kinds = Domain::SpawnKind::Monster;
      monster_only.radius = monster_r;
      monster_only.npc_radius = 0;
      plan.mutations.push_back(MixedSpawnMutation{
          .pos = spawn_pos,
          .next_spawn = monster_only,
          .create_tile_if_missing = false,
      });
      occupied_centers.insert(spawn_pos);
      recordTouched(spawn_pos);
    }

    std::ranges::sort(npc_positions, [](const Domain::Position &a,
                                        const Domain::Position &b) noexcept {
      if (a.z != b.z) return a.z < b.z;
      if (a.y != b.y) return a.y < b.y;
      return a.x < b.x;
    });

    bool extracted_for_spawn = false;
    bool unplaced_for_spawn = false;
    for (const Domain::Position &npc_pos : npc_positions) {
      if (hasDedicatedPureNpcSpawnCovering(map, npc_pos, dual_centers) ||
          isCoveredByPlannedNpcSpawn(npc_pos, plan.mutations)) {
        continue;
      }
      const auto placement =
          findPlacementTileForNpcSpawn(map, npc_pos, occupied_centers);
      if (!placement.has_value()) {
        ++plan.unplaced_orphan_npcs;
        unplaced_for_spawn = true;
        spdlog::warn(
            "MixedSpawnExtractor: No free spawn center in 3x3 around NPC at "
            "({},{},{}); manual NPC spawn placement required.",
            npc_pos.x, npc_pos.y, npc_pos.z);
        continue;
      }
      Domain::Spawn npc_spawn(*placement, 0, Domain::SpawnKind::Npc,
                              Config::Spawn::MIN_RADIUS);
      plan.mutations.push_back(MixedSpawnMutation{
          .pos = *placement,
          .next_spawn = npc_spawn,
          .create_tile_if_missing = true,
      });
      occupied_centers.insert(*placement);
      recordTouched(*placement);
      ++plan.extracted_npc_spawns;
      extracted_for_spawn = true;
    }
    if ((spawn->isDualKind() || extracted_for_spawn) && !unplaced_for_spawn) {
      ++plan.resolved_source_spawns;
    }
  }

  return plan;
}

size_t MixedSpawnExtractor::applyPlan(
    Domain::ChunkedMap &map, const MixedSpawnExtractionPlan &plan,
    std::vector<Domain::Position> &out_affected,
    std::unordered_set<Domain::Position> &affected_seen) {
  size_t applied = 0u;
  for (const auto &mut : plan.mutations) {
    Domain::Tile *tile = mut.create_tile_if_missing
                             ? map.getOrCreateTile(mut.pos)
                             : map.getTile(mut.pos);
    if (!tile) {
      continue;
    }
    tile->setSpawn(std::make_unique<Domain::Spawn>(mut.next_spawn));
    if (auto *chunk = tile->getParentChunk()) {
      chunk->invalidateSpawns();
    }
    tile->markDirty();
    if (affected_seen.insert(mut.pos).second) {
      out_affected.push_back(mut.pos);
    }
    ++applied;
  }
  return applied;
}

void MixedSpawnExtractor::extractAndWarn(
    Domain::ChunkedMap &map,
    std::span<const Domain::Position> candidate_centers,
    Domain::History::HistoryManager *history,
    std::vector<std::string> &out_warnings,
    std::vector<Domain::Position> *out_affected,
    std::unordered_set<Domain::Position> *affected_seen) {
  if (!map.getFormatProfile().usesSplitSpawns() || candidate_centers.empty()) {
    return;
  }

  std::vector<Domain::Position> mixed_centers;
  std::unordered_set<Domain::Position> checked;
  for (const auto &pos : candidate_centers) {
    if (!checked.insert(pos).second) {
      continue;
    }
    const Domain::Tile *tile = map.getTile(pos);
    if (tile && tile->hasSpawn() &&
        hasMixedOrOrphanNpcInSpawn(map, pos, *tile->getSpawn())) {
      mixed_centers.push_back(pos);
    }
  }
  if (mixed_centers.empty()) {
    return;
  }

  const auto plan = planExtraction(map, mixed_centers);
  if (!plan.empty()) {
    if (history) {
      for (const auto &touched : plan.touched_tiles) {
        history->recordTileBefore(touched, map.getTile(touched));
      }
    }
    std::vector<Domain::Position> local_affected;
    std::unordered_set<Domain::Position> local_seen;
    (void)applyPlan(map, plan, out_affected ? *out_affected : local_affected,
                    affected_seen ? *affected_seen : local_seen);
  }
  if (plan.resolved_source_spawns > 0u || plan.extracted_npc_spawns > 0u) {
    Utils::appendUniqueString(
        out_warnings,
        std::format(
            "Auto-split {} mixed Monster/NPC spawn(s) for Canary split-spawn "
            "format ({} dedicated NPC spawn(s) created).",
            plan.resolved_source_spawns, plan.extracted_npc_spawns));
  }
  if (plan.unplaced_orphan_npcs > 0u) {
    Utils::appendUniqueString(
        out_warnings,
        std::format(
            "{} imported NPC(s) could not be given a free adjacent NPC spawn "
            "center; place an NPC spawn manually.",
            plan.unplaced_orphan_npcs));
  }
}

} // namespace MapEditor::Services
