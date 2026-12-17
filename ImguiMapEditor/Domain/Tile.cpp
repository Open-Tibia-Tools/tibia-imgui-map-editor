#include "Tile.h"
#include "ChunkedMap.h" // Needed for Chunk definition
#include "ItemType.h"
#include "OpaqueTileData.h"
#include <algorithm>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Domain {

Tile::Tile(const Position &pos) : position_(pos) {}

Brushes::BrushId Tile::getZoneBrushId(TileFlag flag) const {
  switch (flag) {
  case TileFlag::ProtectionZone:
    return protection_zone_brush_id_;
  case TileFlag::NoPvp:
    return no_pvp_brush_id_;
  case TileFlag::NoLogout:
    return no_logout_brush_id_;
  case TileFlag::PvpZone:
    return pvp_zone_brush_id_;
  case TileFlag::Refresh:
    return refresh_brush_id_;
  case TileFlag::None:
    return Brushes::InvalidBrushId;
  }
  return Brushes::InvalidBrushId;
}

void Tile::setZoneBrushId(TileFlag flag, Brushes::BrushId brushId) {
  switch (flag) {
  case TileFlag::ProtectionZone:
    protection_zone_brush_id_ = brushId;
    break;
  case TileFlag::NoPvp:
    no_pvp_brush_id_ = brushId;
    break;
  case TileFlag::NoLogout:
    no_logout_brush_id_ = brushId;
    break;
  case TileFlag::PvpZone:
    pvp_zone_brush_id_ = brushId;
    break;
  case TileFlag::Refresh:
    refresh_brush_id_ = brushId;
    break;
  case TileFlag::None:
    break;
  }
}

Tile::~Tile() = default;

void Tile::setOpaqueData(std::unique_ptr<InvalidZoneState> data) {
    opaque_data_ = std::move(data);
}

void Tile::setGround(std::unique_ptr<Item> item) {
  ground_ = std::move(item);
  ground_brush_id_ = ground_ ? ground_->getOwnerBrushId() : Brushes::InvalidBrushId;
  markDirty();
}

std::unique_ptr<Item> Tile::removeGround() {
  ground_brush_id_ = Brushes::InvalidBrushId;
  markDirty();
  return std::move(ground_);
}

const Item *Tile::getItem(size_t index) const {
  if (index < items_.size()) {
    return items_[index].get();
  }
  return nullptr;
}

Item *Tile::getItem(size_t index) {
  if (index < items_.size()) {
    return items_[index].get();
  }
  return nullptr;
}

void Tile::addItem(std::unique_ptr<Item> item) {
  if (!item)
    return;

  // Check if this is a ground item using the final resolved item definition.
  const ItemType *type = item->getType();
  bool is_ground = false;

  if (type) {
    is_ground = type->isGround();
  }

  if (is_ground) {
    ground_ = std::move(item);
  } else {
    // RME-style sorted insertion:
    // - Items with always_on_bottom are sorted by top_order
    // - Items without always_on_bottom are appended at the end
    // - Items WITHOUT type info are placed at the beginning (bottom)
    //   since they are likely corrupted bottom items like borders
    if (type && type->isOnBottom()) {
      // Find insertion point: iterate through existing always_on_bottom items
      // Insert BEFORE the first item with higher top_order or without
      // always_on_bottom
      auto it = items_.begin();
      while (it != items_.end()) {
        const ItemType *it_type = (*it)->getType();
        if (!it_type) {
          // No type info - stop here (items without type are at start)
          break;
        }
        if (!it_type->isOnBottom()) {
          // Reached non-bottom items - insert here
          break;
        }
        if (type->alwaysOnTopOrder() < it_type->alwaysOnTopOrder()) {
          // Current item has lower priority - insert before
          break;
        }
        ++it;
      }
      items_.insert(it, std::move(item));
    } else if (!type) {
      // NO TYPE INFO: Insert at beginning (bottom of visual stack)
      // Invalid items should be at the bottom, not on top
      items_.insert(items_.begin(), std::move(item));
    } else {
      // Non-bottom items are appended at end (maintain insertion order)
      items_.push_back(std::move(item));
    }
  }
  markDirty();
}

void Tile::insertItem(size_t index, std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }

  if (index >= items_.size()) {
    items_.push_back(std::move(item));
  } else {
    items_.insert(items_.begin() + static_cast<ptrdiff_t>(index),
                  std::move(item));
  }

  markDirty();
}

