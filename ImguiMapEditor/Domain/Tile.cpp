#include "Tile.h"
#include "ChunkedMap.h" // Needed for Chunk definition
#include "ItemType.h"
#include "OpaqueTileData.h"
#include <algorithm>
#include <limits>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor {
namespace Domain {

#if !defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL == 0
static_assert(sizeof(Domain::Tile) <= 120,
              "Domain::Tile must remain <= 120 bytes to keep large maps compact");
#endif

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

void Tile::stampItemTree(Item &item) {
  if (needsEntityStamp(item.getInstanceId())) {
    item.setInstanceId(allocateEntityInstanceId());
  }
  if (!item.isContainer()) {
    return;
  }
  for (const auto &child : item.getContainerItems()) {
    if (child) {
      stampItemTree(*child);
    }
  }
}

void Tile::assignEntityEpoch(uint32_t epoch) {
  next_entity_token_ = (static_cast<uint64_t>(epoch) << 32) | 1ULL;
  if (has_ground_) {
    stampItemTree(ground_);
  }
  for (auto &item : items_) {
    if (item) {
      stampItemTree(*item);
    }
  }
  if (extra_) {
    if (extra_->spawn && needsEntityStamp(extra_->spawn->getInstanceId())) {
      extra_->spawn->setInstanceId(allocateEntityInstanceId());
    }
    if (extra_->monster &&
        needsEntityStamp(extra_->monster->getInstanceId())) {
      extra_->monster->setInstanceId(allocateEntityInstanceId());
    }
    if (extra_->npc && needsEntityStamp(extra_->npc->getInstanceId())) {
      extra_->npc->setInstanceId(allocateEntityInstanceId());
    }
  }
}

void Tile::setGroundBrushId(Core::BrushId brushId) {
  if (brushId != Core::InvalidBrushId) ensureExtra().ground_brush_id = brushId;
  else if (extra_) extra_->ground_brush_id = Core::InvalidBrushId;
}

void Tile::setOptionalBorderBrushId(Core::BrushId brushId) {
  if (brushId != Core::InvalidBrushId) ensureExtra().optional_border_brush_id = brushId;
  else if (extra_) extra_->optional_border_brush_id = Core::InvalidBrushId;
}

void Tile::setSpawnBrushId(Core::BrushId brushId) {
  if (brushId != Core::InvalidBrushId) ensureExtra().spawn_brush_id = brushId;
  else if (extra_) extra_->spawn_brush_id = Core::InvalidBrushId;
}

void Tile::setNpcSpawnBrushId(Core::BrushId brushId) {
  if (brushId != Core::InvalidBrushId) {
    ensureExtra().npc_spawn_brush_id = brushId;
  } else if (extra_) {
    extra_->npc_spawn_brush_id = Core::InvalidBrushId;
  }
}

void Tile::setCreatureBrushId(Core::BrushId brushId) {
  if (extra_ && !extra_->monster && extra_->npc) {
    setCreatureBrushId(true, brushId);
    return;
  }
  setCreatureBrushId(false, brushId);
}

void Tile::setCreatureBrushId(bool is_npc, Core::BrushId brushId) {
  if (brushId != Core::InvalidBrushId) {
    auto &ex = ensureExtra();
    if (is_npc) ex.npc_brush_id = brushId;
    else ex.creature_brush_id = brushId;
  } else if (extra_) {
    if (is_npc) extra_->npc_brush_id = Core::InvalidBrushId;
    else extra_->creature_brush_id = Core::InvalidBrushId;
  }
}

void Tile::setHouseBrushId(Core::BrushId brushId) {
  if (brushId != Core::InvalidBrushId) ensureExtra().house_brush_id = brushId;
  else if (extra_) extra_->house_brush_id = Core::InvalidBrushId;
}

void Tile::setHouseExitBrushId(Core::BrushId brushId) {
  if (brushId != Core::InvalidBrushId) ensureExtra().house_exit_brush_id = brushId;
  else if (extra_) extra_->house_exit_brush_id = Core::InvalidBrushId;
}

bool Tile::isBlocking() const noexcept {
  if (!has_ground_) {
    return true;
  }
  if (const ItemType *type = ground_.getType(); type && type->isBlocking()) {
    return true;
  }
  for (const auto &item : items_) {
    if (item) {
      if (const ItemType *type = item->getType(); type && type->isBlocking()) {
        return true;
      }
    }
  }
  return false;
}

bool Tile::isHouseExit() const noexcept {
  return extra_ && !extra_->house_exit_ids.empty();
}

bool Tile::hasHouseExit(uint32_t houseId) const noexcept {
  if (!extra_ || houseId == 0) {
    return false;
  }
  return std::find(extra_->house_exit_ids.begin(),
                   extra_->house_exit_ids.end(),
                   houseId) != extra_->house_exit_ids.end();
}

const std::vector<uint32_t> &Tile::getHouseExitIds() const noexcept {
  static const std::vector<uint32_t> kEmpty;
  return extra_ ? extra_->house_exit_ids : kEmpty;
}

bool Tile::addHouseExitId(uint32_t houseId) {
  if (houseId == 0) {
    return false;
  }
  auto &ids = ensureExtra().house_exit_ids;
  if (std::find(ids.begin(), ids.end(), houseId) != ids.end()) {
    return false;
  }
  ids.push_back(houseId);
  markDirty();
  return true;
}

bool Tile::removeHouseExitId(uint32_t houseId) {
  if (!extra_ || houseId == 0) {
    return false;
  }
  auto &ids = extra_->house_exit_ids;
  const size_t erased = std::erase(ids, houseId);
  if (erased == 0) {
    return false;
  }
  if (ids.empty()) {
    extra_->house_exit_brush_id = Core::InvalidBrushId;
  }
  markDirty();
  return true;
}

void Tile::clearHouseExitIds() {
  if (!extra_ || extra_->house_exit_ids.empty()) {
    return;
  }
  extra_->house_exit_ids.clear();
  extra_->house_exit_brush_id = Core::InvalidBrushId;
  markDirty();
}

uint32_t Tile::getHouseExitHouseId() const noexcept {
  return (extra_ && !extra_->house_exit_ids.empty())
             ? extra_->house_exit_ids.front()
             : 0u;
}

void Tile::setHouseExitHouseId(uint32_t houseId) {
  if (houseId == 0) {
    clearHouseExitIds();
    return;
  }
  auto &ids = ensureExtra().house_exit_ids;
  if (ids.size() == 1 && ids.front() == houseId) {
    return;
  }
  ids.clear();
  ids.push_back(houseId);
  markDirty();
}

void Tile::setWaypointBrushId(Core::BrushId brushId) {
  if (brushId != Core::InvalidBrushId) ensureExtra().waypoint_brush_id = brushId;
  else if (extra_) extra_->waypoint_brush_id = Core::InvalidBrushId;
}

Core::BrushId Tile::getZoneBrushId(TileFlag flag) const {
  if (!extra_) {
    return Core::InvalidBrushId;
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
    return Core::InvalidBrushId;
  }
  return Core::InvalidBrushId;
}

void Tile::setZoneBrushId(TileFlag flag, Core::BrushId brushId) {
  if (brushId == Core::InvalidBrushId && !extra_) {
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
    stampItemTree(ground_);
  } else {
    ground_ = Item();
    has_ground_ = false;
  }
  const Core::BrushId bid =
      has_ground_ ? ground_.getOwnerBrushId() : Core::InvalidBrushId;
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
  stampItemTree(ground_);
  setGroundBrushId(ground_.getOwnerBrushId());
  if (mark_dirty) markDirty();
  else syncPodiumCountToChunk();
}

std::unique_ptr<Item> Tile::removeGround() {
  if (extra_) extra_->ground_brush_id = Core::InvalidBrushId;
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
  if (type && type->isGround()) {
    ground_ = std::move(*item);
    has_ground_ = true;
    stampItemTree(ground_);
    setGroundBrushId(ground_.getOwnerBrushId());
    markDirty();
    return;
  }

  addStackedItem(std::move(item));
}

void Tile::addStackedItem(std::unique_ptr<Item> item) {
  if (!item)
    return;

  stampItemTree(*item);
  const ItemType *type = item->getType();
  if (type && type->isOnTop()) {
    // Order 3 (OnTop) always sits at the tail after Common items.
    items_.push_back(std::move(item));
  } else if (type && type->isOnBottom()) {
    // Orders 1..2 (AlwaysOnBottom): FIFO within equal order.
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
    // Common (order 0): insert after AlwaysOnBottom and before first OnTop
    // so Tile::items_ preserves strict [Order1 | Order2 | Common | OnTop].
    auto it = items_.begin();
    while (it != items_.end()) {
      const ItemType *it_type = (*it)->getType();
      if (it_type && it_type->isOnTop()) {
        break;
      }
      ++it;
    }
    items_.insert(it, std::move(item));
  }
  markDirty();
}

size_t Tile::repositionItemIfTierChanged(size_t index) {
  if (index >= items_.size() || !items_[index]) {
    return index;
  }
  const int bucket = itemStackBucket(items_[index]->getType());
  const bool left_ok =
      (index == 0u) ||
      (itemStackBucket(items_[index - 1u]->getType()) <= bucket);
  const bool right_ok =
      (index + 1u >= items_.size()) ||
      (bucket <= itemStackBucket(items_[index + 1u]->getType()));
  if (left_ok && right_ok) {
    return index;
  }

  std::unique_ptr<Item> moving = std::move(items_[index]);
  items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(index));
  auto it = items_.begin();
  while (it != items_.end() && itemStackBucket((*it)->getType()) <= bucket) {
    ++it;
  }
  const size_t new_index = static_cast<size_t>(it - items_.begin());
  items_.insert(it, std::move(moving));
  markDirty();
  return new_index;
}

