#pragma once

#include "IO/ISpriteSource.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

namespace MapEditor {
namespace Services {

/**
 * Thread-safe queue for async sprite loading.
 *
 * ARCHITECTURE:
 * - Main thread calls requestSprite() / requestSprites() to queue loads
 * - Worker threads read sprite data from disk and decode
 * - Main thread polls drainCompletedSprites() each frame
 * - Completed sprites are uploaded to GPU via SpriteUploadStager
 *
 * This eliminates disk I/O and decode from the render thread.
 *
 * Simplified to remove internal pending tracking - caller is responsible
 * for filtering duplicate requests.
 */
class SpriteLoadQueue {
public:
  static constexpr size_t kBatchSize = 24;

  /**
   * Result of a sprite load operation.
   */
  struct LoadResult {
    uint32_t sprite_id = 0;
    uint64_t generation = 0;
    uint16_t width = 32;
    uint16_t height = 32;
    std::vector<uint8_t> rgba_data;
    bool success = false;
  };

  /**
   * Function signature for the sprite loader callback.
   * Takes sprite_id, returns DecodedSprite with dimensions or nullopt on
   * failure.
   */
  using SpriteLoader =
      std::function<std::optional<IO::DecodedSprite>(uint32_t)>;

  /**
   * Create load queue with specified thread count and optional loader callback.
   * Passing the loader to the constructor avoids any race with worker startup.
   * @param thread_count Number of worker threads (default: 4)
   * @param loader Optional initial sprite loader callback
   */
  explicit SpriteLoadQueue(size_t thread_count = 4, SpriteLoader loader = {});
  ~SpriteLoadQueue();

  // Non-copyable
  SpriteLoadQueue(const SpriteLoadQueue &) = delete;
  SpriteLoadQueue &operator=(const SpriteLoadQueue &) = delete;

  /**
   * Set the sprite loader callback.
   * Must be called before requestSprite().
   */
  void setLoader(SpriteLoader loader);

  /**
   * Request a sprite to be loaded asynchronously (main thread).
   */
  void requestSprite(uint32_t sprite_id);

  /**
   * Request multiple sprites to be loaded (main thread).
   */
  void requestSprites(std::span<const uint32_t> sprite_ids);

  /**
   * Drain all sprites that have completed loading since last call into `out`,
   * swapping internal storage to reuse vector capacity across frames.
   */
  void drainCompletedSprites(std::vector<LoadResult> &out);

  /**
   * Clear all pending and completed requests and bump the generation counter
   * so in-flight pre-clear worker batches are discarded.
   */
  void clearPending();

  /**
   * Remove queued/completed requests in [min_id, max_id_exclusive) and bump the
   * generation counter without discarding in-flight requests outside the range.
   * Returns the new generation tag so callers can reject stale in-flight
   * completions for the cancelled range.
   */
  [[nodiscard]] uint64_t cancelRangeAndBumpGeneration(
      uint32_t min_id, uint32_t max_id_exclusive);

  [[nodiscard]] uint64_t getGeneration() const noexcept {
    return generation_.load(std::memory_order_acquire);
  }
  [[nodiscard]] uint64_t getClearGeneration() const noexcept {
    return clear_generation_.load(std::memory_order_acquire);
  }

  /**
   * Shutdown the queue and wait for workers to finish.
   */
  void shutdown();

private:
  void workerLoop();

  SpriteLoader loader_;

  struct RequestBatch {
    uint64_t generation = 0;
    std::array<uint32_t, kBatchSize> sprite_ids{};
    uint8_t count = 0;
  };

  // Main-thread reusable scratch buffer for sorting/deduplicating sprite IDs.
  std::vector<uint32_t> sort_scratch_;

  // Request queue (main thread -> workers), batched by contiguous sprite ID
  // ranges so workers decode distinct .bmp.lzma sheets in parallel.
  std::deque<RequestBatch> request_batches_;
  mutable std::mutex request_mutex_;
  std::condition_variable request_cv_;

  // Completed results (workers -> main thread)
  std::vector<LoadResult> completed_;
  std::mutex completed_mutex_;

  // Worker threads
  std::vector<std::thread> workers_;
  std::atomic<uint64_t> generation_{1};
  std::atomic<uint64_t> clear_generation_{1};
  std::atomic<bool> shutdown_{false};
};

} // namespace Services
} // namespace MapEditor
