#include "Services/Map/EntityPropertyService.h"

#include "Core/BrushId.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Selection/SelectionService.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace MapEditor::Services::Map::EntityPropertyService {

namespace {

constexpr uint16_t kMinStackCount = 1u;
constexpr uint16_t kMaxStackCount = 100u;
constexpr uint32_t kMaxDepotId = std::numeric_limits<uint16_t>::max();
constexpr uint32_t kMaxDoorId = std::numeric_limits<uint8_t>::max();

[[nodiscard]] Domain::Item *findItemRecursive(Domain::Item *item,
                                              uint64_t instance_id) noexcept {
  if (!item) {
    return nullptr;
  }
  if (item->getInstanceId() == instance_id) {
    return item;
  }
  if (!item->isContainer()) {
    return nullptr;
  }
  const auto &children = std::as_const(*item).getContainerItems();
  for (const auto &child : children) {
    if (auto *found = findItemRecursive(child.get(), instance_id)) {
      return found;
    }
  }
  return nullptr;
}

[[nodiscard]] Domain::Item *findItemOnTile(Domain::Tile &tile,
                                           uint64_t instance_id) noexcept {
  if (instance_id == 0) {
    return nullptr;
  }
  if (auto *found = findItemRecursive(tile.getGround(), instance_id)) {
    return found;
  }
  for (const auto &item : tile.getItems()) {
    if (auto *found = findItemRecursive(item.get(), instance_id)) {
      return found;
    }
  }
  return nullptr;
}

[[nodiscard]] Domain::Position
clampTeleportDestination(const Domain::Position &pos) noexcept {
  return Domain::Position{
      std::max<int32_t>(0, pos.x),
      std::max<int32_t>(0, pos.y),
      static_cast<int16_t>(std::clamp<int32_t>(
          pos.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR)),
  };
}

} // namespace

ScopedTilePropertyTransaction::ScopedTilePropertyTransaction(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history,
    const Domain::Position &pos) noexcept
    : map_(map), history_(history), pos_(pos) {}

ScopedTilePropertyTransaction::~ScopedTilePropertyTransaction() { cancel(); }

void ScopedTilePropertyTransaction::begin(std::string_view label) {
  if (history_opened_ || !map_ || !history_) {
    return;
  }
  if (Domain::Tile *tile = map_->getTile(pos_)) {
    history_->beginOperation(std::string(label),
                             Domain::History::ActionType::Properties, nullptr);
    history_->recordTileBefore(pos_, tile);
    history_opened_ = true;
  }
}

bool ScopedTilePropertyTransaction::commit(bool mutated) {
  if (!mutated || !map_) {
    cancel();
    return false;
  }
  if (Domain::Tile *tile = map_->getTile(pos_)) {
    tile->markDirty();
  }
  map_->markChanged();
  if (history_opened_ && history_) {
    history_->endOperation(map_, nullptr);
    history_opened_ = false;
  }
  return true;
}

void ScopedTilePropertyTransaction::cancel() {
  if (history_opened_ && history_) {
    history_->cancelOperation();
    history_opened_ = false;
  }
}

bool isCreatureAlive(const Domain::ChunkedMap *map, const Domain::Position &pos,
                     uint64_t creature_instance_id) {
  if (!map || creature_instance_id == 0) {
    return false;
  }
  const Domain::Tile *tile = map->getTile(pos);
  const Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
  return creature != nullptr &&
         creature->getInstanceId() == creature_instance_id;
}

bool isSpawnAlive(const Domain::ChunkedMap *map, const Domain::Position &pos,
                  uint64_t spawn_instance_id) {
  if (!map || spawn_instance_id == 0) {
    return false;
  }
  const Domain::Tile *tile = map->getTile(pos);
  const Domain::Spawn *spawn = tile ? tile->getSpawn() : nullptr;
  return spawn != nullptr && spawn->getInstanceId() == spawn_instance_id;
}

const Domain::Item *findItem(const Domain::ChunkedMap *map,
                             const Domain::Position &pos,
                             uint64_t item_instance_id) {
  if (!map || item_instance_id == 0) {
    return nullptr;
  }
  Domain::Tile *tile = map->getTile(pos);
  return tile ? findItemOnTile(*tile, item_instance_id) : nullptr;
}

