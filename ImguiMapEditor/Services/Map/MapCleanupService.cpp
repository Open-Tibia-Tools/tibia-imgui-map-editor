#include "MapCleanupService.h"
#include "Core/BrushId.h"
#include "Domain/Chunk.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"
#include "Services/Map/ContainerCleanupUtils.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Services {

namespace {

using Clock = std::chrono::steady_clock;

struct HouseCleanupScratch {
    std::unordered_set<uint32_t> houses_with_live_tiles;
    std::unordered_map<uint32_t, std::vector<Domain::Position>> exit_tiles_by_house;
    std::vector<uint32_t> stale_exit_ids;
};

template <typename Predicate>
void cleanMatchingItemsOnTile(Domain::ChunkedMap& map,
                              Domain::Tile& tile,
                              const Predicate& should_remove,
                              CleanupResult& result) {
    result.tiles_processed++;
    size_t tile_removed = 0u;

    if (tile.hasGround()) {
        Domain::Item* ground = tile.getGround();
        if (ground && should_remove(*ground)) {
            tile.removeGround();
            ++tile_removed;
        } else if (ground && ground->isContainer()) {
            const size_t nested = pruneContainerChildren(*ground, should_remove);
            if (nested > 0u) {
                tile.markDirty();
                tile_removed += nested;
            }
        }
    }

    const auto& items = tile.getItems();
    for (size_t i = items.size(); i > 0u; --i) {
        const size_t idx = i - 1u;
        Domain::Item* item = tile.getItem(idx);
        if (!item) continue;
        if (should_remove(*item)) {
            tile.removeItem(idx);
            ++tile_removed;
        } else if (item->isContainer()) {
            const size_t nested = pruneContainerChildren(*item, should_remove);
            if (nested > 0u) {
                tile.markDirty();
                tile_removed += nested;
            }
        }
    }

    if (tile_removed > 0u) {
        result.items_removed += tile_removed;
        map.markChanged();
    }
}

void cleanHouseItemsOnTile(Domain::ChunkedMap& map,
                           Domain::Tile& tile,
                           const ClientDataService& client_data,
                           Domain::HouseTilePolicy policy,
                           CleanupResult& result) {
    result.tiles_processed++;
    if (!tile.isHouseTile()) {
        return;
    }

    bool tile_changed = false;
    if (tile.hasGround()) {
        if (const Domain::Item* ground = tile.getGround()) {
            const Domain::ItemType* ground_type =
                client_data.getItemTypeByServerId(ground->getServerId());
            if (!ground_type) {
                ground_type = ground->getType();
            }
            if (MapCleanupService::isItemDroppedOnHouseTile(ground_type, policy)) {
                tile.removeGround();
                result.items_removed++;
                tile_changed = true;
            }
        }
    }

    const auto& items = tile.getItems();
    for (size_t i = items.size(); i > 0u; --i) {
        const size_t idx = i - 1u;
        const Domain::Item* item = items[idx].get();
        if (!item) continue;
        const Domain::ItemType* item_type =
            client_data.getItemTypeByServerId(item->getServerId());
        if (!item_type) {
            item_type = item->getType();
        }
        if (MapCleanupService::isItemDroppedOnHouseTile(item_type, policy)) {
            tile.removeItem(idx);
            result.items_removed++;
            tile_changed = true;
        }
    }
    if (tile_changed) {
        map.markChanged();
    }
}

void cleanInvalidZonesOnTile(Domain::ChunkedMap& map,
                             Domain::Tile& tile,
                             CleanupResult& result) {
    constexpr Domain::TileFlag kSpecialMask =
        Domain::TileFlag::ProtectionZone | Domain::TileFlag::NoPvp |
        Domain::TileFlag::NoLogout | Domain::TileFlag::PvpZone |
        Domain::TileFlag::Refresh;

    result.tiles_processed++;
    bool tile_changed = false;
    if (tile.hasOpaqueData() && tile.getOpaqueData()->hasContent()) {
        tile.setOpaqueData(nullptr);
        result.items_removed++;
        tile_changed = true;
    }
    if (!tile.hasGround() &&
        (tile.getFlags() & kSpecialMask) != Domain::TileFlag::None) {
        for (Domain::TileFlag flag : {Domain::TileFlag::ProtectionZone,
                                      Domain::TileFlag::NoPvp,
                                      Domain::TileFlag::NoLogout,
                                      Domain::TileFlag::PvpZone,
                                      Domain::TileFlag::Refresh}) {
            if (tile.hasFlag(flag)) {
                tile.removeFlag(flag);
                tile.setZoneBrushId(flag, Core::InvalidBrushId);
                result.items_removed++;
                tile_changed = true;
            }
        }
    }
    if (tile_changed) {
        map.markChanged();
    }
}

void finalizeInvalidZones(Domain::ChunkedMap& map, CleanupResult& result) {
    if (auto* zs = map.getZoneStore()) {
        const size_t cleaned = zs->cleanInvalidEntries(map);
        if (cleaned > 0u) {
            result.items_removed += cleaned;
            map.markChanged();
        }
    }
}

void clearInvalidHousesOnTile(Domain::ChunkedMap& map,
                              Domain::Tile& tile,
                              HouseCleanupScratch& scratch,
                              CleanupResult& result) {
    result.tiles_processed++;
    bool tile_changed = false;

    const uint32_t tile_house_id = tile.getHouseId();
    if (tile_house_id != 0u) {
        if (map.getHouse(tile_house_id) == nullptr) {
            tile.setHouseId(0u);
            tile.setHouseBrushId(Core::InvalidBrushId);
            tile.removeFlag(Domain::TileFlag::ProtectionZone);
            tile.setZoneBrushId(Domain::TileFlag::ProtectionZone,
                                Core::InvalidBrushId);
            result.items_removed++;
            tile_changed = true;
        } else {
            scratch.houses_with_live_tiles.insert(tile_house_id);
        }
    }

    if (tile.isHouseExit()) {
        scratch.stale_exit_ids.clear();
        const Domain::Position pos = tile.getPosition();
        for (uint32_t exit_house_id : tile.getHouseExitIds()) {
            const Domain::House* exit_house = map.getHouse(exit_house_id);
            const bool moved_elsewhere =
                exit_house &&
                exit_house->entry_position.x > 0 &&
                exit_house->entry_position.y > 0 &&
                exit_house->entry_position != pos;
            if (!exit_house || moved_elsewhere) {
                scratch.stale_exit_ids.push_back(exit_house_id);
            } else {
                scratch.exit_tiles_by_house[exit_house_id].push_back(pos);
            }
        }
        for (uint32_t stale_id : scratch.stale_exit_ids) {
            if (tile.removeHouseExitId(stale_id)) {
                result.items_removed++;
                tile_changed = true;
            }
        }
        if (!tile.isHouseExit() && !scratch.stale_exit_ids.empty()) {
            tile.setHouseExitBrushId(Core::InvalidBrushId);
        }
    }

    if (tile_changed) {
        map.markChanged();
    }
}

void finalizeInvalidHouses(Domain::ChunkedMap& map,
                           const HouseCleanupScratch& scratch,
                           CleanupResult& result) {
    auto posLess = [](const Domain::Position& a,
                      const Domain::Position& b) noexcept {
        if (a.z != b.z) return a.z < b.z;
        if (a.y != b.y) return a.y < b.y;
        return a.x < b.x;
    };

    std::vector<Domain::Position> valid_tiles;
    std::vector<uint32_t> zero_tile_house_ids;
    for (const auto& [house_id, house_ptr] : map.getHouses()) {
        (void)house_ptr;
        Domain::House* house = map.getHouse(house_id);
        if (!house) continue;
        if (!scratch.houses_with_live_tiles.contains(house_id)) {
            zero_tile_house_ids.push_back(house_id);
            continue;
        }
        if (house->tiles.empty()) continue;

        const size_t original_count = house->tiles.size();
        valid_tiles.clear();
        valid_tiles.reserve(original_count);
        for (const Domain::Position& pos : house->tiles) {
            const Domain::Tile* tile = map.getTile(pos);
            if (tile && tile->getHouseId() == house->id) {
                valid_tiles.push_back(pos);
            }
        }
        std::sort(valid_tiles.begin(), valid_tiles.end(), posLess);
        valid_tiles.erase(std::unique(valid_tiles.begin(), valid_tiles.end()),
                          valid_tiles.end());
        if (valid_tiles.size() < original_count) {
            result.items_removed += (original_count - valid_tiles.size());
            house->tiles = valid_tiles;
            map.markChanged();
        }
    }

    for (uint32_t house_id : zero_tile_house_ids) {
        if (auto it = scratch.exit_tiles_by_house.find(house_id);
            it != scratch.exit_tiles_by_house.end()) {
            for (const Domain::Position& pos : it->second) {
                if (Domain::Tile* tile = map.getTile(pos)) {
                    if (tile->removeHouseExitId(house_id) && !tile->isHouseExit()) {
                        tile->setHouseExitBrushId(Core::InvalidBrushId);
                    }
                }
            }
        }
        if (map.removeHouse(house_id)) {
            result.items_removed++;
        }
    }
}

[[nodiscard]] const char* cleanupTaskTitle(MapCleanupKind kind) noexcept {
    switch (kind) {
    case MapCleanupKind::InvalidItems:  return "Removing Invalid Items";
    case MapCleanupKind::HouseItems:    return "Removing House Items";
    case MapCleanupKind::InvalidZones:  return "Cleaning Invalid Zones";
    case MapCleanupKind::InvalidHouses: return "Clearing Invalid Houses";
    }
    return "Cleaning Map";
}

[[nodiscard]] const char* cleanupTaskStage(MapCleanupKind kind) noexcept {
    switch (kind) {
    case MapCleanupKind::InvalidItems:  return "Scanning tiles for invalid items...";
    case MapCleanupKind::HouseItems:    return "Cleaning house tiles...";
    case MapCleanupKind::InvalidZones:  return "Cleaning invalid tile zones...";
    case MapCleanupKind::InvalidHouses: return "Cleaning invalid house references...";
    }
    return "Cleaning tiles...";
}

template <typename Fn>
void visitChunkTilesMutable(Domain::ChunkedMap& map,
                            const Domain::ChunkCoord& coord,
                            std::vector<Domain::Chunk*>& chunk_scratch,
                            std::vector<Domain::Position>& pos_scratch,
                            Fn&& fn) {
    const int32_t wx = coord.x * Domain::Chunk::SIZE;
    const int32_t wy = coord.y * Domain::Chunk::SIZE;
    chunk_scratch.clear();
    map.getVisibleChunks(wx, wy, wx, wy, coord.z, chunk_scratch);
    for (Domain::Chunk* chunk : chunk_scratch) {
        if (chunk && chunk->world_x == wx && chunk->world_y == wy) {
            chunk->forEachTileMutable([&](Domain::Tile* tile) {
                if (tile) fn(*tile);
            });
            return;
        }
    }
    if (const Domain::Chunk* ro = map.getChunk(coord.x, coord.y, coord.z)) {
        pos_scratch.clear();
        ro->forEachTile([&](const Domain::Tile* t) {
            if (t) pos_scratch.push_back(t->getPosition());
        });
        for (const Domain::Position& pos : pos_scratch) {
            if (Domain::Tile* tile = map.getTile(pos)) {
                fn(*tile);
            }
        }
    }
}

class MapCleanupTask final : public Core::Jobs::ITimeSlicedTask {
public:
    explicit MapCleanupTask(MapCleanupTaskRequest request)
        : request_(std::move(request)) {}

