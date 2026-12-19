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
  if (zone_id == 0) {
    return;
  }
  auto &zids = ensureExtra().zone_ids;
  auto it = std::lower_bound(zids.begin(), zids.end(), zone_id);
  if (it == zids.end() || *it != zone_id) {
    if (zids.size() >= 65535u) {
      return;
    }
    zids.insert(it, zone_id);
    markDirty();
  }
}

void Tile::removeZoneId(uint16_t zone_id) {
  if (!extra_)
    return;
  auto &zids = extra_->zone_ids;
  auto it = std::lower_bound(zids.begin(), zids.end(), zone_id);
  if (it != zids.end() && *it == zone_id) {
    zids.erase(it);
    markDirty();
  }
}

bool Tile::hasZoneId(uint16_t zone_id) const {
  if (!extra_ || zone_id == 0)
    return false;
  const auto &zids = extra_->zone_ids;
  return std::binary_search(zids.begin(), zids.end(), zone_id);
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

} // namespace Domain
} // namespace MapEditor
