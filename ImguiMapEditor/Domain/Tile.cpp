#include "Tile.h"
#include "ChunkedMap.h" // Needed for Chunk definition
#include "ItemType.h"
#include "OpaqueTileData.h"
#include <algorithm>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Domain {

TileExtraData::TileExtraData() = default;
TileExtraData::~TileExtraData() = default;
TileExtraData::TileExtraData(TileExtraData &&) noexcept = default;
TileExtraData &TileExtraData::operator=(TileExtraData &&) noexcept = default;

Tile::Tile(const Position &pos) : position_(pos) {}
Tile::~Tile() = default;

TileExtraData &Tile::ensureExtra() {
  if (!extra_) {
    extra_ = std::make_unique<TileExtraData>();
  }
  return *extra_;
}

void Tile::setGroundBrushId(Brushes::BrushId brushId) {
  if (brushId != Brushes::InvalidBrushId) ensureExtra().ground_brush_id = brushId;
  else if (extra_) extra_->ground_brush_id = Brushes::InvalidBrushId;
}

void Tile::setOptionalBorderBrushId(Brushes::BrushId brushId) {
  if (brushId != Brushes::InvalidBrushId) ensureExtra().optional_border_brush_id = brushId;
  else if (extra_) extra_->optional_border_brush_id = Brushes::InvalidBrushId;
}

void Tile::setSpawnBrushId(Brushes::BrushId brushId) {
  if (brushId != Brushes::InvalidBrushId) ensureExtra().spawn_brush_id = brushId;
  else if (extra_) extra_->spawn_brush_id = Brushes::InvalidBrushId;
}

void Tile::setCreatureBrushId(Brushes::BrushId brushId) {
  if (brushId != Brushes::InvalidBrushId) ensureExtra().creature_brush_id = brushId;
  else if (extra_) extra_->creature_brush_id = Brushes::InvalidBrushId;
}

void Tile::setHouseBrushId(Brushes::BrushId brushId) {
  if (brushId != Brushes::InvalidBrushId) ensureExtra().house_brush_id = brushId;
  else if (extra_) extra_->house_brush_id = Brushes::InvalidBrushId;
}

void Tile::setHouseExitBrushId(Brushes::BrushId brushId) {
  if (brushId != Brushes::InvalidBrushId) ensureExtra().house_exit_brush_id = brushId;
  else if (extra_) extra_->house_exit_brush_id = Brushes::InvalidBrushId;
}

void Tile::setHouseExitHouseId(uint32_t houseId) {
  if (houseId != 0) ensureExtra().house_exit_house_id = houseId;
  else if (extra_) extra_->house_exit_house_id = 0;
}

void Tile::setWaypointBrushId(Brushes::BrushId brushId) {
  if (brushId != Brushes::InvalidBrushId) ensureExtra().waypoint_brush_id = brushId;
  else if (extra_) extra_->waypoint_brush_id = Brushes::InvalidBrushId;
}

Brushes::BrushId Tile::getZoneBrushId(TileFlag flag) const {
  if (!extra_) {
    return Brushes::InvalidBrushId;
  }
  switch (flag) {
  case TileFlag::ProtectionZone:
    return extra_->protection_zone_brush_id;
  case TileFlag::NoPvp:
    return extra_->no_pvp_brush_id;
  case TileFlag::NoLogout:
    return extra_->no_logout_brush_id;
  case TileFlag::PvpZone:
    return extra_->pvp_zone_brush_id;
  case TileFlag::Refresh:
    return extra_->refresh_brush_id;
  case TileFlag::None:
  case TileFlag::Deprecated:
    return Brushes::InvalidBrushId;
  }
  return Brushes::InvalidBrushId;
}

void Tile::setZoneBrushId(TileFlag flag, Brushes::BrushId brushId) {
  if (brushId == Brushes::InvalidBrushId && !extra_) {
    return;
  }
  TileExtraData &ex = ensureExtra();
  switch (flag) {
  case TileFlag::ProtectionZone:
    ex.protection_zone_brush_id = brushId;
    break;
  case TileFlag::NoPvp:
    ex.no_pvp_brush_id = brushId;
    break;
  case TileFlag::NoLogout:
    ex.no_logout_brush_id = brushId;
    break;
  case TileFlag::PvpZone:
    ex.pvp_zone_brush_id = brushId;
    break;
  case TileFlag::Refresh:
    ex.refresh_brush_id = brushId;
    break;
  case TileFlag::None:
  case TileFlag::Deprecated:
    break;
  }
}

void Tile::setOpaqueData(std::unique_ptr<InvalidZoneState> data) {
  if (data) {
    ensureExtra().opaque_data = std::move(data);
  } else if (extra_) {
    extra_->opaque_data.reset();
  }
}

void Tile::setGround(std::unique_ptr<Item> item) {
  if (item) {
    ground_ = std::move(*item);
    has_ground_ = true;
  } else {
    ground_ = Item();
    has_ground_ = false;
  }
  const Brushes::BrushId bid =
      has_ground_ ? ground_.getOwnerBrushId() : Brushes::InvalidBrushId;
  setGroundBrushId(bid);
  markDirty();
}

void Tile::emplaceGround(uint32_t server_id, const ItemType *type,
                         uint16_t subtype, bool mark_dirty) {
  ground_ = Item(server_id, subtype);
  if (type) {
    ground_.setType(type);
    ground_.setClientId(type->client_id);
  }
  has_ground_ = true;
  if (mark_dirty) markDirty();
}

std::unique_ptr<Item> Tile::removeGround() {
  if (extra_) extra_->ground_brush_id = Brushes::InvalidBrushId;
  std::unique_ptr<Item> out;
  if (has_ground_) {
    out = std::make_unique<Item>(std::move(ground_));
    ground_ = Item();
    has_ground_ = false;
  }
  markDirty();
  return out;
}

