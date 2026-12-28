#pragma once
#include "Core/Config.h"
#include "Core/FlatHashMap.h"
#include "SelectionEntry.h"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Domain::Selection {

/**
 * Pure data container for pointer-free selection state.
 *
 * Design principles:
 * - Primary storage keyed by exact EntityId (no hash-collision overwrite).
 * - Compact per-tile secondary index for O(1) zero-allocation render queries.
 * - Per-chunk refcount map for O(1) chunk-granular dynamic rendering routing.
 * - Lazy dirty-tracked AABB for O(1) amortized bounds queries.
 *
 * Thread safety: NOT thread-safe. Caller must synchronize access.
 */
class SelectionBucket {
public:
  struct TileSelectionState {
    bool ground = false;
    bool creature = false;
    bool spawn = false;
    bool whole_tile = false;
    uint64_t item_mask = 0; // Fast bitset for stack_index 0..63
    std::vector<uint32_t> overflow_items; // Sorted stack indices >= 64

    [[nodiscard]] bool empty() const noexcept {
      return !ground && !creature && !spawn && item_mask == 0 &&
             overflow_items.empty();
    }

    [[nodiscard]] bool hasItem(uint32_t stack_index) const noexcept {
      if (stack_index < 64u) {
        return (item_mask & (1ULL << stack_index)) != 0;
      }
      return std::binary_search(overflow_items.begin(), overflow_items.end(),
                                stack_index);
    }

    void addItem(uint32_t stack_index);
    void removeItem(uint32_t stack_index);
  };

  SelectionBucket() = default;
  ~SelectionBucket() = default;

  // Copyable and movable
  SelectionBucket(const SelectionBucket &) = default;
  SelectionBucket &operator=(const SelectionBucket &) = default;
  SelectionBucket(SelectionBucket &&) noexcept = default;
  SelectionBucket &operator=(SelectionBucket &&) noexcept = default;

  // === Modification ===

  /**
   * Add an entry to the selection.
   * Returns true iff newly inserted (no-op if already present).
   */
  bool add(const SelectionEntry &entry);

  /**
   * Remove an entry by its exact EntityId.
   * Returns true iff an entry was removed.
   */
  bool remove(const EntityId &id);

  /**
   * Pre-reserve hash table capacity for bulk selections.
   */
  void reserve(size_t entry_count, size_t tile_count = 0);

  /**
   * Mark or clear whole-tile / region selection metadata for an already
   * selected tile position. Returns true iff the flag changed.
   */
  bool setWholeTile(const Position &pos, bool whole_tile) noexcept;

  /**
   * Remove all entries at a given position.
   */
  void removeAllAt(const Position &pos);

  /**
   * Clear all entries and secondary indices.
   */
  void clear();

  // === O(1) Zero-Alloc Queries (safe for render loop) ===

  [[nodiscard]] bool contains(const EntityId &id) const noexcept;
  [[nodiscard]] const SelectionEntry *find(const EntityId &id) const noexcept;

  [[nodiscard]] bool hasEntriesAt(const Position &pos) const noexcept;
  [[nodiscard]] bool hasSelectionAt(const Position &pos) const noexcept {
    return hasEntriesAt(pos);
  }

  [[nodiscard]] bool isGroundSelected(const Position &pos) const noexcept;
  [[nodiscard]] bool isItemSelected(const Position &pos,
                                    uint32_t stack_index) const noexcept;
  [[nodiscard]] bool isCreatureSelected(const Position &pos) const noexcept;
  [[nodiscard]] bool isSpawnSelected(const Position &pos) const noexcept;
  [[nodiscard]] bool isWholeTileSelected(const Position &pos) const noexcept;
  [[nodiscard]] bool isAreaTileSelected(const Position &pos) const noexcept;

  [[nodiscard]] bool hasSelectionInChunk(int32_t cx, int32_t cy,
                                         int32_t z) const noexcept;

  [[nodiscard]] size_t size() const noexcept { return entries_.size(); }
  [[nodiscard]] bool hasSpawns() const noexcept { return spawn_count_ > 0u; }
  [[nodiscard]] bool hasCreatures() const noexcept {
    return creature_count_ > 0u;
  }
  [[nodiscard]] size_t uniqueTileCount() const noexcept {
    return position_index_.size();
  }
  [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }

  // === Bounds (O(1) amortized via lazy dirty-tracking) ===

  [[nodiscard]] Position getMinBound() const noexcept;
  [[nodiscard]] Position getMaxBound() const noexcept;