bool isItemAlive(const Domain::ChunkedMap *map, const Domain::Position &pos,
                 uint64_t item_instance_id) {
  return findItem(map, pos, item_instance_id) != nullptr;
}

EntityPropertyUpdateResult applyCreatureProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t creature_instance_id,
    const CreaturePropertyEdit &edit) {
  if (creature_instance_id == 0) {
    return {.applied = false, .target_missing = true};
  }
  Domain::Tile *tile = map.getTile(pos);
  Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
  if (!tile || !creature || creature->getInstanceId() != creature_instance_id) {
    return {.applied = false, .target_missing = true};
  }

  const int32_t next_spawn_time = std::clamp(
      edit.spawn_time, Config::Spawn::MIN_SPAWN_TIME,
      Config::Spawn::MAX_SPAWN_TIME);
  const int32_t next_direction = std::clamp(edit.direction, 0, 3);
  if (creature->spawn_time == next_spawn_time &&
      creature->direction == next_direction) {
    return {.applied = false, .target_missing = false};
  }

  if (history) {
    history->beginOperation("Edit creature properties",
                            Domain::History::ActionType::Properties, nullptr);
    history->recordTileBefore(pos, tile);
  }

  creature->spawn_time = next_spawn_time;
  creature->direction = next_direction;
  tile->markDirty();
  map.markChanged();

  if (history) {
    history->endOperation(&map, nullptr);
  }
  return {.applied = true, .target_missing = false};
}

EntityPropertyUpdateResult applySpawnProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t spawn_instance_id,
    const SpawnPropertyEdit &edit) {
  if (spawn_instance_id == 0) {
    return {.applied = false, .target_missing = true};
  }
  Domain::Tile *tile = map.getTile(pos);
  Domain::Spawn *spawn = tile ? tile->getSpawn() : nullptr;
  if (!tile || !spawn || spawn->getInstanceId() != spawn_instance_id) {
    return {.applied = false, .target_missing = true};
  }

  const int32_t next_radius = std::clamp(edit.radius, Config::Spawn::MIN_RADIUS,
                                         Config::Spawn::MAX_RADIUS);
  const int32_t next_npc_radius =
      edit.npc_radius.has_value()
          ? std::clamp(*edit.npc_radius, 0, Config::Spawn::MAX_RADIUS)
          : spawn->npc_radius;

  if (spawn->radius == next_radius && spawn->npc_radius == next_npc_radius) {
    return {.applied = false, .target_missing = false};
  }

  if (history) {
    history->beginOperation("Edit spawn properties",
                            Domain::History::ActionType::Properties, nullptr);
    history->recordTileBefore(pos, tile);
  }

  spawn->radius = next_radius;
  if (edit.npc_radius.has_value()) {
    spawn->npc_radius = next_npc_radius;
  }
  tile->markDirty();
  map.markChanged();

  if (history) {
    history->endOperation(&map, nullptr);
  }
  return {.applied = true, .target_missing = false};
}