void Tile::addBorderItem(std::unique_ptr<Item> item) {
  if (!item)
    return;

  stampItemTree(*item);
  const ItemType *type = item->getType();
  if (type && type->isOnTop()) {
    auto it = items_.begin();
    while (it != items_.end()) {
      const ItemType *it_type = (*it)->getType();
      if (it_type && it_type->isOnTop()) {
        break;
      }
      ++it;
    }
    items_.insert(it, std::move(item));
    markDirty();
    return;
  }
  const bool on_bottom = type && type->isOnBottom();
  const int8_t order = on_bottom ? type->alwaysOnTopOrder() : 0;
  auto it = items_.begin();
  while (it != items_.end()) {
    const ItemType *it_type = (*it)->getType();
    if (!it_type || it_type->isOnTop() || !it_type->isOnBottom()) {
      break;
    }
    if (on_bottom && it_type->alwaysOnTopOrder() >= order) {
      break;
    }
    ++it;
  }
  items_.insert(it, std::move(item));
  markDirty();
}

void Tile::insertAfterMaintainingTier(size_t anchor_index,
                                      std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }
  if (anchor_index < items_.size() && items_[anchor_index]) {
    const ItemType *anchor_type = items_[anchor_index]->getType();
    const ItemType *item_type = item->getType();
    if (itemStackBucket(anchor_type) == itemStackBucket(item_type) &&
        (!item_type || !item_type->isOnBottom() ||
         (anchor_type && anchor_type->isOnBottom() &&
          item_type->alwaysOnTopOrder() == anchor_type->alwaysOnTopOrder()))) {
      insertItem(anchor_index + 1u, std::move(item));
      return;
    }
  }
  addStackedItem(std::move(item));
}

