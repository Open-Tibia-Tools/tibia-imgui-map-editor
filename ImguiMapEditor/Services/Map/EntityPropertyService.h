#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
enum class TileFlag : uint16_t;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services::Selection {
class SelectionService;
} // namespace MapEditor::Services::Selection

namespace MapEditor::Services::Map {

struct CreaturePropertyEdit {
  int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
  int32_t direction = 2; // 0=North, 1=East, 2=South, 3=West
};

struct SpawnPropertyEdit {
  int32_t radius = Config::Spawn::MIN_RADIUS;
  std::optional<int32_t> npc_radius; // std::nullopt preserves existing npc_radius
};

struct ItemPropertyEdit {
  uint16_t action_id = 0;
  uint16_t unique_id = 0;
  uint16_t count = 1;
  uint16_t charges = 0;
  uint8_t tier = 0;
  uint32_t depot_id = 0;
  uint16_t fluid_type = 0;
  std::string text;
  std::optional<Domain::Position> teleport_dest; // std::nullopt clears teleport
  uint32_t door_id = 0;
};

struct EntityPropertyUpdateResult {
  bool applied = false;
  bool target_missing = false;
};

enum class TileEntityKind : uint8_t {
  Spawn,
  Creature,
};

/**
 * Stateless service functions owning validated, ABA-proof, history-recorded
 * mutations for tile entities, item properties, flags, and stack edits.
 */
namespace EntityPropertyService {

/**
 * RAII history/dirty transaction for inline tile property panels (e.g.
 * BrowseTileWindow) so UI views never orchestrate HistoryManager directly.
 */
class ScopedTilePropertyTransaction {
public:
  ScopedTilePropertyTransaction(Domain::ChunkedMap *map,
                                Domain::History::HistoryManager *history,
                                const Domain::Position &pos) noexcept;
  ~ScopedTilePropertyTransaction();

  ScopedTilePropertyTransaction(const ScopedTilePropertyTransaction &) = delete;
  ScopedTilePropertyTransaction &
  operator=(const ScopedTilePropertyTransaction &) = delete;

  void begin(std::string_view label);
  bool commit(bool mutated = true);
  void cancel();

private:
  Domain::ChunkedMap *map_ = nullptr;
  Domain::History::HistoryManager *history_ = nullptr;
  Domain::Position pos_{};
  bool history_opened_ = false;
};

[[nodiscard]] bool isCreatureAlive(const Domain::ChunkedMap *map,
                                   const Domain::Position &pos,
                                   uint64_t creature_instance_id);

[[nodiscard]] bool isSpawnAlive(const Domain::ChunkedMap *map,
                                const Domain::Position &pos,
                                uint64_t spawn_instance_id);

[[nodiscard]] bool isItemAlive(const Domain::ChunkedMap *map,
                               const Domain::Position &pos,
                               uint64_t item_instance_id);

[[nodiscard]] const Domain::Item *findItem(const Domain::ChunkedMap *map,
                                           const Domain::Position &pos,
                                           uint64_t item_instance_id);

[[nodiscard]] EntityPropertyUpdateResult applyCreatureProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t creature_instance_id,
    const CreaturePropertyEdit &edit);

[[nodiscard]] EntityPropertyUpdateResult applySpawnProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t spawn_instance_id,
    const SpawnPropertyEdit &edit);

[[nodiscard]] EntityPropertyUpdateResult applyItemProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t item_instance_id,
    const ItemPropertyEdit &edit);

[[nodiscard]] EntityPropertyUpdateResult removeContainerItem(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t container_instance_id,
    size_t child_index);

[[nodiscard]] bool deleteTileEntity(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const Domain::Position &pos, TileEntityKind kind);

[[nodiscard]] bool deleteTileGround(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const Domain::Position &pos);

[[nodiscard]] bool deleteTileItemAt(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const Domain::Position &pos, size_t item_index);

[[nodiscard]] bool swapTileItems(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const Domain::Position &pos, size_t index_a, size_t index_b);

[[nodiscard]] std::optional<Domain::TileFlag> toggleTileFlag(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, Domain::TileFlag flag,
    std::string_view flag_label);

} // namespace EntityPropertyService

} // namespace MapEditor::Services::Map
