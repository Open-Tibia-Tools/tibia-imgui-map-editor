#pragma once

#include "Core/Config.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/Position.h"
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
} // namespace History
namespace Selection {
class ISelectionSnapshotProvider;
} // namespace Selection
} // namespace MapEditor::Domain

namespace MapEditor::Services::Selection {

class SelectionService;

inline constexpr int32_t kMinSpawnSize =
    static_cast<int32_t>(Config::Spawn::MIN_RADIUS);
inline constexpr int32_t kDefaultMaxSpawnSize =
    static_cast<int32_t>(Config::Spawn::MAX_RADIUS);
inline constexpr int32_t kMinSpawnTimerSeconds =
    static_cast<int32_t>(Config::Spawn::MIN_SPAWN_TIME);
inline constexpr int32_t kMaxSpawnTimerSeconds =
    static_cast<int32_t>(Config::Spawn::MAX_SPAWN_TIME);
inline constexpr int32_t kDefaultSpawnTimerSeconds =
    static_cast<int32_t>(Config::Spawn::DEFAULT_SPAWN_TIME);

/**
 * Radius target when changing spawn sizes on OTBM5 split-spawn maps.
 * On unified spawn maps, all edits update the unified radius and clear stale
 * npc_radius so shrinking always takes effect.
 */
enum class BulkSpawnSizeTarget : uint8_t {
  Both = 0,
  MonsterOnly = 1,
  NpcOnly = 2,
};

struct BulkSpawnSelectionSummary {
  size_t spawn_count = 0;
  size_t monster_spawn_count = 0;
  size_t npc_spawn_count = 0;
  size_t monster_count = 0;
  size_t alternative_monster_count = 0;
  std::optional<int32_t> common_spawn_size;
  std::optional<int32_t> common_monster_spawn_size;
  std::optional<int32_t> common_npc_spawn_size;
  std::optional<int32_t> common_monster_spawntime;
  int32_t initial_spawn_size = kMinSpawnSize;
  int32_t initial_monster_spawn_size = kMinSpawnSize;
  int32_t initial_npc_spawn_size = kMinSpawnSize;
  int32_t initial_monster_spawntime = kDefaultSpawnTimerSeconds;
  bool has_split_npc_radii = false;
};

struct BulkSpawnEditResult {
  size_t updated_count = 0;
  int32_t applied_value = 0;
  std::vector<Domain::Position> mutated_positions;
};

/**
 * Pure selection inspection and undoable bulk mutation helpers for selected
 * spawns (radius) and selected monsters (respawn timer, excluding NPCs).
 */
namespace BulkSpawnOperations {

[[nodiscard]] int32_t clampSpawnSize(
    int32_t value, int32_t max_radius = kDefaultMaxSpawnSize) noexcept;
[[nodiscard]] int32_t clampSpawnTimer(int32_t value) noexcept;

// Zero-allocation context-menu eligibility checks (early-out via bucket counts)
[[nodiscard]] bool hasSelectedSpawn(const Domain::ChunkedMap &map,
                                    const SelectionService &selection) noexcept;
[[nodiscard]] bool
hasSelectedMonster(const Domain::ChunkedMap &map,
                   const SelectionService &selection) noexcept;

// Deterministic (z, y, x)-ordered summary of selected spawns and monsters
[[nodiscard]] BulkSpawnSelectionSummary
summarizeSelectedSpawnsAndCreatures(const Domain::ChunkedMap &map,
                                    const SelectionService &selection);

// Pure map-level mutation APIs (unit-testable without EditorSession)
[[nodiscard]] BulkSpawnEditResult applyBulkSpawnSize(
    Domain::ChunkedMap &map, const SelectionService &selection,
    Domain::History::HistoryManager *history, int32_t new_size,
    int32_t max_radius = kDefaultMaxSpawnSize,
    BulkSpawnSizeTarget target = BulkSpawnSizeTarget::Both,
    Domain::Selection::ISelectionSnapshotProvider *selection_snapshot = nullptr);

[[nodiscard]] BulkSpawnEditResult applyBulkMonsterSpawnTimer(
    Domain::ChunkedMap &map, const SelectionService &selection,
    Domain::History::HistoryManager *history, int32_t new_timer,
    bool include_alternatives = false,
    Domain::Selection::ISelectionSnapshotProvider *selection_snapshot = nullptr);

// Narrow session-view overloads (record selection snapshot + notifyTilesMutated)
[[nodiscard]] BulkSpawnEditResult applyBulkSpawnSize(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history_view,
    int32_t new_size, int32_t max_radius = kDefaultMaxSpawnSize,
    BulkSpawnSizeTarget target = BulkSpawnSizeTarget::Both);

[[nodiscard]] BulkSpawnEditResult applyBulkMonsterSpawnTimer(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history_view,
    int32_t new_timer, bool include_alternatives = false);

// Convenience overloads for composite session types implementing both roles
template <typename Session>
  requires std::derived_from<Session, Core::IMapDocumentView> &&
           std::derived_from<Session, Core::ISessionHistoryView>
[[nodiscard]] BulkSpawnEditResult applyBulkSpawnSize(
    Session &session, int32_t new_size,
    int32_t max_radius = kDefaultMaxSpawnSize,
    BulkSpawnSizeTarget target = BulkSpawnSizeTarget::Both) {
  return applyBulkSpawnSize(static_cast<Core::IMapDocumentView &>(session),
                            static_cast<Core::ISessionHistoryView &>(session),
                            new_size, max_radius, target);
}

template <typename Session>
  requires std::derived_from<Session, Core::IMapDocumentView> &&
           std::derived_from<Session, Core::ISessionHistoryView>
[[nodiscard]] BulkSpawnEditResult
applyBulkMonsterSpawnTimer(Session &session, int32_t new_timer,
                           bool include_alternatives = false) {
  return applyBulkMonsterSpawnTimer(
      static_cast<Core::IMapDocumentView &>(session),
      static_cast<Core::ISessionHistoryView &>(session), new_timer,
      include_alternatives);
}

} // namespace BulkSpawnOperations
} // namespace MapEditor::Services::Selection
