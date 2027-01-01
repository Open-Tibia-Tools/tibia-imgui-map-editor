#include "Services/Map/UnreachableTilesService.h"

#include "Core/Config.h"
#include "Core/FlatHashMap.h"
#include "Core/FloorIterator.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionFilter.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapBackupService.h"
#include "Services/Selection/SelectionService.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <span>
#include <spdlog/spdlog.h>
#include <utility>
#include <vector>

namespace MapEditor::Services {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int32_t kUndergroundFloorWindow = 2;
constexpr uint16_t kSurfaceFloorMask = 0x00FFu;
constexpr uint32_t kFullRowMask = 0xFFFFFFFFu;
constexpr int32_t kChunkSize = Domain::Chunk::SIZE;

[[nodiscard]] const Domain::ItemType *
resolveItemDefinition(const Domain::Item &item,
                      const ClientDataService *client_data) noexcept {
  if (client_data) {
    return client_data->getItemTypeByServerId(item.getServerId());
  }
  return item.getType();
}

[[nodiscard]] bool hasTileContent(const Domain::ChunkedMap &map,
                                  const Domain::Tile &tile) noexcept {
  if (tile.hasSerializableContent() || tile.isHouseExit()) {
    return true;
  }
  if (const auto *zone_store = map.getZoneStore();
      zone_store && zone_store->hasDataAt(tile.getPosition())) {
    return true;
  }
  return false;
}

[[nodiscard]] bool floorMatchesScope(int16_t z,
                                     UnreachableFloorScope scope) noexcept {
  const bool is_surface = (z <= Config::Map::GROUND_LAYER);
  switch (scope) {
  case UnreachableFloorScope::All:
    return true;
  case UnreachableFloorScope::SurfaceOnly:
    return is_surface;
  case UnreachableFloorScope::UndergroundOnly:
    return !is_surface;
  }
  return true;
}

[[nodiscard]] uint64_t packChunkColumnKey(int32_t cx, int32_t cy) noexcept {
  return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
         static_cast<uint64_t>(static_cast<uint32_t>(cy));
}

[[nodiscard]] int32_t computeFloorProjectionDelta(int16_t tile_z,
                                                  int16_t viewer_z) noexcept {
  if (tile_z > Config::Map::GROUND_LAYER ||
      viewer_z > Config::Map::GROUND_LAYER) {
    return 0;
  }
  const float viewer_offset =
      Core::FloorIterator::getFloorOffset(viewer_z, viewer_z);
  const float tile_offset =
      Core::FloorIterator::getFloorOffset(viewer_z, tile_z);
  return static_cast<int32_t>(
      std::lround((viewer_offset - tile_offset) / Config::Rendering::TILE_SIZE));
}

[[nodiscard]] uint32_t rowBitRangeMask(int32_t local_x0,
                                       int32_t local_x1) noexcept {
  const uint32_t width = static_cast<uint32_t>(local_x1 - local_x0 + 1);
  if (width >= static_cast<uint32_t>(kChunkSize)) {
    return kFullRowMask;
  }
  return ((uint32_t{1} << width) - uint32_t{1})
         << static_cast<uint32_t>(local_x0);
}

struct WalkableChunkRows {
  std::array<uint32_t, kChunkSize> rows{};
  uint32_t walkable_count = 0u;

  void set(int32_t local_x, int32_t local_y) noexcept {
    const uint32_t bit = uint32_t{1} << static_cast<uint32_t>(local_x);
    if ((rows[static_cast<size_t>(local_y)] & bit) == 0u) {
      rows[static_cast<size_t>(local_y)] |= bit;
      ++walkable_count;
    }
  }

  [[nodiscard]] bool has(int32_t local_x, int32_t local_y) const noexcept {
    return (rows[static_cast<size_t>(local_y)] &
            (uint32_t{1} << static_cast<uint32_t>(local_x))) != 0u;
  }