    [[nodiscard]] std::string title() const override {
        return cleanupTaskTitle(request_.kind);
    }

    // All 4 bulk cleanups are non-undoable and directly mutate tiles.
    [[nodiscard]] bool isCancellable() const noexcept override { return false; }

    bool begin(Core::UserFeedback::IProgressReporter& reporter) override {
        if (!request_.map) {
            error_ = "No active map available for cleanup.";
            return false;
        }
        const bool needs_client =
            (request_.kind == MapCleanupKind::InvalidItems ||
             request_.kind == MapCleanupKind::HouseItems);
        if (needs_client && !request_.client_data) {
            error_ = "Client data is required for this cleanup operation.";
            return false;
        }

        result_ = {};
        result_.total_tiles = request_.map->getTileCount();
        house_policy_ = request_.house_policy_override.value_or(
            Domain::resolveFormatRules(request_.map->getFormatProfile()).house_policy);
        house_scratch_ = {};
        chunks_.clear();
        request_.map->forEachChunk([&](const Domain::Chunk* chunk, int16_t z) {
            if (!chunk || chunk->isEmpty()) return;
            chunks_.push_back(Domain::ChunkCoord{
                Domain::floorDivChunk(chunk->world_x),
                Domain::floorDivChunk(chunk->world_y),
                z,
            });
        });
        cursor_ = 0u;
        finalized_ = false;
        reporter.report(0.0f, cleanupTaskStage(request_.kind),
                        std::format("0 / {} chunks", chunks_.size()));
        return true;
    }