std::unique_ptr<Item> Tile::removeItem(size_t index) {
  if (index >= items_.size()) {
    return nullptr;
  }
  auto item = std::move(items_[index]);
  items_.erase(items_.begin() + static_cast<ptrdiff_t>(index));
  markDirty();
  return item;
}

void Tile::clearItems() {
  items_.clear();
  markDirty();
}

void Tile::swapItems(size_t index1, size_t index2) {
  if (index1 < items_.size() && index2 < items_.size() && index1 != index2) {
    std::swap(items_[index1], items_[index2]);
    markDirty();
  }
}

void Tile::addItemDirect(std::unique_ptr<Item> item) {
  if (!item)
    return;
  // Direct append without sorting - used for undo/redo restoration
  // to preserve exact item order from snapshot
  items_.push_back(std::move(item));
  markDirty();
}

void Tile::removeFlag(TileFlag flag) {
  flags_ = static_cast<TileFlag>(static_cast<uint16_t>(flags_) &
                                 ~static_cast<uint16_t>(flag));
}

void Tile::addZoneId(uint16_t zone_id) {
  if (std::find(zone_ids_.begin(), zone_ids_.end(), zone_id) == zone_ids_.end()) {
    zone_ids_.push_back(zone_id);
    markDirty();
  }
}

void Tile::removeZoneId(uint16_t zone_id) {
  if (std::erase(zone_ids_, zone_id) > 0) {
    markDirty();
  }
}

bool Tile::hasZoneId(uint16_t zone_id) const {
  return std::find(zone_ids_.begin(), zone_ids_.end(), zone_id) != zone_ids_.end();
}

void Tile::clearZoneIds() {
  if (!zone_ids_.empty()) {
    zone_ids_.clear();
    markDirty();
  }
}

void Tile::markDirty() {
  if (parent_chunk_) {
    // Dirty metadata is tracked on the chunk, which optimizes rendering
    // and partial updates.
    parent_chunk_->setDirty(true);
  }
}

std::unique_ptr<Tile> Tile::clone() const {
  auto tile = std::make_unique<Tile>(position_);

  if (ground_) {
    tile->ground_ = ground_->clone();
  }

  for (const auto &item : items_) {
    tile->items_.push_back(item->clone());
  }

  tile->flags_ = flags_;
  tile->house_id_ = house_id_;
  tile->zone_ids_ = zone_ids_;
  tile->optional_border_ = optional_border_;
  tile->ground_brush_id_ = ground_brush_id_;
  tile->optional_border_brush_id_ = optional_border_brush_id_;
  tile->spawn_brush_id_ = spawn_brush_id_;
  tile->creature_brush_id_ = creature_brush_id_;
  tile->house_brush_id_ = house_brush_id_;
  tile->house_exit_brush_id_ = house_exit_brush_id_;
  tile->house_exit_house_id_ = house_exit_house_id_;
  tile->waypoint_brush_id_ = waypoint_brush_id_;
  tile->protection_zone_brush_id_ = protection_zone_brush_id_;
  tile->no_pvp_brush_id_ = no_pvp_brush_id_;
  tile->no_logout_brush_id_ = no_logout_brush_id_;
  tile->pvp_zone_brush_id_ = pvp_zone_brush_id_;
  tile->refresh_brush_id_ = refresh_brush_id_;

  if (spawn_) {
    // Spawn is a simple struct, copy it
    tile->spawn_ = std::make_unique<Spawn>(*spawn_);
  }

  if (creature_) {
    tile->creature_ = std::make_unique<Creature>(*creature_);
  }

  if (opaque_data_) {
    tile->opaque_data_ = std::make_unique<InvalidZoneState>(*opaque_data_);
  }

  return tile;
}