  [[nodiscard]] bool intersectsRect(int32_t local_x0, int32_t local_y0,
                                    int32_t local_x1,
                                    int32_t local_y1) const noexcept {
    const uint32_t mask = rowBitRangeMask(local_x0, local_x1);
    for (int32_t ly = local_y0; ly <= local_y1; ++ly) {
      if ((rows[static_cast<size_t>(ly)] & mask) != 0u) {
        return true;
      }
    }
    return false;
  }
};

struct CandidateFloorWindow {
  uint16_t mask = 0u;
  int32_t min_dz = 0;
  int32_t max_dz = 0;
};

[[nodiscard]] CandidateFloorWindow
computeCandidateFloorWindow(int16_t z, bool multi_floor) noexcept {
  CandidateFloorWindow out{};
  if (!multi_floor) {
    out.mask = static_cast<uint16_t>(uint16_t{1u} << z);
    return out;
  }
  if (z <= Config::Map::GROUND_LAYER) {
    out.mask = kSurfaceFloorMask;
    out.min_dz = computeFloorProjectionDelta(z, Config::Map::GROUND_LAYER);
    out.max_dz = computeFloorProjectionDelta(z, Config::Map::MIN_FLOOR);
    return out;
  }
  const int16_t min_z = static_cast<int16_t>(
      std::max<int32_t>(Config::Map::GROUND_LAYER + 1,
                        static_cast<int32_t>(z) - kUndergroundFloorWindow));
  const int16_t max_z = static_cast<int16_t>(
      std::min<int32_t>(Config::Map::MAX_FLOOR,
                        static_cast<int32_t>(z) + kUndergroundFloorWindow));
  for (int16_t wz = min_z; wz <= max_z; ++wz) {
    out.mask |= static_cast<uint16_t>(uint16_t{1u} << wz);
  }
  return out;
}

class FindUnreachableTilesTask final : public Core::Jobs::ITimeSlicedTask {
public:
  explicit FindUnreachableTilesTask(FindUnreachableTilesRequest request)
      : request_(std::move(request)) {}

  [[nodiscard]] std::string title() const override {
    return "Analyzing Unreachable Tiles";
  }

  [[nodiscard]] bool isCancellable() const noexcept override { return true; }

  bool begin(Core::UserFeedback::IProgressReporter &reporter) override {
    if (!request_.map) {
      error_ = "No active map available for unreachable tile analysis.";
      return false;
    }

    const int32_t vp_w = std::clamp(request_.settings.viewport_width, 1, 1000);
    const int32_t vp_h = std::clamp(request_.settings.viewport_height, 1, 1000);
    const int32_t margin = std::clamp(request_.settings.safety_margin, 0, 100);
    rx_ = std::max(1, (vp_w / 2) + margin);
    ry_ = std::max(1, (vp_h / 2) + margin);

    chunks_ = request_.map->collectNonEmptyChunkCoords();
    walkable_column_masks_.clear();
    walkable_chunk_rows_.clear();
    walkable_column_masks_.reserve(chunks_.size());
    walkable_chunk_rows_.reserve(chunks_.size());
    result_ = {};
    cursor_ = 0u;
    phase_ = Phase::IndexWalkable;

    reporter.report(0.0f, "Indexing walkable viewpoints...",
                    std::format("0 / {} chunks", chunks_.size()));
    return true;
  }