    Core::Jobs::TaskStepStatus
    step(Duration budget,
         Core::UserFeedback::IProgressReporter& reporter) override {
        const auto deadline = Clock::now() + budget;
        const char* stage = cleanupTaskStage(request_.kind);
        std::vector<Domain::Chunk*> chunk_scratch;
        std::vector<Domain::Position> pos_scratch;

        while (cursor_ < chunks_.size()) {
            const Domain::ChunkCoord coord = chunks_[cursor_++];
            visitChunkTilesMutable(*request_.map, coord, chunk_scratch,
                                   pos_scratch, [&](Domain::Tile& tile) {
                processTile(tile);
            });

            const float frac = static_cast<float>(cursor_) /
                               static_cast<float>(chunks_.size());
            const float scaled =
                (request_.kind == MapCleanupKind::InvalidZones ||
                 request_.kind == MapCleanupKind::InvalidHouses)
                    ? (frac * 0.95f)
                    : frac;
            reporter.report(
                scaled, stage,
                std::format("{} / {} chunks ({} removed)", cursor_,
                            chunks_.size(), result_.items_removed));
            if (request_.on_progress) {
                request_.on_progress(scaled);
            }
            if (budget <= Duration::zero() || Clock::now() >= deadline) {
                break;
            }
        }

        if (cursor_ < chunks_.size()) {
            return Core::Jobs::TaskStepStatus::Running;
        }

        if (!finalized_) {
            finalized_ = true;
            if (request_.kind == MapCleanupKind::InvalidZones) {
                finalizeInvalidZones(*request_.map, result_);
            } else if (request_.kind == MapCleanupKind::InvalidHouses) {
                finalizeInvalidHouses(*request_.map, house_scratch_, result_);
            }
        }
        reporter.report(1.0f, "Finalizing cleanup...");
        if (request_.on_progress) {
            request_.on_progress(1.0f);
        }
        return Core::Jobs::TaskStepStatus::Completed;
    }

