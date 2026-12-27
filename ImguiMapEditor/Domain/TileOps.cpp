#include "Tile.h"
#include "ChunkedMap.h" // Needed for Chunk definition
#include "ItemType.h"
#include "OpaqueTileData.h"
#include <algorithm>
#include <memory>
#include <utility>

namespace MapEditor {
namespace Domain {

namespace {

constexpr uint32_t kKnownMapFlagsMask =
    static_cast<uint32_t>(TileFlag::ProtectionZone) |
    static_cast<uint32_t>(TileFlag::Deprecated) |
    static_cast<uint32_t>(TileFlag::NoPvp) |
    static_cast<uint32_t>(TileFlag::NoLogout) |
    static_cast<uint32_t>(TileFlag::PvpZone) |
    static_cast<uint32_t>(TileFlag::Refresh);

} // namespace

bool Tile::hasOtbmContent() const noexcept {
  if (has_ground_ || !items_.empty()) {
    return true;
  }
  if (flags_ != TileFlag::None || house_id_ != 0) {
    return true;
  }
  if (!extra_) {
    return false;
  }
  return extra_->opaque_data && extra_->opaque_data->hasContent();
}

bool Tile::hasSerializableContent() const noexcept {
  if (hasOtbmContent()) {
    return true;
  }
  return extra_ && (extra_->spawn != nullptr || extra_->creature != nullptr);
}

void Tile::orMapFlags(uint32_t raw_flags) {
  const TileFlag known = static_cast<TileFlag>(raw_flags & kKnownMapFlagsMask);
  const uint32_t unknown = raw_flags & ~kKnownMapFlagsMask;
  TileFlag next_flags = flags_ | known;
  const TileFlag combined_pvp = next_flags & kExclusivePvpZoneFlags;
  if (combined_pvp != TileFlag::None) {
    next_flags = (next_flags & ~kExclusivePvpZoneFlags) |
                 resolveExclusivePvpFlag(combined_pvp);
  }
  bool changed = false;
  if (next_flags != flags_) {
    flags_ = next_flags;
    changed = true;
  }
  if (unknown != 0 || (extra_ && extra_->opaque_data)) {
    auto &ex = ensureExtra();
    if (!ex.opaque_data) {
      ex.opaque_data = std::make_unique<InvalidZoneState>();
    }
    const uint32_t next_raw =
        ex.opaque_data->rawMapFlags | static_cast<uint32_t>(flags_) | raw_flags;
    const uint32_t next_unknown = ex.opaque_data->unknownMapFlags | unknown;
    if (next_raw != ex.opaque_data->rawMapFlags ||
        next_unknown != ex.opaque_data->unknownMapFlags) {
      ex.opaque_data->rawMapFlags = next_raw;
      ex.opaque_data->unknownMapFlags = next_unknown;
      changed = true;
    }
  }
  if (changed) {
    markDirty();
  }
}

void Tile::orUnknownMapFlags(uint32_t bits) {
  if (bits == 0) {
    return;
  }
  auto &ex = ensureExtra();
  if (!ex.opaque_data) {
    ex.opaque_data = std::make_unique<InvalidZoneState>();
  }
  const uint32_t next_unknown = ex.opaque_data->unknownMapFlags | bits;
  const uint32_t next_raw =
      ex.opaque_data->rawMapFlags | static_cast<uint32_t>(flags_) | bits;
  if (next_unknown != ex.opaque_data->unknownMapFlags ||
      next_raw != ex.opaque_data->rawMapFlags) {
    ex.opaque_data->unknownMapFlags = next_unknown;
    ex.opaque_data->rawMapFlags = next_raw;
    markDirty();
  }
}

std::unique_ptr<Tile> Tile::clone() const {
  auto tile = std::make_unique<Tile>(position_);
  if (has_ground_) {
    tile->ground_ = ground_;
    tile->has_ground_ = true;
  }
  if (!items_.empty()) {
    tile->items_.reserve(items_.size());
    for (const auto &item : items_) {
      tile->items_.push_back(item->clone());
    }
  }
  tile->flags_ = flags_;
  tile->house_id_ = house_id_;
  tile->optional_border_ = optional_border_;

  if (extra_) {
    auto &dst = tile->ensureExtra();
    dst.ground_brush_id = extra_->ground_brush_id;
    dst.optional_border_brush_id = extra_->optional_border_brush_id;
    dst.spawn_brush_id = extra_->spawn_brush_id;
    dst.creature_brush_id = extra_->creature_brush_id;
    dst.house_brush_id = extra_->house_brush_id;
    dst.house_exit_brush_id = extra_->house_exit_brush_id;
    dst.house_exit_ids = extra_->house_exit_ids;
    dst.waypoint_brush_id = extra_->waypoint_brush_id;
    dst.protection_zone_brush_id = extra_->protection_zone_brush_id;
    dst.no_pvp_brush_id = extra_->no_pvp_brush_id;
    dst.no_logout_brush_id = extra_->no_logout_brush_id;
    dst.pvp_zone_brush_id = extra_->pvp_zone_brush_id;
    dst.refresh_brush_id = extra_->refresh_brush_id;
    if (extra_->spawn) dst.spawn = std::make_unique<Spawn>(*extra_->spawn);
    if (extra_->creature) dst.creature = std::make_unique<Creature>(*extra_->creature);
    if (extra_->opaque_data) dst.opaque_data = std::make_unique<InvalidZoneState>(*extra_->opaque_data);
  }
  tile->refreshCachedPodiumCount();
  return tile;
}

bool Tile::hasSameState(const Tile *other) const {
  if (!other)
    return false;
  if (this == other)
    return true;

  if (position_ != other->position_ || flags_ != other->flags_ ||
      house_id_ != other->house_id_ ||
      optional_border_ != other->optional_border_ ||
      getGroundBrushId() != other->getGroundBrushId() ||
      getOptionalBorderBrushId() != other->getOptionalBorderBrushId() ||
      getSpawnBrushId() != other->getSpawnBrushId() ||
      getCreatureBrushId() != other->getCreatureBrushId() ||
      getHouseBrushId() != other->getHouseBrushId() ||
      getHouseExitBrushId() != other->getHouseExitBrushId() ||
      getHouseExitIds() != other->getHouseExitIds() ||
      getWaypointBrushId() != other->getWaypointBrushId() ||
      getZoneBrushId(TileFlag::ProtectionZone) !=
          other->getZoneBrushId(TileFlag::ProtectionZone) ||
      getZoneBrushId(TileFlag::NoPvp) != other->getZoneBrushId(TileFlag::NoPvp) ||
      getZoneBrushId(TileFlag::NoLogout) !=
          other->getZoneBrushId(TileFlag::NoLogout) ||
      getZoneBrushId(TileFlag::PvpZone) !=
          other->getZoneBrushId(TileFlag::PvpZone) ||
      getZoneBrushId(TileFlag::Refresh) !=
          other->getZoneBrushId(TileFlag::Refresh)) {
    return false;
  }

  if (has_ground_ || other->has_ground_) {
    if (!has_ground_ || !other->has_ground_)
      return false;
    if (!ground_.hasSameState(&other->ground_))
      return false;
  }

  if (items_.size() != other->items_.size())
    return false;
  for (size_t i = 0; i < items_.size(); ++i) {
    if (!items_[i]->hasSameState(other->items_[i].get()))
      return false;
  }

  const InvalidZoneState *op1 = getOpaqueData();
  const InvalidZoneState *op2 = other->getOpaqueData();
  const bool has_op1 = op1 && op1->hasContent();
  const bool has_op2 = op2 && op2->hasContent();
  if (has_op1 != has_op2) {
    return false;
  }
  if (has_op1 && !(*op1 == *op2)) {
    return false;
  }

  const Spawn *s1 = getSpawn();
  const Spawn *s2 = other->getSpawn();
  if (s1 || s2) {
    if (!s1 || !s2 || s1->radius != s2->radius || s1->kinds != s2->kinds ||
        s1->npc_radius != s2->npc_radius)
      return false;
  }

  const Creature *c1 = getCreature();
  const Creature *c2 = other->getCreature();
  if (c1 || c2) {
    if (!c1 || !c2)
      return false;
    if (c1->name != c2->name || c1->spawn_time != c2->spawn_time ||
        c1->direction != c2->direction || c1->is_npc != c2->is_npc ||
        c1->weight != c2->weight || c1->alternatives != c2->alternatives) {
      return false;
    }
    const auto &o1 = c1->outfit;
    const auto &o2 = c2->outfit;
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
  if (has_ground_) {
    const ItemType *type = ground_.getType();
    if (type && type->hookSouth()) return true;
  }
  for (const auto &item : items_) {
    const ItemType *type = item->getType();
    if (type && type->hookSouth()) return true;
  }
  return false;
}

bool Tile::hasHookEast() const {
  if (has_ground_) {
    const ItemType *type = ground_.getType();
    if (type && type->hookEast()) return true;
  }
  for (const auto &item : items_) {
    const ItemType *type = item->getType();
    if (type && type->hookEast()) return true;
  }
  return false;
}

void Tile::setSpawn(std::unique_ptr<Spawn> spawn) {
  const bool had_spawn = hasSpawn();
  const bool has_spawn = (spawn != nullptr);
  if (has_spawn) {
    if (needsEntityStamp(spawn->getInstanceId())) {
      spawn->setInstanceId(allocateEntityInstanceId());
    }
    ensureExtra().spawn = std::move(spawn);
  } else if (extra_) {
    extra_->spawn.reset();
    extra_->spawn_brush_id = Core::InvalidBrushId;
  }

  if (parent_chunk_) {
    parent_chunk_->invalidateSpawns();
    if (had_spawn && !has_spawn) {
      parent_chunk_->updateSpawnCount(-1);
    } else if (!had_spawn && has_spawn) {
      parent_chunk_->updateSpawnCount(1);
    }
    parent_chunk_->setDirty(true);
  }
}

std::unique_ptr<Spawn> Tile::removeSpawn() {
  if (!extra_ || !extra_->spawn) {
    if (extra_) {
      extra_->spawn_brush_id = Core::InvalidBrushId;
    }
    return nullptr;
  }
  if (parent_chunk_) {
    parent_chunk_->invalidateSpawns();
    parent_chunk_->updateSpawnCount(-1);
    parent_chunk_->setDirty(true);
  }
  extra_->spawn_brush_id = Core::InvalidBrushId;
  return std::move(extra_->spawn);
}

void Tile::setCreature(std::unique_ptr<Creature> creature) {
  const bool had_creature = hasCreature();
  const bool has_creature = (creature != nullptr);
  if (has_creature) {
    if (needsEntityStamp(creature->getInstanceId())) {
      creature->setInstanceId(allocateEntityInstanceId());
    }
    ensureExtra().creature = std::move(creature);
  } else if (extra_) {
    extra_->creature.reset();
    extra_->creature_brush_id = Core::InvalidBrushId;
  }

  if (parent_chunk_) {
    if (had_creature && !has_creature) {
      parent_chunk_->updateCreatureCount(-1);
    } else if (!had_creature && has_creature) {
      parent_chunk_->updateCreatureCount(1);
    }
    parent_chunk_->setDirty(true);
  }
}

std::unique_ptr<Creature> Tile::removeCreature() {
  if (!extra_ || !extra_->creature) {
    return nullptr;
  }
  if (parent_chunk_) {
    parent_chunk_->updateCreatureCount(-1);
    parent_chunk_->setDirty(true);
  }
  extra_->creature_brush_id = Core::InvalidBrushId;
  return std::move(extra_->creature);
}

} // namespace Domain
} // namespace MapEditor