  Core::Jobs::TaskStepStatus
  step(Duration budget,
       Core::UserFeedback::IProgressReporter &reporter) override {
    if (reporter.isCancelled()) {
      return Core::Jobs::TaskStepStatus::Cancelled;
    }

    const auto deadline = Clock::now() + budget;
    while (true) {
      if (reporter.isCancelled()) {
        return Core::Jobs::TaskStepStatus::Cancelled;
      }

      if (phase_ == Phase::IndexWalkable) {
        if (cursor_ >= chunks_.size()) {
          phase_ = Phase::EvaluateVisibility;
          cursor_ = 0u;
          continue;
        }
        indexChunk(chunks_[cursor_++]);
        const float frac = chunks_.empty()
                               ? 0.2f
                               : (0.2f * static_cast<float>(cursor_) /
                                  static_cast<float>(chunks_.size()));
        reporter.report(frac, "Indexing walkable viewpoints...",
                        std::format("{} / {} chunks ({} walkable)", cursor_,
                                    chunks_.size(),
                                    result_.walkable_viewpoints));
      } else {
        if (cursor_ >= chunks_.size()) {
          reporter.report(1.0f, "Analysis complete.");
          return Core::Jobs::TaskStepStatus::Completed;
        }
        evaluateChunk(chunks_[cursor_++]);
        const float frac = chunks_.empty()
                               ? 1.0f
                               : (0.2f + 0.8f * static_cast<float>(cursor_) /
                                             static_cast<float>(chunks_.size()));
        reporter.report(
            frac, "Checking tile visibility...",
            std::format("{} / {} chunks ({} unreachable)", cursor_,
                        chunks_.size(), result_.positions_to_remove.size()));
      }

      if (budget <= Duration::zero() || Clock::now() >= deadline) {
        break;
      }
    }

    return Core::Jobs::TaskStepStatus::Running;
  }

  void cancel() override {
    if (request_.result) {
      *request_.result = {};
    }
  }

  void commit() override {
    spdlog::info(
        "UnreachableTilesService: analysis complete (checked={}, walkable={}, "
        "non_walkable={}, unreachable={}, rx={}, ry={}).",
        result_.total_tiles_checked, result_.walkable_viewpoints,
        result_.non_walkable_checked, result_.positions_to_remove.size(), rx_,
        ry_);
    if (request_.result) {
      *request_.result = std::move(result_);
    }
  }

  [[nodiscard]] std::string error() const override { return error_; }

private:
  enum class Phase : uint8_t { IndexWalkable, EvaluateVisibility };

  void indexChunk(const Domain::ChunkCoord &coord) {
    const Domain::Chunk *chunk =
        request_.map->getChunk(coord.x, coord.y, coord.z);
    if (!chunk || chunk->isEmpty()) {
      return;
    }

    WalkableChunkRows rows{};
    chunk->forEachTileWithCoords(
        [&](const Domain::Tile *tile, int local_x, int local_y) {
          if (!tile) {
            return;
          }
          if (UnreachableTilesService::isWalkableViewpoint(
                  tile, request_.client_data)) {
            rows.set(local_x, local_y);
            ++result_.walkable_viewpoints;
          } else if (hasTileContent(*request_.map, *tile)) {
            ++result_.non_walkable_checked;
          }
        });

    if (rows.walkable_count > 0u) {
      const uint64_t ckey = Domain::packChunkKey(coord.x, coord.y, coord.z);
      walkable_chunk_rows_[ckey] = rows;
      const uint64_t col_key = packChunkColumnKey(coord.x, coord.y);
      uint16_t &col_mask = walkable_column_masks_[col_key];
      col_mask |= static_cast<uint16_t>(uint16_t{1u} << coord.z);
    }
  }

  [[nodiscard]] bool hasAnyWalkableInChunkRange(int32_t min_x, int32_t min_y,
                                                int32_t max_x, int32_t max_y,
                                                uint16_t floor_mask) const noexcept {
    const int32_t cx_min = Domain::floorDivChunk(min_x);
    const int32_t cx_max = Domain::floorDivChunk(max_x);
    const int32_t cy_min = Domain::floorDivChunk(min_y);
    const int32_t cy_max = Domain::floorDivChunk(max_y);
    for (int32_t cy = cy_min; cy <= cy_max; ++cy) {
      for (int32_t cx = cx_min; cx <= cx_max; ++cx) {
        const uint16_t *mask =
            walkable_column_masks_.find(packChunkColumnKey(cx, cy));
        if (mask && (*mask & floor_mask) != 0u) {
          return true;
        }
      }
    }
    return false;
  }

