#include "Services/Map/MapBorderizeService.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionActions.h"
#include "Utils/PositionUtils.h"
#include <chrono>
#include <cstdint>
#include <format>
#include <utility>
#include <vector>

namespace MapEditor::Services {
namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] std::vector<Domain::ChunkCoord>
collectNonEmptyChunks(const Domain::ChunkedMap &map) {
  std::vector<Domain::ChunkCoord> chunks;
  map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
    if (!chunk || chunk->isEmpty()) {
      return;
    }
    chunks.push_back(Domain::ChunkCoord{
        Domain::floorDivChunk(chunk->world_x),
        Domain::floorDivChunk(chunk->world_y),
        z,
    });
  });
  return chunks;
}

class MapGroundBulkTask final : public Core::Jobs::ITimeSlicedTask {
public:
  enum class Mode : uint8_t { Borderize, Randomize };

  MapGroundBulkTask(Mode mode, Domain::ChunkedMap *map,
                    Domain::History::HistoryManager *history,
                    Brushes::BrushRegistry *registry,
                    const ClientDataService *client_data,
                    const BrushSettingsService *brush_settings,
                    std::shared_ptr<MapBorderizeTaskResult> result,
                    std::function<void(std::span<const Domain::Position>)>
                        on_positions_invalidated)
      : mode_(mode), map_(map), history_(history), registry_(registry),
        client_data_(client_data), brush_settings_(brush_settings),
        result_(std::move(result)),
        on_positions_invalidated_(std::move(on_positions_invalidated)) {}

  [[nodiscard]] std::string title() const override {
    return mode_ == Mode::Borderize ? "Borderizing Map" : "Randomizing Map";
  }

  [[nodiscard]] bool isCancellable() const noexcept override { return true; }

  bool begin(Core::UserFeedback::IProgressReporter &reporter) override {
    if (!map_ || !history_ || !registry_) {
      error_ = "Missing map, history manager, or brush registry.";
      return false;
    }

    chunks_ = collectNonEmptyChunks(*map_);
    cursor_ = 0u;
    mutated_tiles_ = 0u;
    mutated_positions_.clear();
    processed_mask_.clear();

    history_->beginOperation(mode_ == Mode::Borderize ? "Borderize map"
                                                      : "Randomize map",
                             Domain::History::ActionType::Other);
    operation_active_ = true;

    const char *stage = mode_ == Mode::Borderize ? "Borderizing ground tiles..."
                                                 : "Randomizing ground tiles...";
    reporter.report(0.0f, stage,
                    std::format("0 / {} chunks", chunks_.size()));
    return true;
  }

  Core::Jobs::TaskStepStatus
  step(Duration budget,
       Core::UserFeedback::IProgressReporter &reporter) override {
    if (reporter.isCancelled()) {
      return Core::Jobs::TaskStepStatus::Cancelled;
    }
    if (cursor_ >= chunks_.size()) {
      reporter.report(1.0f, "Finalizing...");
      return Core::Jobs::TaskStepStatus::Completed;
    }

    const auto deadline = Clock::now() + budget;
    const char *stage = mode_ == Mode::Borderize ? "Borderizing ground tiles..."
                                                 : "Randomizing ground tiles...";
    std::vector<Domain::Position> candidates;
    std::vector<Domain::Position> chunk_mutated;

    while (cursor_ < chunks_.size()) {
      if (reporter.isCancelled()) {
        return Core::Jobs::TaskStepStatus::Cancelled;
      }

      const Domain::ChunkCoord coord = chunks_[cursor_++];
      if (const Domain::Chunk *chunk =
              map_->getChunk(coord.x, coord.y, coord.z);
          chunk && !chunk->isEmpty()) {
        candidates.clear();
        chunk_mutated.clear();

        if (mode_ == Mode::Borderize) {
          collectBorderizeCandidatesForChunk(*chunk, candidates);
          if (!candidates.empty()) {
            const size_t n = Selection::SelectionActions::borderizeTiles(
                *map_, *registry_, candidates, &chunk_mutated,
                {.expand_neighbors = false,
                 .align_structures = false,
                 .borderize_ground = true},
                nullptr, history_, brush_settings_, client_data_);
            mutated_tiles_ += n;
          }
        } else {
          chunk->forEachTile([&](const Domain::Tile *tile) {
            if (tile && tile->hasGround()) {
              candidates.push_back(tile->getPosition());
            }
          });
          if (!candidates.empty()) {
            const size_t n = Selection::SelectionActions::randomizeGroundTiles(
                *map_, *registry_, candidates, client_data_, history_,
                &chunk_mutated);
            mutated_tiles_ += n;
          }
        }

        if (!chunk_mutated.empty()) {
          mutated_positions_.insert(mutated_positions_.end(),
                                    chunk_mutated.begin(), chunk_mutated.end());
        }
      }

      const float frac = static_cast<float>(cursor_) /
                         static_cast<float>(chunks_.size());
      reporter.report(
          frac, stage,
          std::format("{} / {} chunks ({} tiles updated)", cursor_,
                      chunks_.size(), mutated_tiles_));

      if (budget <= Duration::zero() || Clock::now() >= deadline) {
        break;
      }
    }

    return cursor_ >= chunks_.size() ? Core::Jobs::TaskStepStatus::Completed
                                     : Core::Jobs::TaskStepStatus::Running;
  }

