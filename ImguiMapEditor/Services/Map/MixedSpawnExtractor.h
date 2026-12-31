#pragma once

#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include <cstddef>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {

struct MixedSpawnMutation {
  Domain::Position pos;
  Domain::Spawn next_spawn;
  bool create_tile_if_missing = false;
};

struct MixedSpawnExtractionPlan {
  std::vector<MixedSpawnMutation> mutations;
  std::vector<Domain::Position> touched_tiles;
  size_t extracted_npc_spawns = 0;
  size_t resolved_source_spawns = 0;
  size_t unplaced_orphan_npcs = 0;

  [[nodiscard]] bool empty() const noexcept { return mutations.empty(); }
};

/**
 * Pure detector and plan-then-apply extractor for Canary/Crystal split-spawn
 * maps: detects dual Monster+NPC spawn centers and NPCs trapped inside a
 * monster spawn without a dedicated NPC spawn, and plans an atomic extraction
 * into standalone pure-NPC spawns (radius >= 1).
 */
class MixedSpawnExtractor {
public:
  [[nodiscard]] static bool
  hasMixedOrOrphanNpcInSpawn(const Domain::ChunkedMap &map,
                             const Domain::Position &spawn_pos,
                             const Domain::Spawn &spawn);

  [[nodiscard]] static MixedSpawnExtractionPlan
  planExtraction(const Domain::ChunkedMap &map,
                 std::span<const Domain::Position> spawn_positions);

  static size_t applyPlan(Domain::ChunkedMap &map,
                          const MixedSpawnExtractionPlan &plan,
                          std::vector<Domain::Position> &out_affected,
                          std::unordered_set<Domain::Position> &affected_seen);

  static void extractAndWarn(
      Domain::ChunkedMap &map,
      std::span<const Domain::Position> candidate_centers,
      Domain::History::HistoryManager *history,
      std::vector<std::string> &out_warnings,
      std::vector<Domain::Position> *out_affected = nullptr,
      std::unordered_set<Domain::Position> *affected_seen = nullptr);
};

} // namespace MapEditor::Services