  [[nodiscard]] bool hasWalkableInWorldRect(int64_t raw_min_x, int64_t raw_min_y,
                                            int64_t raw_max_x, int64_t raw_max_y,
                                            int16_t floor_z) const noexcept {
    constexpr int64_t kIntMin = std::numeric_limits<int32_t>::min();
    constexpr int64_t kIntMax = std::numeric_limits<int32_t>::max();
    if (raw_max_x < kIntMin || raw_min_x > kIntMax || raw_max_y < kIntMin ||
        raw_min_y > kIntMax) {
      return false;
    }
    const int32_t min_x = static_cast<int32_t>(std::max(raw_min_x, kIntMin));
    const int32_t min_y = static_cast<int32_t>(std::max(raw_min_y, kIntMin));
    const int32_t max_x = static_cast<int32_t>(std::min(raw_max_x, kIntMax));
    const int32_t max_y = static_cast<int32_t>(std::min(raw_max_y, kIntMax));

    const int32_t cx_min = Domain::floorDivChunk(min_x);
    const int32_t cx_max = Domain::floorDivChunk(max_x);
    const int32_t cy_min = Domain::floorDivChunk(min_y);
    const int32_t cy_max = Domain::floorDivChunk(max_y);

    for (int32_t cy = cy_min; cy <= cy_max; ++cy) {
      const int32_t chunk_y0 = cy * kChunkSize;
      const int32_t ly0 = std::max(0, min_y - chunk_y0);
      const int32_t ly1 = std::min(kChunkSize - 1, max_y - chunk_y0);
      for (int32_t cx = cx_min; cx <= cx_max; ++cx) {
        const WalkableChunkRows *rows =
            walkable_chunk_rows_.find(Domain::packChunkKey(cx, cy, floor_z));
        if (!rows) {
          continue;
        }
        const int32_t chunk_x0 = cx * kChunkSize;
        const int32_t lx0 = std::max(0, min_x - chunk_x0);
        const int32_t lx1 = std::min(kChunkSize - 1, max_x - chunk_x0);
        if (rows->intersectsRect(lx0, ly0, lx1, ly1)) {
          return true;
        }
      }
    }
    return false;
  }

  [[nodiscard]] bool isVisibleFromAnyWalkable(
      const Domain::Position &pos,
      const CandidateFloorWindow &window) const noexcept {
    for (int16_t wz = Config::Map::MIN_FLOOR; wz <= Config::Map::MAX_FLOOR;
         ++wz) {
      if ((window.mask & static_cast<uint16_t>(uint16_t{1u} << wz)) == 0u) {
        continue;
      }
      const int64_t dz = computeFloorProjectionDelta(pos.z, wz);
      const int64_t px = static_cast<int64_t>(pos.x) + dz;
      const int64_t py = static_cast<int64_t>(pos.y) + dz;
      if (hasWalkableInWorldRect(px - rx_, py - ry_, px + rx_, py + ry_, wz)) {
        return true;
      }
    }
    return false;
  }