  void commit() override {
    if (!operation_active_) {
      return;
    }
    operation_active_ = false;
    if (mutated_tiles_ == 0u) {
      history_->cancelOperation();
    } else {
      map_->markChanged();
      history_->endOperation(map_);
      if (on_positions_invalidated_ && !mutated_positions_.empty()) {
        on_positions_invalidated_(mutated_positions_);
      }
    }
    if (result_) {
      result_->mutated_tiles = mutated_tiles_;
      result_->mutated_positions = mutated_positions_;
      result_->restored_positions.clear();
    }
  }

  void cancel() override {
    if (!operation_active_) {
      return;
    }
    operation_active_ = false;
    std::vector<Domain::Position> restored;
    const Domain::ItemDefinitionStore *item_store =
        client_data_ ? &client_data_->getItemDefinitionStore() : nullptr;
    history_->rollbackOperation(map_, item_store, &restored);

    if (on_positions_invalidated_ && !restored.empty()) {
      on_positions_invalidated_(restored);
    }
    if (result_) {
      result_->mutated_tiles = 0u;
      result_->mutated_positions.clear();
      result_->restored_positions = std::move(restored);
    }
  }

  [[nodiscard]] std::string error() const override { return error_; }

private:
  void collectBorderizeCandidatesForChunk(
      const Domain::Chunk &chunk,
      std::vector<Domain::Position> &candidates) {
    chunk.forEachTile([&](const Domain::Tile *tile) {
      if (!tile) {
        return;
      }
      const Domain::Position pos = tile->getPosition();
      if (processed_mask_.set(pos)) {
        candidates.push_back(pos);
      }
      if (const auto *gb =
              Brushes::GroundBrush::resolveGroundBrush(*registry_, *tile);
          gb && gb->getRules().hasOuterZilchBorderRule()) {
        for (int32_t dy = -1; dy <= 1; ++dy) {
          for (int32_t dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) {
              continue;
            }
            const int64_t nx = static_cast<int64_t>(pos.x) + dx;
            const int64_t ny = static_cast<int64_t>(pos.y) + dy;
            if (!Utils::isWithinMapBounds(*map_, nx, ny, pos.z)) {
              continue;
            }
            const Domain::Position npos(static_cast<int32_t>(nx),
                                        static_cast<int32_t>(ny), pos.z);
            if (!map_->getTile(npos) && processed_mask_.set(npos)) {
              candidates.push_back(npos);
            }
          }
        }
      }
    });
  }

  Mode mode_ = Mode::Borderize;
  Domain::ChunkedMap *map_ = nullptr;
  Domain::History::HistoryManager *history_ = nullptr;
  Brushes::BrushRegistry *registry_ = nullptr;
  const ClientDataService *client_data_ = nullptr;
  const BrushSettingsService *brush_settings_ = nullptr;
  std::shared_ptr<MapBorderizeTaskResult> result_;
  std::function<void(std::span<const Domain::Position>)>
      on_positions_invalidated_;

  std::vector<Domain::ChunkCoord> chunks_;
  size_t cursor_ = 0u;
  size_t mutated_tiles_ = 0u;
  std::vector<Domain::Position> mutated_positions_;
  Domain::ChunkTileMask processed_mask_;
  bool operation_active_ = false;
  std::string error_;
};

} // namespace

size_t MapBorderizeService::borderizeMap(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    Brushes::BrushRegistry &registry, const ClientDataService *client_data,
    const BrushSettingsService *brush_settings,
    std::vector<Domain::Position> *out_mutated_tiles) {
  auto result = std::make_shared<MapBorderizeTaskResult>();
  auto task = createBorderizeMapTask({
      .map = &map,
      .history = &history,
      .registry = &registry,
      .client_data = client_data,
      .brush_settings = brush_settings,
      .result = result,
  });
  if (Core::Jobs::runTaskSynchronously(*task) !=
      Core::Jobs::TaskStepStatus::Completed) {
    return 0;
  }
  if (out_mutated_tiles && !result->mutated_positions.empty()) {
    out_mutated_tiles->insert(out_mutated_tiles->end(),
                              result->mutated_positions.begin(),
                              result->mutated_positions.end());
  }
  return result->mutated_tiles;
}

size_t MapBorderizeService::randomizeMap(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    Brushes::BrushRegistry &registry, const ClientDataService *client_data,
    std::vector<Domain::Position> *out_mutated_tiles) {
  auto result = std::make_shared<MapBorderizeTaskResult>();
  auto task = createRandomizeMapTask({
      .map = &map,
      .history = &history,
      .registry = &registry,
      .client_data = client_data,
      .result = result,
  });
  if (Core::Jobs::runTaskSynchronously(*task) !=
      Core::Jobs::TaskStepStatus::Completed) {
    return 0;
  }
  if (out_mutated_tiles && !result->mutated_positions.empty()) {
    out_mutated_tiles->insert(out_mutated_tiles->end(),
                              result->mutated_positions.begin(),
                              result->mutated_positions.end());
  }
  return result->mutated_tiles;
}

std::unique_ptr<Core::Jobs::ITimeSlicedTask>
MapBorderizeService::createBorderizeMapTask(BorderizeMapTaskRequest request) {
  return std::make_unique<MapGroundBulkTask>(
      MapGroundBulkTask::Mode::Borderize, request.map, request.history,
      request.registry, request.client_data, request.brush_settings,
      std::move(request.result), std::move(request.on_positions_invalidated));
}

std::unique_ptr<Core::Jobs::ITimeSlicedTask>
MapBorderizeService::createRandomizeMapTask(RandomizeMapTaskRequest request) {
  return std::make_unique<MapGroundBulkTask>(
      MapGroundBulkTask::Mode::Randomize, request.map, request.history,
      request.registry, request.client_data, nullptr,
      std::move(request.result), std::move(request.on_positions_invalidated));
}

} // namespace MapEditor::Services
