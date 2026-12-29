#include "Tile.h"
#include "ChunkedMap.h" // Needed for Chunk definition
#include "ItemType.h"
#include "OpaqueTileData.h"
#include <memory>
#include <utility>

namespace MapEditor {
namespace Domain {

#if !defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL == 0
static_assert(sizeof(Domain::Tile) <= 120,
              "Domain::Tile must remain <= 120 bytes to keep large maps compact");
#endif

namespace {

constexpr uint32_t kKnownMapFlagsMask =
    static_cast<uint32_t>(TileFlag::ProtectionZone) |
    static_cast<uint32_t>(TileFlag::Deprecated) |
    static_cast<uint32_t>(TileFlag::NoPvp) |
    static_cast<uint32_t>(TileFlag::NoLogout) |
    static_cast<uint32_t>(TileFlag::PvpZone) |
    static_cast<uint32_t>(TileFlag::Refresh);

} // namespace

Tile::Tile(const Position &pos) : position_(pos) {}
Tile::~Tile() = default;

TileExtraData &Tile::ensureExtra() {
  if (!extra_) {
    extra_ = std::make_unique<TileExtraData>();
  }
  return *extra_;
}

void Tile::setExtraBrushId(Core::BrushId TileExtraData::*field,
                           Core::BrushId brush_id) {
  if (brush_id != Core::InvalidBrushId) {
    ensureExtra().*field = brush_id;
  } else if (extra_) {
    extra_.get()->*field = Core::InvalidBrushId;
  }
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
  stack_.forEachMutable([this](Item &item) { stampItemTree(item); });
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

// ========== Ground & Stacked Items ==========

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
  if (mark_dirty) {
    markDirty();
  } else {
    syncPodiumCountToChunk();
  }
}

std::unique_ptr<Item> Tile::removeGround() {
  if (extra_) {
    extra_->ground_brush_id = Core::InvalidBrushId;
  }
  std::unique_ptr<Item> out;
  if (has_ground_) {
    out = std::make_unique<Item>(std::move(ground_));
    ground_ = Item();
    has_ground_ = false;
  }
  markDirty();
  return out;
}

void Tile::addItem(std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }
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
  if (!item) {
    return;
  }
  stampItemTree(*item);
  stack_.addStacked(std::move(item));
  markDirty();
}

size_t Tile::repositionItemIfTierChanged(size_t index) {
  const StackRepositionResult res = stack_.repositionIfTierChanged(index);
  if (res.moved) {
    markDirty();
  }
  return res.index;
}

void Tile::addBorderItem(std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }
  stampItemTree(*item);
  stack_.addBorder(std::move(item));
  markDirty();
}

void Tile::insertAfterMaintainingTier(size_t anchor_index,
                                      std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }
  stampItemTree(*item);
  stack_.insertAfterMaintainingTier(anchor_index, std::move(item));
  markDirty();
}

void Tile::insertItem(size_t index, std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }
  stampItemTree(*item);
  stack_.insert(index, std::move(item));
  markDirty();
}

std::unique_ptr<Item> Tile::removeItem(size_t index) {
  if (index >= stack_.size()) {
    return nullptr;
  }
  auto item = stack_.remove(index);
  markDirty();
  return item;
}

void Tile::clearItems() {
  stack_.clear();
  markDirty();
}