  void evaluateChunk(const Domain::ChunkCoord &coord) {
    if (!floorMatchesScope(coord.z, request_.settings.floor_scope)) {
      return;
    }
    const Domain::Chunk *chunk =
        request_.map->getChunk(coord.x, coord.y, coord.z);
    if (!chunk || chunk->isEmpty()) {
      return;
    }

    const WalkableChunkRows *self_rows = walkable_chunk_rows_.find(
        Domain::packChunkKey(coord.x, coord.y, coord.z));
    if (self_rows &&
        self_rows->walkable_count ==
            static_cast<uint32_t>(Domain::Chunk::TILE_COUNT)) {
      result_.total_tiles_checked +=
          static_cast<uint64_t>(Domain::Chunk::TILE_COUNT);
      return;
    }

    const CandidateFloorWindow window =
        computeCandidateFloorWindow(coord.z, request_.settings.multi_floor);
    const int64_t base_x = static_cast<int64_t>(coord.x) * kChunkSize;
    const int64_t base_y = static_cast<int64_t>(coord.y) * kChunkSize;
    const int64_t qmin_x = base_x + window.min_dz - rx_;
    const int64_t qmax_x = base_x + (kChunkSize - 1) + window.max_dz + rx_;
    const int64_t qmin_y = base_y + window.min_dz - ry_;
    const int64_t qmax_y = base_y + (kChunkSize - 1) + window.max_dz + ry_;

    const bool has_candidate_in_range =
        hasAnyWalkableInChunkRange(
            static_cast<int32_t>(std::max<int64_t>(
                qmin_x, std::numeric_limits<int32_t>::min())),
            static_cast<int32_t>(std::max<int64_t>(
                qmin_y, std::numeric_limits<int32_t>::min())),
            static_cast<int32_t>(std::min<int64_t>(
                qmax_x, std::numeric_limits<int32_t>::max())),
            static_cast<int32_t>(std::min<int64_t>(
                qmax_y, std::numeric_limits<int32_t>::max())),
            window.mask);

    chunk->forEachTileWithCoords(
        [&](const Domain::Tile *tile, int local_x, int local_y) {
          if (!tile || !hasTileContent(*request_.map, *tile)) {
            return;
          }
          ++result_.total_tiles_checked;
          if (self_rows && self_rows->has(local_x, local_y)) {
            return;
          }
          const Domain::Position pos = tile->getPosition();
          if (!has_candidate_in_range ||
              !isVisibleFromAnyWalkable(pos, window)) {
            result_.positions_to_remove.push_back(pos);
          }
        });
  }

  FindUnreachableTilesRequest request_;
  int32_t rx_ = 9;
  int32_t ry_ = 7;
  std::vector<Domain::ChunkCoord> chunks_;
  Core::FlatHashMap<uint64_t, uint16_t> walkable_column_masks_;
  Core::FlatHashMap<uint64_t, WalkableChunkRows> walkable_chunk_rows_;
  Phase phase_ = Phase::IndexWalkable;
  size_t cursor_ = 0u;
  UnreachableTilesAnalysisResult result_;
  std::string error_;
};

class RemoveUnreachableTilesTask final : public Core::Jobs::ITimeSlicedTask {
public:
  explicit RemoveUnreachableTilesTask(RemoveUnreachableTilesRequest request)
      : request_(std::move(request)) {}

  [[nodiscard]] std::string title() const override {
    return "Removing Unreachable Tiles";
  }

  [[nodiscard]] bool isCancellable() const noexcept override { return true; }

  bool begin(Core::UserFeedback::IProgressReporter &reporter) override {
    if (!request_.map || !request_.history) {
      error_ = "Missing active map or history manager for tile removal.";
      return false;
    }

    cursor_ = 0u;
    removed_positions_.clear();
    removed_positions_.reserve(request_.positions_to_remove.size());

    request_.history->beginOperation("Remove Unreachable Tiles",
                                     Domain::History::ActionType::Delete,
                                     request_.selection);
    request_.history->reserveTiles(request_.positions_to_remove.size());
    operation_active_ = true;

    reporter.report(
        0.0f, "Removing unreachable tiles...",
        std::format("0 / {} tiles", request_.positions_to_remove.size()));
    return true;
  }

