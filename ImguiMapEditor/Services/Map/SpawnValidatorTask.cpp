#include "Services/Map/SpawnValidatorTask.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"

#include <algorithm>
#include <utility>

namespace MapEditor::Services {

void SpawnValidatorTask::start(const Domain::ChunkedMap &map,
                               const ClientDataService *client_data,
                               const SpawnValidationSettings &settings) {
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      map.getFormatProfile(), nullptr, map.getVersion().items_major_version,
      map.getVersion().items_minor_version);
  start(map, client_data, rules, settings);
}

void SpawnValidatorTask::start(const Domain::ChunkedMap &map,
                               const ClientDataService *client_data,
                               const Domain::EffectiveFormatRules &rules,
                               const SpawnValidationSettings &settings) {
  reset();
  map_ = &map;
  client_data_ = client_data;
  settings_ = settings;
  const auto [min_t, max_t] =
      SpawnValidatorService::resolveSpawntimeRange(rules, settings_);
  min_time_ = min_t;
  max_time_ = max_t;

  map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
    if (!chunk || chunk->isEmpty()) {
      return;
    }
    chunks_.push_back(Domain::ChunkCoord{
        Domain::floorDivChunk(chunk->world_x),
        Domain::floorDivChunk(chunk->world_y),
        z,
    });
  });

  state_ = SpawnValidatorTaskState::Running;
}

bool SpawnValidatorTask::step(std::chrono::steady_clock::duration budget) {
  if (state_ != SpawnValidatorTaskState::Running) {
    return true;
  }
  if (!map_) {
    state_ = SpawnValidatorTaskState::Cancelled;
    return true;
  }

  using Clock = std::chrono::steady_clock;
  const auto deadline = Clock::now() + budget;
  std::vector<const Domain::Tile *> chunk_spawns;

  while (cursor_ < chunks_.size()) {
    const Domain::ChunkCoord coord = chunks_[cursor_++];
    if (const Domain::Chunk *chunk =
            map_->getChunk(coord.x, coord.y, coord.z);
        chunk && chunk->hasSpawns()) {
      chunk_spawns.clear();
      for (const Domain::Tile *tile : chunk->getSpawnTiles()) {
        if (tile && tile->getSpawn()) {
          chunk_spawns.push_back(tile);
        }
      }
      std::sort(chunk_spawns.begin(), chunk_spawns.end(),
                [](const Domain::Tile *a, const Domain::Tile *b) noexcept {
                  return a->getPosition() < b->getPosition();
                });
      for (const Domain::Tile *tile : chunk_spawns) {
        SpawnValidatorService::inspectSpawnArea(
            *map_, client_data_, settings_, min_time_, max_time_,
            tile->getPosition(), *tile->getSpawn(), accum_);
      }
    }

    if (budget <= Clock::duration::zero() || Clock::now() >= deadline) {
      break;
    }
  }

  if (cursor_ >= chunks_.size()) {
    state_ = SpawnValidatorTaskState::Finished;
    return true;
  }
  return false;
}

void SpawnValidatorTask::cancel() noexcept {
  if (state_ == SpawnValidatorTaskState::Running) {
    state_ = SpawnValidatorTaskState::Cancelled;
  }
  map_ = nullptr;
  client_data_ = nullptr;
  chunks_.clear();
  cursor_ = 0u;
}

void SpawnValidatorTask::reset() noexcept {
  state_ = SpawnValidatorTaskState::Idle;
  map_ = nullptr;
  client_data_ = nullptr;
  chunks_.clear();
  cursor_ = 0u;
  accum_ = {};
}

SpawnScanProgress SpawnValidatorTask::getProgress() const noexcept {
  return SpawnScanProgress{
      .chunks_scanned = cursor_,
      .chunks_total = chunks_.size(),
      .issues_found = accum_.issues.size(),
      .active = (state_ == SpawnValidatorTaskState::Running),
  };
}

std::vector<SpawnIssue> SpawnValidatorTask::takeIssues() {
  std::vector<SpawnIssue> out = std::move(accum_.issues);
  accum_.issues.clear();
  return out;
}

} // namespace MapEditor::Services