EntityPropertyUpdateResult applyItemProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t item_instance_id,
    const ItemPropertyEdit &edit) {
  if (item_instance_id == 0) {
    return {.applied = false, .target_missing = true};
  }
  Domain::Tile *tile = map.getTile(pos);
  Domain::Item *item = tile ? findItemOnTile(*tile, item_instance_id) : nullptr;
  if (!tile || !item) {
    return {.applied = false, .target_missing = true};
  }

  const Domain::ItemType *item_type = item->getType();
  const bool is_fluid =
      item_type && (item_type->isFluidContainer() || item_type->isSplash());
  const bool is_stackable = item_type && item_type->isStackable();
  const bool is_depot = item_type && item_type->isDepot();
  const bool is_door = item_type && item_type->isDoor();
  const bool is_teleport = item_type && item_type->isTeleport();
  const bool is_writable =
      item_type && (item_type->isWriteable() || item_type->isReadable());

  const uint16_t next_aid = edit.action_id;
  const uint16_t next_uid = edit.unique_id;
  const uint16_t next_charges = edit.charges;
  const uint8_t next_tier = edit.tier;
  const uint16_t next_count =
      is_stackable
          ? std::clamp<uint16_t>(edit.count, kMinStackCount, kMaxStackCount)
          : item->getCount();
  const uint16_t next_fluid = is_fluid ? edit.fluid_type : item->getSubtype();
  const uint32_t next_depot_id =
      is_depot ? std::min<uint32_t>(edit.depot_id, kMaxDepotId)
               : item->getDepotId();
  const uint32_t next_door_id =
      is_door ? std::min<uint32_t>(edit.door_id, kMaxDoorId)
              : item->getDoorId();

  const std::optional<Domain::Position> next_teleport =
      (is_teleport && edit.teleport_dest.has_value())
          ? std::optional<Domain::Position>(
                clampTeleportDestination(*edit.teleport_dest))
          : std::nullopt;
  const Domain::Position *cur_teleport = item->getTeleportDestination();
  const bool teleport_changed =
      is_teleport &&
      ((next_teleport.has_value() != (cur_teleport != nullptr)) ||
       (next_teleport.has_value() && *cur_teleport != *next_teleport));

  const bool subtype_changed =
      is_fluid ? (item->getSubtype() != next_fluid)
               : (is_stackable && item->getCount() != next_count);
  const bool depot_changed = is_depot && (item->getDepotId() != next_depot_id);
  const bool door_changed = is_door && (item->getDoorId() != next_door_id);
  const bool text_changed = is_writable && (item->getText() != edit.text);

  const bool any_change =
      item->getActionId() != next_aid || item->getUniqueId() != next_uid ||
      item->getCharges() != next_charges || item->getTier() != next_tier ||
      text_changed || door_changed || subtype_changed || depot_changed ||
      teleport_changed;
  if (!any_change) {
    return {.applied = false, .target_missing = false};
  }

  if (history) {
    history->beginOperation("Edit item properties",
                            Domain::History::ActionType::Properties, nullptr);
    history->recordTileBefore(pos, tile);
  }

  item->setActionId(next_aid);
  item->setUniqueId(next_uid);
  item->setCharges(next_charges);
  item->setTier(next_tier);
  if (is_writable) {
    item->setText(edit.text);
  }

  if (is_fluid) {
    item->setSubtype(next_fluid);
  } else if (is_stackable) {
    item->setCount(next_count);
  }
  if (is_depot) {
    item->setDepotId(next_depot_id);
  }
  if (is_teleport) {
    if (next_teleport.has_value()) {
      item->setTeleportDestination(*next_teleport);
    } else if (cur_teleport != nullptr) {
      item->clearTeleportDestination();
    }
  }
  if (is_door) {
    item->setDoorId(next_door_id);
  }

  tile->markDirty();
  map.markChanged();

  if (history) {
    history->endOperation(&map, nullptr);
  }
  return {.applied = true, .target_missing = false};
}

EntityPropertyUpdateResult removeContainerItem(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t container_instance_id,
    size_t child_index) {
  if (container_instance_id == 0) {
    return {.applied = false, .target_missing = true};
  }
  Domain::Tile *tile = map.getTile(pos);
  Domain::Item *container =
      tile ? findItemOnTile(*tile, container_instance_id) : nullptr;
  if (!tile || !container) {
    return {.applied = false, .target_missing = true};
  }

  if (!container->isContainer() ||
      child_index >= std::as_const(*container).getContainerItems().size()) {
    return {.applied = false, .target_missing = false};
  }

  if (history) {
    history->beginOperation("Remove container item",
                            Domain::History::ActionType::Properties, nullptr);
    history->recordTileBefore(pos, tile);
  }

  auto &children = container->getContainerItems();
  children.erase(children.begin() + static_cast<std::ptrdiff_t>(child_index));
  tile->markDirty();
  map.markChanged();

  if (history) {
    history->endOperation(&map, nullptr);
  }
  return {.applied = true, .target_missing = false};
}