  Core::Jobs::TaskStepStatus
  step(Duration budget,
       Core::UserFeedback::IProgressReporter &reporter) override {
    if (reporter.isCancelled()) {
      return Core::Jobs::TaskStepStatus::Cancelled;
    }

    const size_t total = request_.positions_to_remove.size();
    const auto deadline = Clock::now() + budget;

    while (cursor_ < total) {
      if (reporter.isCancelled()) {
        return Core::Jobs::TaskStepStatus::Cancelled;
      }

      const Domain::Position pos = request_.positions_to_remove[cursor_++];
      if (const Domain::Tile *tile = request_.map->getTile(pos)) {
        request_.history->recordTileBefore(pos, tile);
        if (auto *zone_store = request_.map->getZoneStore();
            zone_store && zone_store->hasDataAt(pos)) {
          request_.history->recordZonePositionBefore(request_.map, pos);
          zone_store->clearPositions(std::span{&pos, 1});
        }
        if (const uint32_t house_id = tile->getHouseId(); house_id != 0u) {
          request_.map->removeHouseTile(house_id, pos);
        }
        if (tile->isHouseExit()) {
          for (uint32_t exit_id : tile->getHouseExitIds()) {
            if (Domain::House *h = request_.map->getHouse(exit_id);
                h && h->entry_position == pos) {
              request_.history->recordHouseExitBefore(request_.map, exit_id);
              h->entry_position = {};
            }
          }
        }
        (void)request_.map->removeTile(pos);
        removed_positions_.push_back(pos);
      }

      if ((cursor_ & 0xFFu) == 0u || cursor_ == total) {
        const float frac = total == 0u
                               ? 1.0f
                               : (static_cast<float>(cursor_) /
                                  static_cast<float>(total));
        reporter.report(frac, "Removing unreachable tiles...",
                        std::format("{} / {} tiles", cursor_, total));
      }
      if (budget <= Duration::zero() || Clock::now() >= deadline) {
        break;
      }
    }

    return cursor_ >= total ? Core::Jobs::TaskStepStatus::Completed
                            : Core::Jobs::TaskStepStatus::Running;
  }

  void commit() override {
    if (!operation_active_) {
      return;
    }
    operation_active_ = false;

    UnreachableTilesRemoveResult res{};
    res.unreachable_tiles_found = request_.positions_to_remove.size();
    res.tiles_removed = removed_positions_.size();

    if (!removed_positions_.empty()) {
      if (request_.selection && !request_.selection->isEmpty()) {
        Selection::SelectionService::BatchScope batch(*request_.selection);
        for (const Domain::Position &pos : removed_positions_) {
          if (request_.selection->hasSelectionAt(pos)) {
            request_.selection->deselectAt(
                pos, Domain::Selection::SelectionFilter::all());
          }
        }
      }
      request_.map->markChanged();
      request_.history->endOperation(request_.map, request_.selection);
      if (request_.on_positions_invalidated) {
        request_.on_positions_invalidated(removed_positions_);
      }
      res.affected_positions = std::move(removed_positions_);
    } else {
      request_.history->cancelOperation();
    }

    spdlog::info("UnreachableTilesService: removed {} unreachable tile(s).",
                 res.tiles_removed);
    if (request_.result) {
      *request_.result = std::move(res);
    }
  }

  void cancel() override {
    if (!operation_active_) {
      return;
    }
    operation_active_ = false;

    std::vector<Domain::Position> restored;
    const Domain::ItemDefinitionStore *item_store =
        request_.client_data ? &request_.client_data->getItemDefinitionStore()
                             : nullptr;
    request_.history->rollbackOperation(request_.map, item_store, &restored);

    if (request_.on_positions_invalidated && !restored.empty()) {
      request_.on_positions_invalidated(restored);
    }
    if (request_.result) {
      UnreachableTilesRemoveResult res{};
      res.unreachable_tiles_found = request_.positions_to_remove.size();
      *request_.result = std::move(res);
    }
  }

  [[nodiscard]] std::string error() const override { return error_; }

private:
  RemoveUnreachableTilesRequest request_;
  size_t cursor_ = 0u;
  std::vector<Domain::Position> removed_positions_;
  bool operation_active_ = false;
  std::string error_;
};

} // namespace

bool UnreachableTilesService::isWalkableViewpoint(
    const Domain::Tile *tile,
    const ClientDataService *client_data) noexcept {
  if (!tile || !tile->hasGround() || tile->isEmpty()) {
    return false;
  }
  const Domain::Item *ground = tile->getGround();
  if (!ground) {
    return false;
  }
  const Domain::ItemType *ground_def =
      resolveItemDefinition(*ground, client_data);
  if (!ground_def || !ground_def->isGround() ||
      !ground_def->hasFlag(Domain::ItemFlag::FullTile) ||
      ground_def->isBlocking() ||
      ground_def->hasFlag(Domain::ItemFlag::BlockPathfinder) ||
      ground_def->isTrashHolder()) {
    return false;
  }
  for (const auto &item : tile->getItems()) {
    if (!item) {
      continue;
    }
    const Domain::ItemType *item_def =
        resolveItemDefinition(*item, client_data);
    if (item_def && (item_def->isBlocking() ||
                     item_def->hasFlag(Domain::ItemFlag::BlockPathfinder) ||
                     item_def->isWall() || item_def->isTrashHolder())) {
      return false;
    }
  }
  return true;
}

