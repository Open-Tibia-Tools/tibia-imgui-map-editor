#pragma once
#include "Core/BrushId.h"
#include "Creature.h"
#include "Item.h"
#include "Position.h"
#include "Spawn.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace MapEditor {
namespace Domain {

struct InvalidZoneState;
class Chunk; // Forward declaration

/**
 * Tile flags for special properties (widened to uint32_t for future extensions)
 */
enum class TileFlag : uint32_t {
  None = 0,
  ProtectionZone = 1u << 0, // 0x0001
  Deprecated = 1u << 1,     // 0x0002 — reserved/deprecated bit
  NoPvp = 1u << 2,          // 0x0004
  NoLogout = 1u << 3,       // 0x0008
  PvpZone = 1u << 4,        // 0x0010
  Refresh = 1u << 5         // 0x0020
};

[[nodiscard]] constexpr TileFlag operator|(TileFlag a, TileFlag b) noexcept {
  return static_cast<TileFlag>(static_cast<uint32_t>(a) |
                               static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr TileFlag operator&(TileFlag a, TileFlag b) noexcept {
  return static_cast<TileFlag>(static_cast<uint32_t>(a) &
                               static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr TileFlag operator~(TileFlag a) noexcept {
  return static_cast<TileFlag>(~static_cast<uint32_t>(a));
}

constexpr TileFlag &operator|=(TileFlag &a, TileFlag b) noexcept {
  a = a | b;
  return a;
}

constexpr TileFlag &operator&=(TileFlag &a, TileFlag b) noexcept {
  a = a & b;
  return a;
}

[[nodiscard]] constexpr bool hasFlag(TileFlag flags, TileFlag flag) noexcept {
  return (static_cast<uint32_t>(flags) & static_cast<uint32_t>(flag)) != 0u;
}

inline constexpr TileFlag kExclusivePvpZoneFlags =
    TileFlag::ProtectionZone | TileFlag::NoPvp | TileFlag::PvpZone;

[[nodiscard]] constexpr TileFlag
resolveExclusivePvpFlag(TileFlag flags) noexcept {
  if (hasFlag(flags, TileFlag::ProtectionZone)) {
    return TileFlag::ProtectionZone;
  }
  if (hasFlag(flags, TileFlag::NoPvp)) {
    return TileFlag::NoPvp;
  }
  if (hasFlag(flags, TileFlag::PvpZone)) {
    return TileFlag::PvpZone;
  }
  return TileFlag::None;
}

/**
 * Lazily allocated metadata for rare per-tile editor properties (brush owner
 * IDs, spawns, creatures, opaque OTBM payloads).
 * Keeps hot Tile instances compact for huge maps.
 */
struct TileExtraData {
  Core::BrushId ground_brush_id = Core::InvalidBrushId;
  Core::BrushId optional_border_brush_id = Core::InvalidBrushId;
  Core::BrushId spawn_brush_id = Core::InvalidBrushId;
  Core::BrushId creature_brush_id = Core::InvalidBrushId;
  Core::BrushId house_brush_id = Core::InvalidBrushId;
  Core::BrushId house_exit_brush_id = Core::InvalidBrushId;
  std::vector<uint32_t> house_exit_ids;
  Core::BrushId waypoint_brush_id = Core::InvalidBrushId;
  Core::BrushId protection_zone_brush_id = Core::InvalidBrushId;
  Core::BrushId no_pvp_brush_id = Core::InvalidBrushId;
  Core::BrushId no_logout_brush_id = Core::InvalidBrushId;
  Core::BrushId pvp_zone_brush_id = Core::InvalidBrushId;
  Core::BrushId refresh_brush_id = Core::InvalidBrushId;

  std::unique_ptr<Spawn> spawn;
  std::unique_ptr<Creature> creature;
  std::unique_ptr<InvalidZoneState> opaque_data;

  TileExtraData();
  ~TileExtraData();
  TileExtraData(TileExtraData &&) noexcept;
  TileExtraData &operator=(TileExtraData &&) noexcept;
  TileExtraData(const TileExtraData &) = delete;
  TileExtraData &operator=(const TileExtraData &) = delete;
};

/**
 * Represents a single tile in the map
 * Contains ground and stacked items
 */
class Tile {
public:
  Tile() = default;
  explicit Tile(const Position &pos);
  ~Tile();

  // Move semantics
  Tile(Tile &&other) noexcept = default;
  Tile &operator=(Tile &&other) noexcept = default;

  // No copy - tiles should be moved or cloned explicitly
  Tile(const Tile &) = delete;
  Tile &operator=(const Tile &) = delete;

  // Position
  const Position &getPosition() const { return position_; }
  void setPosition(const Position &pos) { position_ = pos; }

  int32_t getX() const { return position_.x; }
  int32_t getY() const { return position_.y; }
  int16_t getZ() const { return position_.z; }

  // Ground item (stored inline to eliminate millions of per-tile heap allocs)
  const Item *getGround() const { return has_ground_ ? &ground_ : nullptr; }
  Item *getGround() { return has_ground_ ? &ground_ : nullptr; }
  void setGround(std::unique_ptr<Item> item);
  void emplaceGround(uint32_t server_id, const ItemType *type,
                     uint16_t subtype = 1, bool mark_dirty = true);
  std::unique_ptr<Item> removeGround();
  bool hasGround() const { return has_ground_; }

  // Stacked items
  const std::vector<std::unique_ptr<Item>> &getItems() const { return items_; }
  size_t getItemCount() const { return items_.size(); }
  const Item *getItem(size_t index) const;
  Item *getItem(size_t index);
  /**
   * Insert an item on this tile: ground-typed items replace `ground_`; all
   * non-ground items delegate to `addStackedItem`.
   */
  void addItem(std::unique_ptr<Item> item);
  /**
   * Insert a non-ground item into `items_` without ever promoting it to
   * `ground_`. `isOnBottom()` items are sorted ascending by `alwaysOnTopOrder`
   * (FIFO within each order bucket); common and `isOnTop()` items are appended.
   */
  void addStackedItem(std::unique_ptr<Item> item);
  /**
   * Insert a border item into `items_`: `isOnTop()` borders are prepended to
   * the start of the `OnTop` bucket so descending zOrder loops yield [low, high];
   * `isOnBottom()` borders are prepended to the start of their `alwaysOnTopOrder`
   * bucket; non-bottom, non-top borders are inserted after the `isOnBottom()` prefix.
   */
  void addBorderItem(std::unique_ptr<Item> item);
  /**
   * Insert `item` immediately after `anchor_index` only when doing so preserves
   * the contiguous `isOnBottom()` prefix and `itemStackBucket()` ordering;
   * otherwise delegates to `addStackedItem()`.
   */
  void insertAfterMaintainingTier(size_t anchor_index,
                                  std::unique_ptr<Item> item);
  void insertItem(size_t index, std::unique_ptr<Item> item);
  void addItemDirect(std::unique_ptr<Item> item);
  Item *addContainerItem(Item &container, std::unique_ptr<Item> child);
  std::unique_ptr<Item> removeItem(size_t index);
  void clearItems();
  void swapItems(size_t index1, size_t index2);

  template <typename Predicate> size_t removeItemsIf(Predicate predicate) {
    size_t removed = 0;
    auto it = items_.begin();
    while (it != items_.end()) {
      if (predicate(it->get())) {
        it = items_.erase(it);
        ++removed;
      } else {
        ++it;
      }
    }
    if (removed > 0) {
      markDirty();
    }
    return removed;
  }

  bool isEmpty() const { return !has_ground_ && items_.empty(); }
  [[nodiscard]] bool hasOtbmContent() const noexcept;
  [[nodiscard]] bool hasSerializableContent() const noexcept;
  [[nodiscard]] bool isBlocking() const noexcept;

  // Flags
  TileFlag getFlags() const { return flags_; }
  void setFlags(TileFlag flags) {
    if (flags_ != flags) { flags_ = flags; markDirty(); }
  }
  void setFlags(uint32_t flags) { setFlags(static_cast<TileFlag>(flags)); }
  void orMapFlags(uint32_t raw_flags);
  void orUnknownMapFlags(uint32_t bits);
  bool hasFlag(TileFlag flag) const { return Domain::hasFlag(flags_, flag); }
  void addFlag(TileFlag flag);
  void removeFlag(TileFlag flag);

  void markDirty();

  [[nodiscard]] uint16_t getPodiumCount() const noexcept {
    return cached_podium_count_;
  }
  [[nodiscard]] uint16_t countPodiumOutfits() const noexcept;
  void refreshCachedPodiumCount() noexcept;
  void syncPodiumCountToChunk() noexcept;

  // House association
  uint32_t getHouseId() const { return house_id_; }
  void setHouseId(uint32_t id) {
    if (house_id_ != id) { house_id_ = id; markDirty(); }
  }
  bool isHouseTile() const { return house_id_ != 0; }

  bool hasOptionalBorder() const { return optional_border_; }
  void setOptionalBorder(bool enabled) { optional_border_ = enabled; }

  Core::BrushId getGroundBrushId() const {
    return extra_ ? extra_->ground_brush_id : Core::InvalidBrushId;
  }
  void setGroundBrushId(Core::BrushId brushId);

  Core::BrushId getOptionalBorderBrushId() const {
    return extra_ ? extra_->optional_border_brush_id : Core::InvalidBrushId;
  }
  void setOptionalBorderBrushId(Core::BrushId brushId);

  Core::BrushId getSpawnBrushId() const {
    return extra_ ? extra_->spawn_brush_id : Core::InvalidBrushId;
  }
  void setSpawnBrushId(Core::BrushId brushId);

  Core::BrushId getCreatureBrushId() const {
    return extra_ ? extra_->creature_brush_id : Core::InvalidBrushId;
  }
  void setCreatureBrushId(Core::BrushId brushId);

  Core::BrushId getHouseBrushId() const {
    return extra_ ? extra_->house_brush_id : Core::InvalidBrushId;
  }
  void setHouseBrushId(Core::BrushId brushId);

  Core::BrushId getHouseExitBrushId() const {
    return extra_ ? extra_->house_exit_brush_id : Core::InvalidBrushId;
  }
  void setHouseExitBrushId(Core::BrushId brushId);

  [[nodiscard]] bool isHouseExit() const noexcept;
  [[nodiscard]] bool hasHouseExit(uint32_t houseId) const noexcept;
  [[nodiscard]] const std::vector<uint32_t> &getHouseExitIds() const noexcept;
  bool addHouseExitId(uint32_t houseId);
  bool removeHouseExitId(uint32_t houseId);
  void clearHouseExitIds();

  uint32_t getHouseExitHouseId() const noexcept;
  void setHouseExitHouseId(uint32_t houseId);

  Core::BrushId getWaypointBrushId() const {
    return extra_ ? extra_->waypoint_brush_id : Core::InvalidBrushId;
  }
  void setWaypointBrushId(Core::BrushId brushId);

  Core::BrushId getZoneBrushId(TileFlag flag) const;
  void setZoneBrushId(TileFlag flag, Core::BrushId brushId);

  // Spawn association
  void setSpawn(std::unique_ptr<Spawn> spawn);
  std::unique_ptr<Spawn> removeSpawn();
  const Spawn *getSpawn() const { return extra_ ? extra_->spawn.get() : nullptr; }
  Spawn *getSpawn() { return extra_ ? extra_->spawn.get() : nullptr; }
  bool hasSpawn() const { return extra_ && extra_->spawn != nullptr; }

  // Creature on this tile (per-tile storage like RME)
  const Creature *getCreature() const {
    return extra_ ? extra_->creature.get() : nullptr;
  }
  Creature *getCreature() { return extra_ ? extra_->creature.get() : nullptr; }
  void setCreature(std::unique_ptr<Creature> creature);
  std::unique_ptr<Creature> removeCreature();
  bool hasCreature() const { return extra_ && extra_->creature != nullptr; }

  // Clone & comparison
  std::unique_ptr<Tile> clone() const;
  bool hasSameState(const Tile *other) const;

  // Hangable hook support
  bool hasHookSouth() const;
  bool hasHookEast() const;

  // Opaque OTBM data preservation
  const InvalidZoneState *getOpaqueData() const {
    return extra_ ? extra_->opaque_data.get() : nullptr;
  }
  InvalidZoneState *getOpaqueData() {
    return extra_ ? extra_->opaque_data.get() : nullptr;
  }
  void setOpaqueData(std::unique_ptr<InvalidZoneState> data);
  bool hasOpaqueData() const { return extra_ && extra_->opaque_data != nullptr; }

  // Parent Chunk (non-owning, for dirty notification)
  void setParentChunk(Chunk *chunk) { parent_chunk_ = chunk; }
  Chunk *getParentChunk() const { return parent_chunk_; }

  // Assign a fresh per-tile monotonic epoch (from ChunkedMap) and restamp all
  // entities currently stored on this tile so ABA identity reuse is impossible.
  void assignEntityEpoch(uint32_t epoch);

private:
  TileExtraData &ensureExtra();
  [[nodiscard]] uint64_t allocateEntityInstanceId() noexcept {
    return next_entity_token_++;
  }
  [[nodiscard]] bool needsEntityStamp(uint64_t id) const noexcept {
    if (id == 0u) {
      return true;
    }
    return (next_entity_token_ >> 32) != 0u && (id >> 32) == 0u;
  }
  void stampItemTree(Item &item);

  Position position_;
  TileFlag flags_ = TileFlag::None;
  uint32_t house_id_ = 0;
  uint16_t cached_podium_count_ = 0;
  bool optional_border_ = false;
  bool has_ground_ = false;
  uint64_t next_entity_token_ = 1;
  Item ground_;
  std::vector<std::unique_ptr<Item>> items_;
  std::unique_ptr<TileExtraData> extra_;
  Chunk *parent_chunk_ = nullptr;
};

} // namespace Domain
} // namespace MapEditor