void Tile::insertItem(size_t index, std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }
  stampItemTree(*item);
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
  stampItemTree(*item);
  items_.push_back(std::move(item));
  markDirty();
}

Item *Tile::addContainerItem(Item &container, std::unique_ptr<Item> child) {
  if (!child) {
    return nullptr;
  }
  stampItemTree(*child);
  Item *raw = child.get();
  container.addContainerItem(std::move(child));
  markDirty();
  return raw;
}

void Tile::addFlag(TileFlag flag) {
  TileFlag next = flags_ | (flag & ~kExclusivePvpZoneFlags);
  const TileFlag incoming_pvp = flag & kExclusivePvpZoneFlags;
  if (incoming_pvp != TileFlag::None) {
    next = (next & ~kExclusivePvpZoneFlags) |
           resolveExclusivePvpFlag(incoming_pvp);
  }
  if (next != flags_) {
    flags_ = next;
    markDirty();
  }
}

void Tile::removeFlag(TileFlag flag) {
  const TileFlag next = flags_ & ~flag;
  if (next != flags_) { flags_ = next; markDirty(); }
}

uint16_t Tile::countPodiumOutfits() const noexcept {
  uint16_t count = 0;
  if (has_ground_ && ground_.hasPodiumOutfit()) {
    ++count;
  }
  for (const auto &item : items_) {
    if (item && item->hasPodiumOutfit() &&
        count < std::numeric_limits<uint16_t>::max()) {
      ++count;
    }
  }
  return count;
}

void Tile::refreshCachedPodiumCount() noexcept {
  cached_podium_count_ = countPodiumOutfits();
}

void Tile::syncPodiumCountToChunk() noexcept {
  const uint16_t actual = countPodiumOutfits();
  if (actual != cached_podium_count_) {
    const int32_t delta = static_cast<int32_t>(actual) -
                          static_cast<int32_t>(cached_podium_count_);
    cached_podium_count_ = actual;
    if (parent_chunk_) {
      parent_chunk_->updatePodiumCount(delta);
    }
  }
}

void Tile::markDirty() {
  syncPodiumCountToChunk();
  if (parent_chunk_) {
    parent_chunk_->setDirty(true);
  }
}

} // namespace Domain
} // namespace MapEditor