bool Tile::hasSameState(const Tile* other) const {
  if (!other) return false;
  if (this == other) return true;

  if (position_ != other->position_ ||
      flags_ != other->flags_ ||
      house_id_ != other->house_id_ ||
      zone_ids_ != other->zone_ids_ ||
      optional_border_ != other->optional_border_ ||
      ground_brush_id_ != other->ground_brush_id_ ||
      optional_border_brush_id_ != other->optional_border_brush_id_ ||
      spawn_brush_id_ != other->spawn_brush_id_ ||
      creature_brush_id_ != other->creature_brush_id_ ||
      house_brush_id_ != other->house_brush_id_ ||
      house_exit_brush_id_ != other->house_exit_brush_id_ ||
      house_exit_house_id_ != other->house_exit_house_id_ ||
      waypoint_brush_id_ != other->waypoint_brush_id_ ||
      protection_zone_brush_id_ != other->protection_zone_brush_id_ ||
      no_pvp_brush_id_ != other->no_pvp_brush_id_ ||
      no_logout_brush_id_ != other->no_logout_brush_id_ ||
      pvp_zone_brush_id_ != other->pvp_zone_brush_id_ ||
      refresh_brush_id_ != other->refresh_brush_id_) {
    return false;
  }

  // Ground item comparison
  if (ground_ || other->ground_) {
    if (!ground_ || !other->ground_) return false;
    if (!ground_->hasSameState(other->ground_.get())) return false;
  }

  // Stacked items comparison
  if (items_.size() != other->items_.size()) return false;
  for (size_t i = 0; i < items_.size(); ++i) {
    if (!items_[i]->hasSameState(other->items_[i].get())) return false;
  }

  // Spawn comparison
  if (spawn_ || other->spawn_) {
    if (!spawn_ || !other->spawn_) return false;
    if (spawn_->radius != other->spawn_->radius) return false;
  }

  // Creature comparison
  if (creature_ || other->creature_) {
    if (!creature_ || !other->creature_) return false;
    if (creature_->name != other->creature_->name ||
        creature_->spawn_time != other->creature_->spawn_time ||
        creature_->direction != other->creature_->direction ||
        creature_->is_npc != other->creature_->is_npc) {
      return false;
    }
    const auto &o1 = creature_->outfit;
    const auto &o2 = other->creature_->outfit;
    if (o1.lookType != o2.lookType || o1.lookItem != o2.lookItem ||
        o1.lookHead != o2.lookHead || o1.lookBody != o2.lookBody ||
        o1.lookLegs != o2.lookLegs || o1.lookFeet != o2.lookFeet ||
        o1.lookAddons != o2.lookAddons || o1.lookMount != o2.lookMount ||
        o1.lookMountHead != o2.lookMountHead ||
        o1.lookMountBody != o2.lookMountBody ||
        o1.lookMountLegs != o2.lookMountLegs ||
        o1.lookMountFeet != o2.lookMountFeet) {
      return false;
    }
  }

  return true;
}

bool Tile::hasHookSouth() const {
  // Check all items (including ground) for hook_south property
  if (ground_) {
    const ItemType *type = ground_->getType();
    if (type && type->hookSouth())
      return true;
  }
  for (const auto &item : items_) {
    const ItemType *type = item->getType();
    if (type && type->hookSouth())
      return true;
  }
  return false;
}

bool Tile::hasHookEast() const {
  // Check all items (including ground) for hook_east property
  if (ground_) {
    const ItemType *type = ground_->getType();
    if (type && type->hookEast())
      return true;
  }
  for (const auto &item : items_) {
    const ItemType *type = item->getType();
    if (type && type->hookEast())
      return true;
  }
  return false;
}

void Tile::setSpawn(std::unique_ptr<Spawn> spawn) {
  bool had_spawn = (spawn_ != nullptr);
  spawn_ = std::move(spawn);
  bool has_spawn = (spawn_ != nullptr);
  if (!has_spawn) {
    spawn_brush_id_ = Brushes::InvalidBrushId;
  }

  if (parent_chunk_) {
    parent_chunk_->invalidateSpawns();
    // Only update count if existence changed
    if (had_spawn && !has_spawn) {
      parent_chunk_->updateSpawnCount(-1);
    } else if (!had_spawn && has_spawn) {
      parent_chunk_->updateSpawnCount(1);
    }
  }
}

std::unique_ptr<Spawn> Tile::removeSpawn() {
  if (spawn_ && parent_chunk_) {
    parent_chunk_->invalidateSpawns();
    parent_chunk_->updateSpawnCount(-1);
  }
  spawn_brush_id_ = Brushes::InvalidBrushId;
  return std::move(spawn_);
}

void Tile::setCreature(std::unique_ptr<Creature> creature) {
  bool had_creature = (creature_ != nullptr);
  creature_ = std::move(creature);
  bool has_creature = (creature_ != nullptr);
  if (!has_creature) {
    creature_brush_id_ = Brushes::InvalidBrushId;
  }

  if (parent_chunk_) {
    // Only update count if existence changed
    if (had_creature && !has_creature) {
      parent_chunk_->updateCreatureCount(-1);
    } else if (!had_creature && has_creature) {
      parent_chunk_->updateCreatureCount(1);
    }
  }
}

} // namespace Domain
} // namespace MapEditor