  // === Zero-Alloc Floor Iteration ===

  template <typename Func>
  void forEachEntryOnFloor(int16_t floor, Func &&fn) const {
    entries_.forEach(
        [floor, &fn](const EntityId &id, const SelectionEntry &entry) {
          if (id.position.z == floor) {
            fn(entry);
          }
        });
  }

  template <typename Func>
  void forEachPositionOnFloor(int16_t floor, Func &&fn) const {
    position_index_.forEach(
        [floor, &fn](const Position &pos, const TileSelectionState &) {
          if (pos.z == floor) {
            fn(pos);
          }
        });
  }

  template <typename Func>
  void forEachPositionState(Func &&fn) const {
    position_index_.forEach(
        [&fn](const Position &pos, const TileSelectionState &state) {
          fn(pos, state);
        });
  }

  // === Vector Queries ===

  std::vector<SelectionEntry> getEntriesAt(const Position &pos) const;
  std::vector<SelectionEntry> getAllEntries() const;
  std::vector<Position> getPositions() const;
  [[nodiscard]] std::optional<Position> firstPosition() const noexcept {
    return position_index_.firstKey();
  }
  std::vector<SelectionEntry> getEntriesOnFloor(int16_t floor) const;
  std::vector<Position> getPositionsOnFloor(int16_t floor) const;
  [[nodiscard]] std::vector<Position> getWholeTilePositions() const;

private:
  struct PositionHash {
    size_t operator()(const Position &pos) const noexcept {
      const uint64_t xy =
          (static_cast<uint64_t>(static_cast<uint32_t>(pos.x)) << 32) |
          static_cast<uint64_t>(static_cast<uint32_t>(pos.y));
      const uint64_t mixed =
          xy ^ (static_cast<uint64_t>(static_cast<uint16_t>(pos.z)) *
                0x9e3779b97f4a7c15ULL);
      return static_cast<size_t>(Core::splitMix64(mixed));
    }
  };

  struct ChunkKey {
    int32_t cx = 0;
    int32_t cy = 0;
    int32_t z = 0;

    bool operator==(const ChunkKey &other) const noexcept = default;
  };

  struct ChunkKeyHash {
    size_t operator()(const ChunkKey &k) const noexcept {
      const uint64_t xy =
          (static_cast<uint64_t>(static_cast<uint32_t>(k.cx)) << 32) |
          static_cast<uint64_t>(static_cast<uint32_t>(k.cy));
      const uint64_t mixed =
          xy ^ (static_cast<uint64_t>(static_cast<uint32_t>(k.z)) *
                0x9e3779b97f4a7c15ULL);
      return static_cast<size_t>(Core::splitMix64(mixed));
    }
  };

  static EntityId normalizeId(const EntityId &id) noexcept {
    if (id.type != EntityType::Item && id.stack_index != 0u) {
      return EntityId{id.position, id.type, 0u};
    }
    return id;
  }

  static constexpr int32_t worldToChunkCoord(int32_t coord) noexcept {
    static_assert(Config::Performance::CHUNK_SIZE == 32,
                  "Update worldToChunkCoord shift if CHUNK_SIZE changes");
    return coord >> 5;
  }

  static ChunkKey chunkKeyForPosition(const Position &pos) noexcept {
    return ChunkKey{worldToChunkCoord(pos.x), worldToChunkCoord(pos.y),
                    static_cast<int32_t>(pos.z)};
  }

  void incrementChunkCount(const Position &pos);
  void decrementChunkCount(const Position &pos);
  void updateBoundsOnAdd(const Position &pos) noexcept;
  void markBoundsDirtyIfOnEdge(const Position &pos) noexcept;
  void ensureBoundsValid() const noexcept;

  // Primary storage: exact EntityId -> SelectionEntry
  Core::FlatHashMap<EntityId, SelectionEntry, EntityIdHash> entries_;

  // Compact per-tile secondary index for O(1) zero-alloc render queries
  Core::FlatHashMap<Position, TileSelectionState, PositionHash> position_index_;

  // Per-chunk selected tile refcount for O(1) dynamic chunk routing
  Core::FlatHashMap<ChunkKey, uint32_t, ChunkKeyHash> chunk_counts_;

  // Lazy dirty-tracked selection AABB
  size_t spawn_count_ = 0;
  size_t creature_count_ = 0;
  mutable bool bounds_dirty_ = false;
  mutable Position cached_min_{0, 0, 0};
  mutable Position cached_max_{0, 0, 0};
};

} // namespace MapEditor::Domain::Selection
