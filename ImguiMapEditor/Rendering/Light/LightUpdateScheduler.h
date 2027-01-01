#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/LightTypes.h"
#include "Rendering/Light/LightCache.h"
#include "Rendering/Light/LightGatherer.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor {

namespace Services {
class ClientDataService;
}

namespace Rendering {

struct LightChunkRect {
  int32_t min_cx = 0;
  int32_t min_cy = 0;
  int32_t max_cx = -1;
  int32_t max_cy = -1;
};

/**
 * Schedules light source extraction, dirty source-delta gating, and parallel
 * chunk light grid computation for LightManager.
 *
 * All public methods are called on the main thread; bounded fork-join batches
 * execute read-only Chunk extraction and immutable source_cache_ reads on an
 * internal worker pool before committing results on the main thread.
 */
class LightUpdateScheduler {
public:
  static constexpr size_t MAX_QUEUED_DIRTY_SOURCES = 4096u;

  explicit LightUpdateScheduler(
      const Services::ClientDataService *client_data = nullptr);
  ~LightUpdateScheduler();

  LightUpdateScheduler(const LightUpdateScheduler &) = delete;
  LightUpdateScheduler &operator=(const LightUpdateScheduler &) = delete;

  void reset() noexcept;
  void clearPending() noexcept;

  [[nodiscard]] bool queueDirtySource(int32_t cx, int32_t cy, int16_t floor,
                                      bool lighting_disabled);

  [[nodiscard]] bool hasPendingDirtySources() const noexcept {
    return !dirty_source_chunks_.empty();
  }
  [[nodiscard]] bool hasDirtyChunks() const noexcept {
    return dirty_box_.has_value();
  }
  [[nodiscard]] std::optional<LightChunkRect> consumeDirtyChunkRect() noexcept;
  void clearDirtyChunkRect() noexcept { dirty_box_.reset(); }

  void resolveDirtySourceChunks(const Domain::ChunkedMap &map,
                                LightGatherer &gatherer, LightCache &cache,
                                const LightChunkRect &tex_window,
                                int current_floor, int start_floor,
                                int end_floor);

  void flushDirtySourcesBeforeFullRebuild(LightGatherer &gatherer,
                                          LightCache &cache, int current_floor,
                                          int start_floor, int end_floor);

  void computeColdChunks(
      const Domain::ChunkedMap &map, LightGatherer &gatherer, LightCache &cache,
      std::span<const std::pair<int32_t, int32_t>> cold_coords,
      int current_floor, int start_floor, int end_floor,
      const Domain::LightConfig &config);

private:
  struct LightWorkerPool;

  struct alignas(64) ColdGridJob {
    int32_t cx = 0;
    int32_t cy = 0;
    CachedLightGrid grid{};
    std::vector<FloorLightLayer> layers;
  };

  struct DirtySourceKey {
    int32_t cx = 0;
    int32_t cy = 0;
    int16_t floor = -1;
  };

  void ensureWorkerPool();
  void extractSourceJobs(std::vector<LightGatherer::ColdSourceJob> &jobs);
  void expandAndDeduplicateDirtySources(LightGatherer &gatherer,
                                        int start_floor, int end_floor);
  void collectDirtySourceJobs(const Domain::ChunkedMap &map,
                              LightGatherer &gatherer, LightCache &cache,
                              const LightChunkRect &tex_window,
                              int32_t window_pad, int current_floor);
  void commitDirtySourceDiffs(LightGatherer &gatherer, LightCache &cache,
                              int current_floor, int start_floor);
  void markDirtyChunkRect(int32_t min_cx, int32_t min_cy, int32_t max_cx,
                          int32_t max_cy) noexcept;

  const Services::ClientDataService *client_data_ = nullptr;
  std::unique_ptr<LightWorkerPool> worker_pool_;

  std::vector<LightGatherer::ColdSourceJob> source_jobs_scratch_;
  std::vector<ColdGridJob> grid_jobs_scratch_;
  std::vector<DirtySourceKey> dirty_source_chunks_;
  std::vector<DirtySourceKey> expanded_dirty_sources_scratch_;
  std::vector<LightGatherer::ColdSourceJob> dirty_source_jobs_scratch_;

  std::optional<LightChunkRect> dirty_box_;
  int32_t last_chunk_pad_ = 1;
};

} // namespace Rendering
} // namespace MapEditor
