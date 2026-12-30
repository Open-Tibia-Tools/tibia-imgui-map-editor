#pragma once
#include "HistoryConfig.h"
#include "MapMetadataDeltas.h"
#include "TileSnapshot.h"
#include "TileSnapshotCodec.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include "Domain/Selection/ISelectionSnapshotProvider.h"
#include "Domain/Selection/SelectionSnapshot.h"
#include "Domain/Zones/IZoneDelta.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinitionStore;
}

namespace MapEditor::Domain::History {

enum class ActionType {
  Draw,
  Move,
  Paste,
  Delete,
  Reorder,
  Properties,
  Spawn,
  ImportMap,
  Other
};

/**
 * One undoable operation storing BEFORE/AFTER tile deltas in contiguous
 * 256 KiB LZ4-compressed blocks (zero per-tile heap allocations).
 */
class HistoryEntry {
public:
  static constexpr size_t kBlockTargetBytes = 256u * 1024u;

  explicit HistoryEntry(const std::string &description,
                        ActionType type = ActionType::Other);

  void reserveTiles(size_t count);

  void addTileDelta(const Position &pos, std::span<const uint8_t> beforeBytes,
                    std::span<const uint8_t> afterBytes);

  void compress();

  void undo(ChunkedMap *map, const ItemDefinitionStore *itemStore = nullptr,
            Selection::ISelectionSnapshotProvider *selection = nullptr);

  void redo(ChunkedMap *map, const ItemDefinitionStore *itemStore = nullptr,
            Selection::ISelectionSnapshotProvider *selection = nullptr);

  /**
   * Shared single-tile restoration helper (deserializes, resolves ItemTypes,
   * replaces/removes tile on `map`, and synchronizes House::tiles).
   */
  static void restoreSerializedTile(ChunkedMap *map, const Position &pos,
                                    std::span<const uint8_t> bytes,
                                    const ItemDefinitionStore *itemStore);

  void applyMetadataUndoBeforeTiles(ChunkedMap *map) const;
  void applyMetadataUndoAfterTiles(ChunkedMap *map) const;

  const std::string &getDescription() const { return description_; }
  ActionType getType() const { return type_; }
  [[nodiscard]] uint64_t getRevisionId() const noexcept { return revision_id_; }
  void setRevisionId(uint64_t revision_id) noexcept {
    revision_id_ = revision_id;
  }
  size_t memsize() const;

  void addWaypointDelta(WaypointDelta delta);
  void addTownDelta(TownDelta delta);
  void addHouseExitDelta(HouseExitDelta delta);
  void addHouseLifecycleDelta(HouseLifecycleDelta delta);
  void addZoneDelta(std::unique_ptr<IZoneDelta> delta);
  void setMapPropertiesDelta(MapPropertiesDelta delta);
  void setMapSizeDelta(MapSizeDelta delta);

  bool hasChanges() const {
    return !records_.empty() || !waypoint_deltas_.empty() ||
           !town_deltas_.empty() || !house_exit_deltas_.empty() ||
           !house_lifecycle_deltas_.empty() || !zone_deltas_.empty() ||
           map_properties_delta_.has_value() || map_size_delta_.has_value();
  }

  size_t tileCount() const { return records_.size(); }
  std::vector<Position> getAffectedPositions() const;

  void setSelectionBefore(const Domain::Selection::SelectionSnapshot &snapshot) {
    selection_before_ = snapshot;
  }
  void setSelectionAfter(const Domain::Selection::SelectionSnapshot &snapshot) {
    selection_after_ = snapshot;
  }
  bool hasSelectionChange() const { return selection_before_.has_value(); }

private:
  struct TileDeltaRecord {
    Position position{};
    uint32_t before_offset = 0;
    uint32_t before_size = 0;
    uint32_t after_offset = 0;
    uint32_t after_size = 0;
  };

  struct CompressedBlock {
    uint32_t first_record = 0;
    uint32_t record_count = 0;
    uint32_t uncompressed_size = 0;
    bool compressed = false;
    std::vector<uint8_t> data;
  };

  struct BlockArena {
    std::vector<uint8_t> raw;
    std::vector<CompressedBlock> blocks;
  };

  void compressArena(BlockArena &arena, bool isBefore,
                     std::vector<uint8_t> &lz4Scratch);
  void applyArena(ChunkedMap *map, const BlockArena &arena, bool isBefore,
                  const ItemDefinitionStore *itemStore) const;

  std::string description_;
  ActionType type_;
  uint64_t revision_id_ = 0u;

  std::vector<TileDeltaRecord> records_;
  BlockArena before_arena_;
  BlockArena after_arena_;
  bool compressed_ = false;

  std::optional<Domain::Selection::SelectionSnapshot> selection_before_;
  std::optional<Domain::Selection::SelectionSnapshot> selection_after_;

  std::vector<WaypointDelta> waypoint_deltas_;
  std::vector<TownDelta> town_deltas_;
  std::vector<HouseExitDelta> house_exit_deltas_;
  std::vector<HouseLifecycleDelta> house_lifecycle_deltas_;
  std::vector<std::unique_ptr<IZoneDelta>> zone_deltas_;
  std::optional<MapPropertiesDelta> map_properties_delta_;
  std::optional<MapSizeDelta> map_size_delta_;
};

} // namespace MapEditor::Domain::History