    void cancel() override {
        // Non-cancellable cleanup: publish partial result if shutdown intervened.
        if (request_.result) {
            *request_.result = result_;
        }
    }

    void commit() override {
        if (result_.items_removed > 0u || result_.tiles_removed > 0u) {
            if (request_.history) {
                request_.history->clear();
            }
            request_.map->markChanged();
        }
        if (request_.result) {
            *request_.result = result_;
        }
    }

    [[nodiscard]] std::string error() const override { return error_; }

private:
    void processTile(Domain::Tile& tile) {
        switch (request_.kind) {
        case MapCleanupKind::InvalidItems:
            cleanMatchingItemsOnTile(
                *request_.map, tile,
                [this](const Domain::Item& item) noexcept {
                    const Domain::ItemType* type =
                        request_.client_data->getItemTypeByServerId(
                            item.getServerId());
                    return MapCleanupService::isInvalidOrDeprecatedItem(
                        type, request_.remove_deprecated);
                },
                result_);
            break;
        case MapCleanupKind::HouseItems:
            cleanHouseItemsOnTile(*request_.map, tile, *request_.client_data,
                                  house_policy_, result_);
            break;
        case MapCleanupKind::InvalidZones:
            cleanInvalidZonesOnTile(*request_.map, tile, result_);
            break;
        case MapCleanupKind::InvalidHouses:
            clearInvalidHousesOnTile(*request_.map, tile, house_scratch_,
                                     result_);
            break;
        }
    }