const Item *Tile::getItem(size_t index) const {
  return (index < items_.size()) ? items_[index].get() : nullptr;
}

Item *Tile::getItem(size_t index) {
  return (index < items_.size()) ? items_[index].get() : nullptr;
}

void Tile::addItem(std::unique_ptr<Item> item) {
  if (!item)
    return;

  const ItemType *type = item->getType();
  const bool is_ground = type && type->isGround();

  if (is_ground) {
    ground_ = std::move(*item);
    has_ground_ = true;
  } else if (type && type->isOnBottom()) {
    auto it = items_.begin();
    while (it != items_.end()) {
      const ItemType *it_type = (*it)->getType();
      if (!it_type || !it_type->isOnBottom()) {
        break;
      }
      if (type->alwaysOnTopOrder() < it_type->alwaysOnTopOrder()) {
        break;
      }
      ++it;
    }
    items_.insert(it, std::move(item));
  } else if (!type) {
    items_.insert(items_.begin(), std::move(item));
  } else {
    items_.push_back(std::move(item));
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
  items_.push_back(std::move(item));
  markDirty();
}

void Tile::removeFlag(TileFlag flag) {
  const TileFlag next = static_cast<TileFlag>(static_cast<uint16_t>(flags_) &
                                              ~static_cast<uint16_t>(flag));
  if (next != flags_) { flags_ = next; markDirty(); }
}

void Tile::addZoneId(uint16_t zone_id) {
  auto &zids = ensureExtra().zone_ids;
  if (std::find(zids.begin(), zids.end(), zone_id) == zids.end()) {
    zids.push_back(zone_id);
    markDirty();
  }
}

void Tile::removeZoneId(uint16_t zone_id) {
  if (!extra_)
    return;
  if (std::erase(extra_->zone_ids, zone_id) > 0) {
    markDirty();
  }
}

bool Tile::hasZoneId(uint16_t zone_id) const {
  if (!extra_)
    return false;
  const auto &zids = extra_->zone_ids;
  return std::find(zids.begin(), zids.end(), zone_id) != zids.end();
}

const std::vector<uint16_t> &Tile::getZoneIds() const {
  static const std::vector<uint16_t> empty;
  return extra_ ? extra_->zone_ids : empty;
}

void Tile::clearZoneIds() {
  if (extra_ && !extra_->zone_ids.empty()) {
    extra_->zone_ids.clear();
    markDirty();
  }
}

void Tile::markDirty() {
  if (parent_chunk_) {
    parent_chunk_->setDirty(true);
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
    dst.house_exit_house_id = extra_->house_exit_house_id;
    dst.waypoint_brush_id = extra_->waypoint_brush_id;
    dst.protection_zone_brush_id = extra_->protection_zone_brush_id;
    dst.no_pvp_brush_id = extra_->no_pvp_brush_id;
    dst.no_logout_brush_id = extra_->no_logout_brush_id;
    dst.pvp_zone_brush_id = extra_->pvp_zone_brush_id;
    dst.refresh_brush_id = extra_->refresh_brush_id;
    dst.zone_ids = extra_->zone_ids;
    if (extra_->spawn) dst.spawn = std::make_unique<Spawn>(*extra_->spawn);
    if (extra_->creature) dst.creature = std::make_unique<Creature>(*extra_->creature);
    if (extra_->opaque_data) dst.opaque_data = std::make_unique<InvalidZoneState>(*extra_->opaque_data);
  }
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
      getZoneIds() != other->getZoneIds() ||
      getGroundBrushId() != other->getGroundBrushId() ||
      getOptionalBorderBrushId() != other->getOptionalBorderBrushId() ||
      getSpawnBrushId() != other->getSpawnBrushId() ||
      getCreatureBrushId() != other->getCreatureBrushId() ||
      getHouseBrushId() != other->getHouseBrushId() ||
      getHouseExitBrushId() != other->getHouseExitBrushId() ||
      getHouseExitHouseId() != other->getHouseExitHouseId() ||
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

  const Spawn *s1 = getSpawn();
  const Spawn *s2 = other->getSpawn();
  if (s1 || s2) {
    if (!s1 || !s2 || s1->radius != s2->radius)
      return false;
  }

  const Creature *c1 = getCreature();
  const Creature *c2 = other->getCreature();
  if (c1 || c2) {
    if (!c1 || !c2)
      return false;
    if (c1->name != c2->name || c1->spawn_time != c2->spawn_time ||
        c1->direction != c2->direction || c1->is_npc != c2->is_npc) {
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
    ensureExtra().spawn = std::move(spawn);
  } else if (extra_) {
    extra_->spawn.reset();
    extra_->spawn_brush_id = Brushes::InvalidBrushId;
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
      extra_->spawn_brush_id = Brushes::InvalidBrushId;
    }
    return nullptr;
  }
  if (parent_chunk_) {
    parent_chunk_->invalidateSpawns();
    parent_chunk_->updateSpawnCount(-1);
    parent_chunk_->setDirty(true);
  }
  extra_->spawn_brush_id = Brushes::InvalidBrushId;
  return std::move(extra_->spawn);
}

void Tile::setCreature(std::unique_ptr<Creature> creature) {
  const bool had_creature = hasCreature();
  const bool has_creature = (creature != nullptr);
  if (has_creature) {
    ensureExtra().creature = std::move(creature);
  } else if (extra_) {
    extra_->creature.reset();
    extra_->creature_brush_id = Brushes::InvalidBrushId;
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
  extra_->creature_brush_id = Brushes::InvalidBrushId;
  return std::move(extra_->creature);
}

} // namespace Domain
} // namespace MapEditor