std::unique_ptr<Core::Jobs::ITimeSlicedTask>
UnreachableTilesService::createFindTask(FindUnreachableTilesRequest request) {
  return std::make_unique<FindUnreachableTilesTask>(std::move(request));
}

std::unique_ptr<Core::Jobs::ITimeSlicedTask>
UnreachableTilesService::createRemoveTask(
    RemoveUnreachableTilesRequest request) {
  return std::make_unique<RemoveUnreachableTilesTask>(std::move(request));
}

UnreachableTilesAnalysisResult UnreachableTilesService::findUnreachableTiles(
    const Domain::ChunkedMap &map, const UnreachableTilesSettings &settings,
    const ClientDataService *client_data,
    std::function<void(int)> on_progress) {
  auto result = std::make_shared<UnreachableTilesAnalysisResult>();
  auto task = createFindTask({
      .map = &map,
      .client_data = client_data,
      .settings = settings,
      .result = result,
  });
  (void)Core::Jobs::runTaskSynchronously(*task, std::move(on_progress));
  return *result;
}

UnreachableTilesRemoveResult UnreachableTilesService::removeUnreachableTiles(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    Selection::SelectionService *selection,
    std::vector<Domain::Position> positions_to_remove,
    const ClientDataService *client_data,
    std::function<void(int)> on_progress) {
  auto result = std::make_shared<UnreachableTilesRemoveResult>();
  auto task = createRemoveTask({
      .map = &map,
      .history = &history,
      .selection = selection,
      .client_data = client_data,
      .positions_to_remove = std::move(positions_to_remove),
      .result = result,
  });
  (void)Core::Jobs::runTaskSynchronously(*task, std::move(on_progress));
  return *result;
}

UnreachableTilesRemoveResult UnreachableTilesService::cleanUnreachableTiles(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    Selection::SelectionService *selection,
    const UnreachableTilesSettings &settings,
    const ClientDataService *client_data,
    const Domain::ClientVersion *client_version,
    const IO::ZoneCodecRegistry *zone_codecs,
    const std::filesystem::path &source_path,
    std::function<void(int)> on_progress) {
  UnreachableTilesAnalysisResult analysis =
      findUnreachableTiles(map, settings, client_data, on_progress);
  UnreachableTilesRemoveResult final_res{};
  final_res.total_tiles_checked = analysis.total_tiles_checked;
  final_res.unreachable_tiles_found = analysis.positions_to_remove.size();
  if (analysis.positions_to_remove.empty()) {
    return final_res;
  }

  bool backup_created = false;
  bool backup_skipped_unnamed = false;
  std::filesystem::path backup_path;
  if (settings.create_backup) {
    const SnapshotResult snap = MapBackupService::createSnapshot(
        map,
        SnapshotOptions{
            .source_path = source_path,
            .operation_tag = "unreachable_clean",
            .client_data = client_data,
            .client_version = client_version,
            .zone_codecs = zone_codecs,
        });
    if (snap.skipped) {
      backup_skipped_unnamed = true;
    } else if (!snap.success) {
      final_res.error_message = snap.error;
      return final_res;
    } else {
      backup_created = true;
      backup_path = snap.backup_path;
    }
  }

  final_res = removeUnreachableTiles(map, history, selection,
                                     std::move(analysis.positions_to_remove),
                                     client_data, std::move(on_progress));
  final_res.total_tiles_checked = analysis.total_tiles_checked;
  final_res.backup_created = backup_created;
  final_res.backup_skipped_unnamed = backup_skipped_unnamed;
  final_res.backup_path = std::move(backup_path);
  return final_res;
}

} // namespace MapEditor::Services
