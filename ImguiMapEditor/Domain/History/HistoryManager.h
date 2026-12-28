#pragma once
#include "HistoryBuffer.h"
#include "HistoryEntry.h"
#include "TileSnapshot.h"
#include "HistoryConfig.h"
#include "../ChunkedMap.h"
#include "../Position.h"
#include "../Selection/ISelectionSnapshotProvider.h"
#include "../Selection/SelectionSnapshot.h"
#include <span>
#include <string>
#include <unordered_map>
#include <optional>
#include <vector>

namespace MapEditor::Domain {
    class ItemDefinitionStore;
}

namespace MapEditor::Domain::History {

/**
 * Main API for undo/redo system.
 * Replaces ActionQueue with tile-snapshot based approach.
 */
class HistoryManager {
public:
    explicit HistoryManager(const HistoryConfig& config = HistoryConfig{});
    
    // ========================
    // Operation Recording API
    // ========================
    
    /**
     * Begin a multi-tile operation.
     * Call recordTileBefore() for each tile, make changes, call endOperation().
     * @param selection Optional SelectionService to capture selection state
     */
    void beginOperation(const std::string& description, ActionType type = ActionType::Other,
                        Selection::ISelectionSnapshotProvider* selection = nullptr);
    
    /**
     * Reserve bucket capacity in active before-state map for batch operations.
     */
    void reserveTiles(size_t count);

    /**
     * Record a tile's BEFORE state (call before modifying tile).
     */
    void recordTileBefore(const Position& pos, const Tile* tile);
    
    /**
     * Record a tile and its 8 direct neighbors' BEFORE states.
     */
    void recordTileAndNeighborsBefore(ChunkedMap* map, const Position& pos);

    void recordWaypointBefore(ChunkedMap* map, const std::string& name);
    void recordTownBefore(ChunkedMap* map, uint32_t townId);
    void recordHouseExitBefore(ChunkedMap* map, uint32_t houseId);
    void recordHouseBefore(ChunkedMap* map, uint32_t houseId);
    void recordMapPropertiesBefore(const ChunkedMap* map);
    void recordZonePositionBefore(ChunkedMap* map, const Position& pos);
    void recordZonePositionsBefore(ChunkedMap* map, std::span<const Position> positions);
    void recordZoneMetadataBefore(ChunkedMap* map);
    void addZoneDelta(std::unique_ptr<IZoneDelta> delta);
    
    /**
     * End operation and push to history.
     * Captures AFTER states for all recorded tiles.
     * @param map The map to capture AFTER states from
     * @param selection Optional SelectionService to capture selection state
     */
    void endOperation(ChunkedMap* map, Selection::ISelectionSnapshotProvider* selection = nullptr);
    
    /**
     * Cancel current operation without pushing to history.
     */
    void cancelOperation();

    /**
     * Roll back all changes recorded in the active operation onto `map` and
     * discard the pending operation without pushing onto the undo stack.
     */
    void rollbackOperation(ChunkedMap* map,
                           const ItemDefinitionStore* itemStore = nullptr,
                           std::vector<Position>* restoredPositions = nullptr);
    
    /**
     * Check if operation is in progress.
     */
    bool isOperationActive() const { return operation_active_; }

    /**
     * Read-only lookup of the pre-operation BEFORE snapshot recorded for `pos`
     * in the currently active operation. Returns nullptr when no operation is
     * active or `pos` has not been recorded.
     */
    [[nodiscard]] const TileSnapshot*
    findPendingBeforeSnapshot(const Position& pos) const noexcept;
    
    // ========================
    // Undo/Redo API
    // ========================
    
    /**
     * Undo last operation.
     * @param map The map to apply changes to
     * @param clientData Optional ClientDataService for resolving ItemTypes
     * @param selection Optional SelectionService to restore selection state
     * @return Description of undone operation, or empty if nothing to undo
     */
    std::string undo(ChunkedMap* map, const ItemDefinitionStore* itemStore = nullptr,
                     Selection::ISelectionSnapshotProvider* selection = nullptr,
                     std::vector<Position>* affectedPositions = nullptr);
    
    /**
     * Redo last undone operation.
     * @param map The map to apply changes to
     * @param itemStore Optional ItemDefinitionStore for resolving ItemTypes
     * @param selection Optional snapshot provider to restore selection state
     * @param affectedPositions Optional output vector populated with modified tile positions
     * @return Description of redone operation, or empty if nothing to redo
     */
    std::string redo(ChunkedMap* map, const ItemDefinitionStore* itemStore = nullptr,
                     Selection::ISelectionSnapshotProvider* selection = nullptr,
                     std::vector<Position>* affectedPositions = nullptr);
    
    bool canUndo() const { return buffer_.canUndo(); }
    bool canRedo() const { return buffer_.canRedo(); }
    
    std::string getUndoDescription() const { return buffer_.getUndoDescription(); }
    [[nodiscard]] std::optional<ActionType> getUndoActionType() const noexcept {
        return buffer_.getUndoActionType();
    }
    std::string getRedoDescription() const { return buffer_.getRedoDescription(); }
    
    // ========================
    // Stats & Management
    // ========================
    
    size_t memoryUsage() const { return buffer_.totalMemory(); }
    size_t entryCount() const { return buffer_.size(); }
    
    void clear() { buffer_.clear(); }
    
private:
    std::unique_ptr<HistoryEntry>
    buildPendingEntry(ChunkedMap* map,
                      Selection::ISelectionSnapshotProvider* selection);
    void clearPendingOperationState();

    // Hash for Position in unordered_map
    struct PositionHash {
        size_t operator()(const Position& p) const {
            return std::hash<uint64_t>{}(p.pack());
        }
    };
    
    HistoryBuffer buffer_;
    
    // Active operation state
    bool operation_active_ = false;
    std::string current_description_;
    ActionType current_type_ = ActionType::Other;
    std::unordered_map<Position, TileSnapshot, PositionHash> before_states_;
    std::unordered_map<std::string, std::optional<Position>> before_waypoints_;
    std::unordered_map<uint32_t, std::optional<TownState>> before_towns_;
    std::unordered_map<uint32_t, Position> before_house_exits_;
    std::unordered_map<uint32_t, std::optional<HouseSnapshot>> before_houses_;
    std::optional<MapPropertiesSnapshot> before_map_properties_;
    IZoneStore* recording_zone_store_ = nullptr;
    std::vector<std::unique_ptr<IZoneDelta>> pending_zone_deltas_;
    
    // Selection state for current operation (optional)
    std::optional<Domain::Selection::SelectionSnapshot> selection_before_;
};

} // namespace MapEditor::Domain::History
