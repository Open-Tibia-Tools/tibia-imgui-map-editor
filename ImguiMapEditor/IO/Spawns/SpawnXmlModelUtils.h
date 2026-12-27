#pragma once

#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "IO/Spawns/ISpawnCodec.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace MapEditor::IO::SpawnDetail {

[[nodiscard]] inline int32_t mergeRadiusValues(int32_t a, int32_t b) noexcept {
  return (a == -1 || b == -1) ? -1 : std::max(a, b);
}

[[nodiscard]] inline int32_t
effectiveSpawnRadius(const Domain::Spawn &spawn,
                     SpawnKindFilter filter) noexcept {
  if (filter == SpawnKindFilter::NpcsOnly) {
    return spawn.npc_radius != 0 ? spawn.npc_radius : spawn.radius;
  }
  if (filter == SpawnKindFilter::MonstersOnly) {
    return spawn.radius != 0 ? spawn.radius : spawn.npc_radius;
  }
  if (spawn.radius == -1 || spawn.npc_radius == -1) return -1;
  return std::max(spawn.radius, spawn.npc_radius);
}

[[nodiscard]] inline bool isValidWriteRadius(int32_t radius) noexcept {
  return radius == -1 || radius >= 1;
}

[[nodiscard]] inline Domain::Spawn makeSpawnData(const Domain::Position &pos,
                                                 int32_t radius,
                                                 Domain::SpawnKind kind) noexcept {
  const int32_t npc_radius =
      Domain::hasFlag(kind, Domain::SpawnKind::Npc) ? radius : 0;
  return Domain::Spawn(pos, radius, kind, npc_radius);
}

[[nodiscard]] inline bool mergeSpawnData(Domain::Spawn &existing,
                                         const Domain::Spawn &incoming) noexcept {
  const Domain::SpawnKind prev_kinds = existing.kinds;
  const int32_t prev_radius = existing.radius;
  const int32_t prev_npc_radius = existing.npc_radius;
  const bool had_monsters = existing.hasMonsters();
  const bool had_npcs = existing.hasNpcs();

  existing.kinds |= incoming.kinds;
  if (incoming.hasNpcs()) {
    const int32_t in_npc = effectiveSpawnRadius(incoming, SpawnKindFilter::NpcsOnly);
    existing.npc_radius =
        had_npcs ? mergeRadiusValues(existing.npc_radius, in_npc) : in_npc;
  }
  if (incoming.hasMonsters()) {
    const int32_t in_mon =
        effectiveSpawnRadius(incoming, SpawnKindFilter::MonstersOnly);
    existing.radius =
        had_monsters ? mergeRadiusValues(existing.radius, in_mon) : in_mon;
  } else if (!had_monsters) {
    existing.radius = existing.npc_radius != 0
                          ? existing.npc_radius
                          : mergeRadiusValues(existing.radius, incoming.radius);
  } else if (existing.radius == 0) {
    existing.radius = incoming.radius;
  }
  return existing.kinds != prev_kinds || existing.radius != prev_radius ||
         existing.npc_radius != prev_npc_radius;
}

[[nodiscard]] inline bool
expandSpawnRadiusForCreature(Domain::Spawn &active_spawn,
                             const Domain::Position &spawn_pos,
                             const Domain::Position &creature_pos, bool is_npc,
                             bool npc_split_context) noexcept {
  const int32_t offset_dist = std::max(std::abs(creature_pos.x - spawn_pos.x),
                                       std::abs(creature_pos.y - spawn_pos.y));
  if (offset_dist <= 0) return false;
  const int32_t prev_r = active_spawn.radius;
  const int32_t prev_nr = active_spawn.npc_radius;
  if (is_npc && npc_split_context) {
    if (active_spawn.npc_radius != -1) {
      active_spawn.npc_radius = std::max(active_spawn.npc_radius, offset_dist);
    }
    if (!active_spawn.hasMonsters() && active_spawn.radius != -1) {
      active_spawn.radius = std::max(active_spawn.radius, offset_dist);
    }
  } else {
    if (active_spawn.radius != -1) {
      active_spawn.radius = std::max(active_spawn.radius, offset_dist);
    }
    if (is_npc && active_spawn.npc_radius > 0) {
      active_spawn.npc_radius = std::max(active_spawn.npc_radius, offset_dist);
    }
  }
  return active_spawn.radius != prev_r || active_spawn.npc_radius != prev_nr;
}

[[nodiscard]] inline bool
hasCreatureVariant(const Domain::Creature &existing,
                   const Domain::CreatureAlternative &candidate) noexcept {
  if (existing.name == candidate.name && existing.weight == candidate.weight &&
      existing.spawn_time == candidate.spawn_time &&
      existing.direction == candidate.direction) {
    return true;
  }
  return std::ranges::find(existing.alternatives, candidate) !=
         existing.alternatives.end();
}

[[nodiscard]] inline bool
appendUniqueCreatureAlternative(Domain::Creature &target,
                                const Domain::CreatureAlternative &candidate) {
  if (hasCreatureVariant(target, candidate)) return false;
  target.alternatives.push_back(candidate);
  return true;
}

[[nodiscard]] inline bool
hasMonsterNameOnTile(const Domain::Creature &existing,
                     std::string_view name) noexcept {
  if (Utils::equalsIgnoreCaseAscii(existing.name, name)) return true;
  for (const auto &alt : existing.alternatives) {
    if (Utils::equalsIgnoreCaseAscii(alt.name, name)) return true;
  }
  return false;
}

} // namespace MapEditor::IO::SpawnDetail
