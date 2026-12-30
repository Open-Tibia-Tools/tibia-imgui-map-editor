#pragma once

#include "Domain/FormatRules.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Services/Map/SpawnValidatorService.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services {

class ClientDataService;

enum class SpawnValidatorTaskState : uint8_t {
  Idle = 0,
  Running = 1,
  Finished = 2,
  Cancelled = 3,
};

struct SpawnScanProgress {
  size_t chunks_scanned = 0;
  size_t chunks_total = 0;
  size_t issues_found = 0;
  bool active = false;

  [[nodiscard]] float fraction() const noexcept {
    if (chunks_total == 0u) {
      return active ? 0.0f : 1.0f;
    }
    return static_cast<float>(chunks_scanned) /
           static_cast<float>(chunks_total);
  }
};

/**
 * Non-blocking chunk-sliced spawn validator scanner stepped per frame by
 * SpawnValidatorDialog (extracted from SpawnValidatorService to keep files
 * cohesive and well below the 750-line cap).
 */
class SpawnValidatorTask {
public:
  static constexpr std::chrono::milliseconds kDefaultStepBudget{12};

  SpawnValidatorTask() = default;

  void start(const Domain::ChunkedMap &map,
             const ClientDataService *client_data,
             const SpawnValidationSettings &settings = {});

  void start(const Domain::ChunkedMap &map,
             const ClientDataService *client_data,
             const Domain::EffectiveFormatRules &rules,
             const SpawnValidationSettings &settings = {});

  /**
   * Advances scanning up to `budget` (default 12 ms).
   * When `budget <= 0`, processes exactly 1 chunk (deterministic test mode).
   * Returns true once the scan reaches Finished (or is not Running).
   */
  [[nodiscard]] bool
  step(std::chrono::steady_clock::duration budget = kDefaultStepBudget);

  void cancel() noexcept;
  void reset() noexcept;

  [[nodiscard]] SpawnValidatorTaskState state() const noexcept {
    return state_;
  }
  [[nodiscard]] bool isRunning() const noexcept {
    return state_ == SpawnValidatorTaskState::Running;
  }
  [[nodiscard]] bool isFinished() const noexcept {
    return state_ == SpawnValidatorTaskState::Finished;
  }
  [[nodiscard]] bool isCancelled() const noexcept {
    return state_ == SpawnValidatorTaskState::Cancelled;
  }
  [[nodiscard]] SpawnScanProgress getProgress() const noexcept;

  [[nodiscard]] const std::vector<SpawnIssue> &getIssues() const noexcept {
    return accum_.issues;
  }
  [[nodiscard]] std::vector<SpawnIssue> takeIssues();

private:
  SpawnValidatorTaskState state_ = SpawnValidatorTaskState::Idle;
  const Domain::ChunkedMap *map_ = nullptr;
  const ClientDataService *client_data_ = nullptr;
  SpawnValidationSettings settings_{};
  int32_t min_time_ = Config::Spawn::MIN_SPAWN_TIME;
  int32_t max_time_ = Config::Spawn::MAX_SPAWN_TIME;

  std::vector<Domain::ChunkCoord> chunks_;
  size_t cursor_ = 0u;
  SpawnScanAccumulator accum_{};
};

} // namespace MapEditor::Services