bool deleteTileEntity(Domain::ChunkedMap &map,
                      Domain::History::HistoryManager *history,
                      Services::Selection::SelectionService *selection,
                      const Domain::Position &pos, TileEntityKind kind) {
  Domain::Tile *tile = map.getTile(pos);
  if (!tile) {
    return false;
  }
  const bool is_spawn = (kind == TileEntityKind::Spawn);
  if (is_spawn ? !tile->hasSpawn() : !tile->hasCreature()) {
    return false;
  }

  if (history) {
    history->beginOperation(is_spawn ? "Delete spawn" : "Delete creature",
                            Domain::History::ActionType::Other, selection);
    history->recordTileBefore(pos, tile);
  }

  if (is_spawn) {
    tile->setSpawn(nullptr);
  } else {
    tile->setCreature(nullptr);
  }
  tile->markDirty();
  if (selection) {
    selection->removeEntity(Domain::Selection::EntityId{
        pos,
        is_spawn ? Domain::Selection::EntityType::Spawn
                 : Domain::Selection::EntityType::Creature,
        0});
  }
  map.markChanged();

  if (history) {
    history->endOperation(&map, selection);
  }
  return true;
}

bool deleteTileGround(Domain::ChunkedMap &map,
                      Domain::History::HistoryManager *history,
                      Services::Selection::SelectionService *selection,
                      const Domain::Position &pos) {
  Domain::Tile *tile = map.getTile(pos);
  if (!tile || !tile->hasGround()) {
    return false;
  }

  if (history) {
    history->beginOperation("Delete item", Domain::History::ActionType::Other,
                            selection);
    history->recordTileBefore(pos, tile);
  }

  tile->setGround(nullptr);
  if (selection) {
    selection->removeEntity(Domain::Selection::EntityId{
        pos, Domain::Selection::EntityType::Ground, 0});
  }
  tile->markDirty();
  map.markChanged();

  if (history) {
    history->endOperation(&map, selection);
  }
  return true;
}

bool deleteTileItemAt(Domain::ChunkedMap &map,
                      Domain::History::HistoryManager *history,
                      Services::Selection::SelectionService *selection,
                      const Domain::Position &pos, size_t item_index) {
  Domain::Tile *tile = map.getTile(pos);
  if (!tile || item_index >= tile->getItemCount()) {
    return false;
  }

  if (history) {
    history->beginOperation("Delete item", Domain::History::ActionType::Other,
                            selection);
    history->recordTileBefore(pos, tile);
  }

  tile->removeItem(item_index);
  if (selection) {
    selection->onTileItemRemoved(pos, static_cast<uint32_t>(item_index));
  }
  tile->markDirty();
  map.markChanged();

  if (history) {
    history->endOperation(&map, selection);
  }
  return true;
}

bool swapTileItems(Domain::ChunkedMap &map,
                   Domain::History::HistoryManager *history,
                   Services::Selection::SelectionService *selection,
                   const Domain::Position &pos, size_t index_a,
                   size_t index_b) {
  Domain::Tile *tile = map.getTile(pos);
  if (!tile || index_a == index_b || index_a >= tile->getItemCount() ||
      index_b >= tile->getItemCount()) {
    return false;
  }

  if (history) {
    history->beginOperation("Reorder item", Domain::History::ActionType::Other,
                            selection);
    history->recordTileBefore(pos, tile);
  }

  tile->swapItems(index_a, index_b);
  if (selection) {
    selection->onTileItemSwapped(pos, static_cast<uint32_t>(index_a),
                                 static_cast<uint32_t>(index_b));
  }
  tile->markDirty();
  map.markChanged();

  if (history) {
    history->endOperation(&map, selection);
  }
  return true;
}

std::optional<Domain::TileFlag> toggleTileFlag(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, Domain::TileFlag flag,
    std::string_view flag_label) {
  Domain::Tile *tile = map.getTile(pos);
  if (!tile) {
    return std::nullopt;
  }

  const bool active = Domain::hasFlag(tile->getFlags(), flag);
  if (active) {
    if (flag == Domain::TileFlag::ProtectionZone && tile->isHouseTile()) {
      return std::nullopt;
    }
  } else if (!tile->hasGround()) {
    return std::nullopt;
  }

  if (history) {
    history->beginOperation(std::format("Toggle {}", flag_label),
                            Domain::History::ActionType::Properties, nullptr);
    history->recordTileBefore(pos, tile);
  }

  if (active) {
    tile->removeFlag(flag);
    tile->setZoneBrushId(flag, Core::InvalidBrushId);
  } else {
    tile->addFlag(flag);
  }
  tile->markDirty();
  map.markChanged();

  if (history) {
    history->endOperation(&map, nullptr);
  }
  return tile->getFlags();
}

} // namespace MapEditor::Services::Map::EntityPropertyService
