#pragma once

#include "Core/Config.h"
#include "Domain/FormatRules.h"
#include "Domain/Position.h"
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
struct Spawn;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services {

class ClientDataService;

enum class SpawnIssueType : uint8_t {
  InvalidSpawntime = 0,
  UnknownCreature,
  KindMismatch,
  BlockedTile,
  MissingTile,
  EmptyTile,
  UnwalkableZone,
  InvalidWeight
};

struct SpawnValidationSettings {
  bool check_invalid_spawntime = true;
  bool check_invalid_weight = true;
  bool check_unknown_creature = true;
  bool check_blocked_tiles = true;
  bool check_missing_or_empty_tiles = true;
  bool check_unwalkable_zone = true;
  bool use_format_rules_min_spawntime = true;
  int32_t min_spawntime = Config::Spawn::MIN_SPAWN_TIME;
  int32_t max_spawntime = Config::Spawn::MAX_SPAWN_TIME;
};

struct SpawnIssue {
  uint32_t id = 0;
  std::string name;
  Domain::Position pos;
  Domain::Position spawn_center;
  int32_t spawntime = 0;
  bool is_npc = false;
  bool is_alternative = false;
  uint32_t alternative_index = 0;
  SpawnIssueType type = SpawnIssueType::InvalidSpawntime;
  std::string description;

  [[nodiscard]] std::string_view typeLabel() const noexcept;
  [[nodiscard]] std::string_view kindLabel() const noexcept;
};

struct SpawnVisitedCreatureKey {
  Domain::Position pos;
  bool is_npc = false;
  bool operator==(const SpawnVisitedCreatureKey &) const noexcept = default;
};

struct SpawnVisitedCreatureKeyHash {
  size_t operator()(const SpawnVisitedCreatureKey &k) const noexcept {
    const size_t h = k.pos.hash();
    return h ^
           (static_cast<size_t>(k.is_npc ? 0x9E3779B97F4A7C15ULL : 0ULL) +
            (h << 6) + (h >> 2));
  }
};

struct SpawnScanAccumulator {
  uint32_t next_id = 1;
  std::vector<SpawnIssue> issues;
  std::unordered_set<SpawnVisitedCreatureKey, SpawnVisitedCreatureKeyHash>
      visited_creatures;
};

/**
 * Pure map-service validator matching RME Redux SpawnValidator (7 issue types)
 * with EffectiveFormatRules-driven min_spawn_time_sec and single/bulk
 * undoable HistoryManager repair/removal operations.
 */
class SpawnValidatorService {
public:
  [[nodiscard]] static SpawnValidationSettings
  defaultSettingsForRules(const Domain::EffectiveFormatRules &rules) noexcept;

  [[nodiscard]] static std::pair<int32_t, int32_t>
  resolveSpawntimeRange(const Domain::EffectiveFormatRules &rules,
                        const SpawnValidationSettings &settings) noexcept;

  static void inspectSpawnArea(const Domain::ChunkedMap &map,
                               const ClientDataService *client_data,
                               const SpawnValidationSettings &settings,
                               int32_t min_time, int32_t max_time,
                               const Domain::Position &spawn_pos,
                               const Domain::Spawn &spawn,
                               SpawnScanAccumulator &accum);

  [[nodiscard]] static std::vector<SpawnIssue>
  scanMap(const Domain::ChunkedMap &map, const ClientDataService *client_data,
          const SpawnValidationSettings &settings = {});

  [[nodiscard]] static std::vector<SpawnIssue>
  scanMap(const Domain::ChunkedMap &map, const ClientDataService *client_data,
          const Domain::EffectiveFormatRules &rules,
          const SpawnValidationSettings &settings = {});

  static bool
  removeIssue(Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
              const SpawnIssue &issue,
              std::vector<Domain::Position> *out_affected = nullptr);

  static size_t
  removeIssues(Domain::ChunkedMap &map,
               Domain::History::HistoryManager *history,
               std::span<const SpawnIssue> issues,
               std::vector<Domain::Position> *out_affected = nullptr);

  static bool
  fixSpawntimeIssue(Domain::ChunkedMap &map,
                    Domain::History::HistoryManager *history,
                    const SpawnIssue &issue, int32_t clamped_spawntime,
                    std::vector<Domain::Position> *out_affected = nullptr);

  static size_t
  fixAllSpawntimeIssues(Domain::ChunkedMap &map,
                        Domain::History::HistoryManager *history,
                        std::span<const SpawnIssue> issues,
                        int32_t min_spawntime, int32_t max_spawntime,
                        std::vector<Domain::Position> *out_affected = nullptr);
};

} // namespace MapEditor::Services
