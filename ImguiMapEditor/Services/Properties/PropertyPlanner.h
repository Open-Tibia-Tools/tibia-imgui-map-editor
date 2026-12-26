#pragma once

#include "Core/Config.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/TileActionService.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
struct Creature;
class ItemDefinitionStore;
struct Spawn;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Properties {

struct ItemPropertyPlan {
  PropertyTarget target{};
  bool target_missing = false;
  bool has_changes = false;

  bool update_server_id = false;
  uint16_t server_id = 0;
  const Domain::ItemType *next_type = nullptr;

  uint16_t action_id = 0;
  uint16_t unique_id = 0;

  bool update_charges = false;
  uint16_t charges = 0;
  bool sync_subtype_from_charges = false;
  uint16_t synced_subtype = 1;

  bool update_count = false;
  uint16_t count = 1;

  bool update_fluid = false;
  uint16_t fluid_type = 0;

  bool update_tier = false;
  uint8_t tier = 0;

  bool update_depot_id = false;
  uint32_t depot_id = 0;

  bool update_door_id = false;
  uint32_t door_id = 0;

  bool update_text = false;
  std::string text;

  bool update_teleport = false;
  std::optional<Domain::Position> teleport_dest;

  bool update_podium = false;
  Domain::PodiumData podium{};
};

struct CreaturePropertyPlan {
  PropertyTarget target{};
  bool target_missing = false;
  bool has_changes = false;
  int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
  int32_t direction = 2;
};

struct SpawnCreatureTimeChange {
  Domain::Position pos{};
  uint64_t instance_id = 0;
  int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
};

struct SpawnCreatureDeleteEntry {
  Domain::Position pos{};
  uint64_t instance_id = 0;
};

struct SpawnPropertyPlan {
  PropertyTarget target{};
  bool target_missing = false;
  bool has_changes = false;
  bool spawn_changed = false;
  int32_t radius = Config::Spawn::MIN_RADIUS;
  int32_t npc_radius = 0;
  std::vector<SpawnCreatureTimeChange> creature_changes;
  std::vector<SpawnCreatureDeleteEntry> creature_deletes;
};

namespace PropertyPlanner {

// === Recursive ABA Lookup & Read Helpers ===

[[nodiscard]] const Domain::Item *
findItemByInstanceId(const Domain::Tile &tile, uint64_t instance_id,
                     std::vector<uint64_t> *out_container_path = nullptr) noexcept;

[[nodiscard]] Domain::Item *
findItemByInstanceIdMutable(Domain::Tile &tile, uint64_t instance_id) noexcept;

[[nodiscard]] const Domain::Item *
findItemByInstanceId(const Domain::ChunkedMap &map, const Domain::Position &pos,
                     uint64_t instance_id,
                     std::vector<uint64_t> *out_container_path = nullptr) noexcept;

[[nodiscard]] bool isTargetAlive(const Domain::ChunkedMap &map,
                                 const PropertyTarget &target) noexcept;

[[nodiscard]] ItemPropertyEdit readItemProperties(const Domain::Item &item);
[[nodiscard]] CreaturePropertyEdit
readCreatureProperties(const Domain::Creature &creature) noexcept;
[[nodiscard]] SpawnPropertyEdit
readSpawnProperties(const Domain::Spawn &spawn) noexcept;
[[nodiscard]] std::vector<SpawnCreatureTimeEntry>
collectSpawnCreatures(const Domain::ChunkedMap &map,
                      const Domain::Spawn &spawn);
[[nodiscard]] SpawnPropertyEdit
readSpawnProperties(const Domain::ChunkedMap &map, const Domain::Spawn &spawn);

// === Pure Decide Functions (Entity Properties) ===

[[nodiscard]] ItemPropertyPlan planItemEditForItem(
    const Domain::Item &item, const ItemPropertyCapabilities &caps,
    const ItemPropertyEdit &edit, uint16_t map_width = 0,
    uint16_t map_height = 0,
    const Domain::ItemDefinitionStore *item_store = nullptr);

[[nodiscard]] ItemPropertyPlan
planItemEdit(const Domain::ChunkedMap &map, const PropertyTarget &target,
             const ItemPropertyCapabilities &caps,
             const ItemPropertyEdit &edit,
             const Domain::ItemDefinitionStore *item_store = nullptr);

[[nodiscard]] CreaturePropertyPlan
planCreatureEdit(const Domain::ChunkedMap &map, const PropertyTarget &target,
                 const CreaturePropertyEdit &edit);

[[nodiscard]] SpawnPropertyPlan
planSpawnEdit(const Domain::ChunkedMap &map, const PropertyTarget &target,
              const SpawnPropertyEdit &edit,
              int32_t max_radius = Config::Spawn::MAX_RADIUS);

// Re-export tile-level action planners from TileActionService.
using TileActionService::isBorderItem;
using TileActionService::planDoorSwitch;
using TileActionService::planItemRotate;
using TileActionService::planTileEntityDelete;
using TileActionService::planTileFlagToggle;
using TileActionService::planTileStackMove;
using TileActionService::planTileStackSwap;

// Applies an ItemPropertyPlan directly to a single Domain::Item instance
// (shared by PropertyApplier and ContainerEditSession).
bool applyItemPlanToItem(
    Domain::Item &item, const ItemPropertyPlan &plan,
    const Domain::ItemDefinitionStore *item_store = nullptr);

} // namespace PropertyPlanner
} // namespace MapEditor::Services::Properties