    MapCleanupTaskRequest request_;
    Domain::HouseTilePolicy house_policy_{};
    HouseCleanupScratch house_scratch_;
    std::vector<Domain::ChunkCoord> chunks_;
    size_t cursor_ = 0u;
    bool finalized_ = false;
    CleanupResult result_;
    std::string error_;
};

} // namespace

bool MapCleanupService::isItemDeprecated(const Domain::ItemType* type) noexcept {
    return type != nullptr && type->isDeprecated();
}

bool MapCleanupService::isInvalidOrDeprecatedItem(
    const Domain::ItemType* type,
    bool disallow_deprecated) noexcept {
    return type == nullptr || (disallow_deprecated && type->isDeprecated());
}

bool MapCleanupService::isItemDroppedOnHouseTile(
    const Domain::ItemType* type,
    Domain::HouseTilePolicy house_policy) noexcept {
    if (!type) {
        return false;
    }
    if (Domain::hasFlag(house_policy, Domain::HouseTilePolicy::DropMovables) &&
        type->isMoveable()) {
        return true;
    }
    if (Domain::hasFlag(house_policy,
                        Domain::HouseTilePolicy::DropBedsAndTrashHolders) &&
        (type->isBed() || type->isTrashHolder())) {
        return true;
    }
    return false;
}

bool MapCleanupService::isFlagOnlyTile(const Domain::Tile& tile) noexcept {
    return !tile.hasGround() && tile.getItemCount() == 0u &&
           (tile.getFlags() != Domain::TileFlag::None || tile.isHouseTile());
}

CleanupResult MapCleanupService::cleanInvalidItems(
    Domain::ChunkedMap& map,
    const ClientDataService& client_data,
    ProgressCallback on_progress,
    bool remove_deprecated)
{
    auto result = std::make_shared<CleanupResult>();
    auto task = createCleanupTask({
        .kind = MapCleanupKind::InvalidItems,
        .map = &map,
        .client_data = &client_data,
        .remove_deprecated = remove_deprecated,
        .result = result,
        .on_progress = std::move(on_progress),
    });
    (void)Core::Jobs::runTaskSynchronously(*task);
    return *result;
}

CleanupResult MapCleanupService::cleanHouseItems(
    Domain::ChunkedMap& map,
    const ClientDataService& client_data,
    ProgressCallback on_progress,
    std::optional<Domain::HouseTilePolicy> house_policy_override)
{
    auto result = std::make_shared<CleanupResult>();
    auto task = createCleanupTask({
        .kind = MapCleanupKind::HouseItems,
        .map = &map,
        .client_data = &client_data,
        .house_policy_override = house_policy_override,
        .result = result,
        .on_progress = std::move(on_progress),
    });
    (void)Core::Jobs::runTaskSynchronously(*task);
    return *result;
}

CleanupResult MapCleanupService::cleanInvalidZones(
    Domain::ChunkedMap& map,
    ProgressCallback on_progress)
{
    auto result = std::make_shared<CleanupResult>();
    auto task = createCleanupTask({
        .kind = MapCleanupKind::InvalidZones,
        .map = &map,
        .result = result,
        .on_progress = std::move(on_progress),
    });
    (void)Core::Jobs::runTaskSynchronously(*task);
    return *result;
}

std::unique_ptr<Core::Jobs::ITimeSlicedTask>
MapCleanupService::createCleanupTask(MapCleanupTaskRequest request) {
    return std::make_unique<MapCleanupTask>(std::move(request));
}

} // namespace Services
} // namespace MapEditor
