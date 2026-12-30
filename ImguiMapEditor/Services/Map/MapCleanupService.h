#pragma once
#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Services/ClientDataService.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

namespace MapEditor {

namespace Domain::History {
class HistoryManager;
} // namespace Domain::History

namespace Services {

/**
 * Result of a cleanup operation.
 * Provides statistics about what was removed.
 */
struct CleanupResult {
    size_t items_removed = 0;
    size_t tiles_removed = 0;
    size_t tiles_processed = 0;
    size_t total_tiles = 0;
};

/**
 * Progress callback for long-running operations.
 * @param progress Value from 0.0 to 1.0 indicating completion percentage.
 */
using ProgressCallback = std::function<void(float progress)>;

enum class MapCleanupKind : uint8_t {
    InvalidItems = 0,
    HouseItems = 1,
    InvalidZones = 2,
    InvalidHouses = 3,
};

struct MapCleanupTaskRequest {
    MapCleanupKind kind = MapCleanupKind::InvalidItems;
    Domain::ChunkedMap* map = nullptr;
    const ClientDataService* client_data = nullptr;
    Domain::History::HistoryManager* history = nullptr;
    bool remove_deprecated = true;
    std::optional<Domain::HouseTilePolicy> house_policy_override = std::nullopt;
    std::shared_ptr<CleanupResult> result;
    ProgressCallback on_progress = nullptr;
};

/**
 * Service for map cleanup operations.
 * 
 * Each operation is independent and follows single-responsibility principle.
 * All operations are NON-UNDOABLE - they directly modify the map.
 * Pure predicate helpers are shared with MapParityValidator.
 * 
 * Usage:
 *   CleanupResult result = MapCleanupService::cleanInvalidItems(map, clientData);
 */
class MapCleanupService {
public:
    // ========== Pure Predicates (shared with MapParityValidator) ==========

    /**
     * Returns true when `type` belongs to ItemGroup::Deprecated.
     */
    [[nodiscard]] static bool isItemDeprecated(
        const Domain::ItemType* type) noexcept;

    /**
     * Returns true when `type` is missing (unknown server ID) or deprecated
     * (when `disallow_deprecated` is true).
     */
    [[nodiscard]] static bool isInvalidOrDeprecatedItem(
        const Domain::ItemType* type,
        bool disallow_deprecated = true) noexcept;

    /**
     * Returns true when a server enforcing `house_policy` drops an item of
     * `type` placed on an OTBM_HOUSETILE (movables, and beds/trash holders
     * when DropBedsAndTrashHolders is set).
     */
    [[nodiscard]] static bool isItemDroppedOnHouseTile(
        const Domain::ItemType* type,
        Domain::HouseTilePolicy house_policy) noexcept;

    /**
     * Returns true when `tile` carries flags or house ownership without any
     * ground or stacked items (dropped on load by Canary/Crystal).
     */
    [[nodiscard]] static bool isFlagOnlyTile(
        const Domain::Tile& tile) noexcept;

    // ========== Non-Undoable Bulk Cleanup Operations ==========

    /**
     * Remove items whose ItemType ID doesn't exist in client data, and
     * optionally items in ItemGroup::Deprecated.
     */
    static CleanupResult cleanInvalidItems(
        Domain::ChunkedMap& map,
        const ClientDataService& client_data,
        ProgressCallback on_progress = nullptr,
        bool remove_deprecated = true
    );

    /**
     * Remove server-dropped items from tiles that belong to houses.
     * When `house_policy_override` is not provided, resolves the policy from
     * `Domain::resolveFormatRules(map.getFormatProfile()).house_policy`.
     */
    static CleanupResult cleanHouseItems(
        Domain::ChunkedMap& map,
        const ClientDataService& client_data,
        ProgressCallback on_progress = nullptr,
        std::optional<Domain::HouseTilePolicy> house_policy_override = std::nullopt
    );

    /**
     * Clear special tile flags (PZ, NoPvP, NoLogout, PvPZone, Refresh) on tiles
     * that have no ground item, and clean invalid pluggable zone store entries.
     */
    static CleanupResult cleanInvalidZones(
        Domain::ChunkedMap& map,
        ProgressCallback on_progress = nullptr
    );

    /**
     * Chunk-sliced Track B task for all 4 non-undoable cleanup modes.
     * Reports progress to both IProgressReporter and optional on_progress,
     * and clears HistoryManager on commit() when mutations occurred.
     */
    [[nodiscard]] static std::unique_ptr<Core::Jobs::ITimeSlicedTask>
    createCleanupTask(MapCleanupTaskRequest request);
};

} // namespace Services
} // namespace MapEditor