void Tile::addItemDirect(std::unique_ptr<Item> item) {
  if (!item) {
    return;
  }
  stampItemTree(*item);
  stack_.pushBackDirect(std::move(item));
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

// ========== Content, Blocking & Flags ==========

bool Tile::hasOtbmContent() const noexcept {
  if (has_ground_ || !stack_.empty()) {
    return true;
  }
  if (flags_ != TileFlag::None || house_id_ != 0) {
    return true;
  }
  return extra_ && extra_->hasOpaqueContent();
}

bool Tile::hasSerializableContent() const noexcept {
  return hasOtbmContent() || (extra_ && extra_->hasSerializableEntities());
}

bool Tile::isBlocking() const noexcept {
  if (!has_ground_) {
    return true;
  }
  if (const ItemType *type = ground_.getType(); type && type->isBlocking()) {
    return true;
  }
  return stack_.hasBlockingItem();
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
  if (unknown != 0 || hasOpaqueData()) {
    if (ensureExtra().mergeOpaqueMapFlags(static_cast<uint32_t>(flags_),
                                          raw_flags, unknown)) {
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
  if (ensureExtra().mergeOpaqueMapFlags(static_cast<uint32_t>(flags_), bits,
                                        bits)) {
    markDirty();
  }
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
  if (next != flags_) {
    flags_ = next;
    markDirty();
  }
}

// ========== Podium & Dirty Sync ==========

uint16_t Tile::countPodiumOutfits() const noexcept {
  const uint16_t ground_podium =
      (has_ground_ && ground_.hasPodiumOutfit()) ? 1u : 0u;
  return stack_.countPodiumOutfits(ground_podium);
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

// ========== Brush IDs, House Exits & Opaque Data ==========

void Tile::setGroundBrushId(Core::BrushId brushId) {
  setExtraBrushId(&TileExtraData::ground_brush_id, brushId);
}

void Tile::setOptionalBorderBrushId(Core::BrushId brushId) {
  setExtraBrushId(&TileExtraData::optional_border_brush_id, brushId);
}

void Tile::setSpawnBrushId(Core::BrushId brushId) {
  setExtraBrushId(&TileExtraData::spawn_brush_id, brushId);
}

void Tile::setNpcSpawnBrushId(Core::BrushId brushId) {
  setExtraBrushId(&TileExtraData::npc_spawn_brush_id, brushId);
}

void Tile::setCreatureBrushId(Core::BrushId brushId) {
  const bool use_npc = extra_ && !extra_->monster && extra_->npc;
  setCreatureBrushId(use_npc, brushId);
}

void Tile::setCreatureBrushId(bool is_npc, Core::BrushId brushId) {
  setExtraBrushId(
      is_npc ? &TileExtraData::npc_brush_id : &TileExtraData::creature_brush_id,
      brushId);
}

void Tile::setHouseBrushId(Core::BrushId brushId) {
  setExtraBrushId(&TileExtraData::house_brush_id, brushId);
}

void Tile::setHouseExitBrushId(Core::BrushId brushId) {
  setExtraBrushId(&TileExtraData::house_exit_brush_id, brushId);
}

void Tile::setWaypointBrushId(Core::BrushId brushId) {
  setExtraBrushId(&TileExtraData::waypoint_brush_id, brushId);
}

void Tile::setZoneBrushId(TileFlag flag, Core::BrushId brushId) {
  if (brushId == Core::InvalidBrushId && !extra_) {
    return;
  }
  ensureExtra().setZoneBrushId(flag, brushId);
}

bool Tile::addHouseExitId(uint32_t houseId) {
  if (houseId == 0 || !ensureExtra().addHouseExitId(houseId)) {
    return false;
  }
  markDirty();
  return true;
}

bool Tile::removeHouseExitId(uint32_t houseId) {
  if (!extra_ || !extra_->removeHouseExitId(houseId)) {
    return false;
  }
  markDirty();
  return true;
}

void Tile::clearHouseExitIds() {
  if (extra_ && extra_->clearHouseExitIds()) {
    markDirty();
  }
}

void Tile::setOpaqueData(std::unique_ptr<InvalidZoneState> data) {
  if (data) {
    ensureExtra().opaque_data = std::move(data);
  } else if (extra_) {
    extra_->opaque_data.reset();
  }
}

// ========== Spawns & Creatures ==========

void Tile::setSpawn(std::unique_ptr<Spawn> spawn) {
  const bool had_spawn = hasSpawn();
  const bool has_spawn = (spawn != nullptr);
  if (has_spawn) {
    if (needsEntityStamp(spawn->getInstanceId())) {
      spawn->setInstanceId(allocateEntityInstanceId());
    }
    ensureExtra().spawn = std::move(spawn);
  } else if (extra_) {
    extra_->clearSpawn();
  }
  if (parent_chunk_) {
    parent_chunk_->invalidateSpawns();
    if (had_spawn != has_spawn) {
      parent_chunk_->updateSpawnCount(has_spawn ? 1 : -1);
    }
    parent_chunk_->setDirty(true);
  }
}

std::unique_ptr<Spawn> Tile::removeSpawn() {
  if (!extra_) {
    return nullptr;
  }
  auto removed = extra_->takeSpawn();
  if (removed && parent_chunk_) {
    parent_chunk_->invalidateSpawns();
    parent_chunk_->updateSpawnCount(-1);
    parent_chunk_->setDirty(true);
  }
  return removed;
}

void Tile::setCreatureSlot(bool is_npc, std::unique_ptr<Creature> creature) {
  const int prev_count = static_cast<int>(getCreatureCount());
  if (creature) {
    creature->is_npc = is_npc;
    if (needsEntityStamp(creature->getInstanceId())) {
      creature->setInstanceId(allocateEntityInstanceId());
    }
    ensureExtra().setCreatureSlot(is_npc, std::move(creature));
  } else if (extra_) {
    extra_->setCreatureSlot(is_npc, nullptr);
  }
  if (parent_chunk_) {
    if (const int delta = static_cast<int>(getCreatureCount()) - prev_count;
        delta != 0) {
      parent_chunk_->updateCreatureCount(delta);
    }
    parent_chunk_->setDirty(true);
  }
}

void Tile::setMonster(std::unique_ptr<Creature> monster) {
  setCreatureSlot(false, std::move(monster));
}

void Tile::setNpc(std::unique_ptr<Creature> npc) {
  setCreatureSlot(true, std::move(npc));
}

std::unique_ptr<Creature> Tile::removeCreatureByKind(bool is_npc) {
  if (!extra_) {
    return nullptr;
  }
  auto removed = extra_->takeCreature(is_npc);
  if (removed && parent_chunk_) {
    parent_chunk_->updateCreatureCount(-1);
    parent_chunk_->setDirty(true);
  }
  return removed;
}

std::unique_ptr<Creature> Tile::removeMonster() {
  return removeCreatureByKind(false);
}

std::unique_ptr<Creature> Tile::removeNpc() {
  return removeCreatureByKind(true);
}

std::unique_ptr<Creature>
Tile::removeCreatureByInstanceId(uint64_t instance_id) {
  if (instance_id == 0u || !extra_) {
    return nullptr;
  }
  if (extra_->monster && extra_->monster->getInstanceId() == instance_id) {
    return removeMonster();
  }
  if (extra_->npc && extra_->npc->getInstanceId() == instance_id) {
    return removeNpc();
  }
  return nullptr;
}

void Tile::clearCreatures() {
  if (!extra_) {
    return;
  }
  const uint8_t removed = extra_->clearAllCreatures();
  if (removed > 0 && parent_chunk_) {
    parent_chunk_->updateCreatureCount(-static_cast<int>(removed));
    parent_chunk_->setDirty(true);
  }
}

void Tile::setCreature(std::unique_ptr<Creature> creature) {
  if (!creature) {
    clearCreatures();
    return;
  }
  const bool is_npc = creature->is_npc;
  setCreatureSlot(is_npc, std::move(creature));
}

std::unique_ptr<Creature> Tile::removeCreature() {
  if (!extra_) {
    return nullptr;
  }
  return removeCreatureByKind(!extra_->monster);
}

// ========== Clone & Comparison ==========

std::unique_ptr<Tile> Tile::clone() const {
  auto tile = std::make_unique<Tile>(position_);
  if (has_ground_) {
    tile->ground_ = ground_;
    tile->has_ground_ = true;
  }
  tile->stack_ = stack_.clone();
  tile->flags_ = flags_;
  tile->house_id_ = house_id_;
  tile->optional_border_ = optional_border_;
  if (extra_) {
    tile->extra_ = extra_->clone();
  }
  tile->refreshCachedPodiumCount();
  return tile;
}

bool Tile::hasSameState(const Tile *other) const {
  if (!other) {
    return false;
  }
  if (this == other) {
    return true;
  }
  if (position_ != other->position_ || flags_ != other->flags_ ||
      house_id_ != other->house_id_ ||
      optional_border_ != other->optional_border_ ||
      has_ground_ != other->has_ground_) {
    return false;
  }
  if (has_ground_ && !ground_.hasSameState(&other->ground_)) {
    return false;
  }
  if (!stack_.hasSameState(other->stack_)) {
    return false;
  }
  return TileExtraData::hasSameState(extra_.get(), other->extra_.get());
}

} // namespace Domain
} // namespace MapEditor
