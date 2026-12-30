#pragma once
#include "Core/FlatHashMap.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "HistoryBuffer.h"
#include "HistoryConfig.h"
#include "HistoryEntry.h"
#include "TileSnapshot.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include "Domain/Selection/ISelectionSnapshotProvider.h"
#include "Domain/Selection/SelectionSnapshot.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinitionStore;
}

namespace MapEditor::Domain::History {

/**
 * Main API for undo/redo system.
 * Uses chunk-bitmask dedup + contiguous arena recording during active strokes
 * and 256 KiB block-LZ4 HistoryEntries on commit.
 */
class HistoryManager {
public:
  explicit HistoryManager(const HistoryConfig &config = HistoryConfig{});

  void beginOperation(const std::string &description,
                      ActionType type = ActionType::Other,
                      Selection::ISelectionSnapshotProvider *selection = nullptr);

  void reserveTiles(size_t count);

  void recordTileBefore(const Position &pos, const Tile *tile);
  void recordTileAndNeighborsBefore(ChunkedMap *map, const Position &pos);

  void recordWaypointBefore(ChunkedMap *map, const std::string &name);
  void recordTownBefore(ChunkedMap *map, uint32_t townId);
  void recordHouseExitBefore(ChunkedMap *map, uint32_t houseId);
  void recordHouseBefore(ChunkedMap *map, uint32_t houseId);
  void recordMapPropertiesBefore(const ChunkedMap *map);
  void recordMapSizeBefore(const ChunkedMap *map);
  void recordZonePositionBefore(ChunkedMap *map, const Position &pos);
  void recordZonePositionsBefore(ChunkedMap *map,
                                 std::span<const Position> positions);
  void recordZoneMetadataBefore(ChunkedMap *map);
  void addZoneDelta(std::unique_ptr<IZoneDelta> delta);

  void endOperation(ChunkedMap *map,
                    Selection::ISelectionSnapshotProvider *selection = nullptr);

  void cancelOperation();

  /**
   * Fast direct rollback from pending_before_arena_ without capturing AFTER
   * snapshots or allocating a HistoryEntry.
   */
  void rollbackOperation(ChunkedMap *map,
                         const ItemDefinitionStore *itemStore = nullptr,
                         std::vector<Position> *restoredPositions = nullptr);

  /**
   * Read-only lookup of the serialized pre-operation BEFORE bytes for `pos` in
   * the active operation. Returns std::nullopt if no operation is active or
   * `pos` has not been recorded; returns an empty span if `pos` was void before.
   * Lazily indexes pending records on first query (O(0) in LOD/Classic strokes).
   */
  [[nodiscard]] std::optional<std::span<const uint8_t>>
  findPendingBeforeBytes(const Position &pos) const noexcept;

  /**
   * O(1) chunk-indexed lookup of the pre-operation visual content hash captured
   * at t=0 for `pos`. Returns std::nullopt if no operation is active or `pos`
   * has not been recorded. Never triggers pending_before_lookup_ indexing.
   */
  [[nodiscard]] std::optional<uint64_t>
  findPendingBeforeVisualHash(const Position &pos) const noexcept;

  std::string undo(ChunkedMap *map,
                   const ItemDefinitionStore *itemStore = nullptr,
                   Selection::ISelectionSnapshotProvider *selection = nullptr,
                   std::vector<Position> *affectedPositions = nullptr);

  std::string redo(ChunkedMap *map,
                   const ItemDefinitionStore *itemStore = nullptr,
                   Selection::ISelectionSnapshotProvider *selection = nullptr,
                   std::vector<Position> *affectedPositions = nullptr);

  bool canUndo() const { return buffer_.canUndo(); }
  bool canRedo() const { return buffer_.canRedo(); }

  std::string getUndoDescription() const { return buffer_.getUndoDescription(); }
  [[nodiscard]] std::optional<ActionType> getUndoActionType() const noexcept {
    return buffer_.getUndoActionType();
  }
  std::string getRedoDescription() const { return buffer_.getRedoDescription(); }

  void markSavePoint() noexcept { buffer_.markSavePoint(); }
  [[nodiscard]] bool isAtSavePoint() const noexcept {
    return buffer_.isAtSavePoint();
  }
  void invalidateSavePoint() noexcept { buffer_.invalidateSavePoint(); }
  [[nodiscard]] uint64_t currentRevisionId() const noexcept {
    return buffer_.currentRevisionId();
  }
  [[nodiscard]] uint64_t nextRevisionId() const noexcept {
    return buffer_.nextRevisionId();
  }

  void clear() { buffer_.clear(); }

private:
  struct PendingBeforeRecord {
    Position pos{};
    uint32_t offset = 0;
    uint32_t size = 0;
  };
  struct ChunkVisualHashes {
    std::array<uint64_t, 1024> hashes{};
  };

  void storePendingVisualHash(const Position &pos, uint64_t hash);

  void appendPendingMetadataDeltas(
      HistoryEntry &entry, ChunkedMap *map,
      Selection::ISelectionSnapshotProvider *selection);
  std::unique_ptr<HistoryEntry>
  buildPendingEntry(ChunkedMap *map,
                    Selection::ISelectionSnapshotProvider *selection);
  void clearPendingOperationState();
  void ensurePendingLookupIndexed() const noexcept;

  HistoryBuffer buffer_;

  bool operation_active_ = false;
  std::string current_description_;
  ActionType current_type_ = ActionType::Other;

  ChunkTileMask pending_recorded_mask_;
  std::deque<ChunkVisualHashes> pending_visual_hash_pages_;
  Core::FlatHashMap<uint64_t, uint32_t> pending_visual_hash_chunks_;
  std::vector<uint8_t> pending_before_arena_;
  std::vector<PendingBeforeRecord> pending_before_records_;
  mutable Core::FlatHashMap<uint64_t, uint32_t> pending_before_lookup_;
  mutable size_t pending_lookup_indexed_count_ = 0u;

  std::unordered_map<std::string, std::optional<Position>> before_waypoints_;
  std::unordered_map<uint32_t, std::optional<TownState>> before_towns_;
  std::unordered_map<uint32_t, Position> before_house_exits_;
  std::unordered_map<uint32_t, std::optional<HouseSnapshot>> before_houses_;
  std::optional<MapPropertiesSnapshot> before_map_properties_;
  std::optional<std::pair<uint16_t, uint16_t>> before_map_size_;
  IZoneStore *recording_zone_store_ = nullptr;
  std::vector<std::unique_ptr<IZoneDelta>> pending_zone_deltas_;

  std::optional<Domain::Selection::SelectionSnapshot> selection_before_;
};

} // namespace MapEditor::Domain::History
