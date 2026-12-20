#pragma once

#include "IO/ISpriteSource.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <queue>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Services {

/**
 * Thread-safe queue for async sprite loading.
 * 
 * ARCHITECTURE:
 * - Main thread calls requestSprite() to queue loads
 * - Worker threads read sprite data from disk and decode
 * - Main thread polls getCompletedSprites() each frame
 * - Completed sprites are uploaded to GPU via PBO (in SpriteManager)
 * 
 * This eliminates disk I/O and decode from the render thread.
 *
 * Simplified to remove internal pending tracking - caller is responsible
 * for filtering duplicate requests.
 */
class SpriteLoadQueue {
public:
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
     * Takes sprite_id, returns DecodedSprite with dimensions or nullopt on failure.
     */
    using SpriteLoader = std::function<std::optional<IO::DecodedSprite>(uint32_t)>;

    /**
     * Create load queue with specified thread count.
     * @param thread_count Number of worker threads (default: 4)
     */
    explicit SpriteLoadQueue(size_t thread_count = 4);
    ~SpriteLoadQueue();

    // Non-copyable
    SpriteLoadQueue(const SpriteLoadQueue&) = delete;
    SpriteLoadQueue& operator=(const SpriteLoadQueue&) = delete;

    /**
     * Set the sprite loader callback.
     * Must be called before requestSprite().
     */
    void setLoader(SpriteLoader loader);

    /**
     * Adapter overload for legacy 32x32 RGBA loaders returning vector<uint8_t>.
     */
    template <typename F>
      requires std::invocable<F, uint32_t> &&
               (!std::is_convertible_v<std::invoke_result_t<F, uint32_t>,
                                       std::optional<IO::DecodedSprite>>) &&
               std::is_convertible_v<std::invoke_result_t<F, uint32_t>,
                                     std::vector<uint8_t>>
    void setLoader(F&& legacy_loader) {
        setLoader([fn = std::forward<F>(legacy_loader)](
                      uint32_t id) -> std::optional<IO::DecodedSprite> {
            auto rgba = fn(id);
            if (rgba.empty()) {
                return std::nullopt;
            }
            IO::DecodedSprite decoded;
            decoded.width = 32;
            decoded.height = 32;
            decoded.rgba_data = std::move(rgba);
            return decoded;
        });
    }

    /**
     * Request a sprite to be loaded asynchronously.
     * Caller must ensure no duplicates are requested if strict uniqueness is required,
     * though duplicate processing is harmless but wasteful.
     * @param sprite_id The sprite ID to load
     */
    void requestSprite(uint32_t sprite_id);

    /**
     * Request multiple sprites to be loaded.
     * @param sprite_ids Vector of sprite IDs
     */
    void requestSprites(const std::vector<uint32_t>& sprite_ids);

    /**
     * Get all sprites that have completed loading since last call.
     * Non-blocking - returns immediately with whatever is ready.
     * @return Vector of completed load results
     */
    std::vector<LoadResult> getCompletedSprites();

    /**
     * Clear all pending and completed requests and bump the generation counter
     * so in-flight pre-clear worker batches are discarded.
     */
    void clearPending();

    [[nodiscard]] uint64_t getGeneration() const noexcept {
        return generation_.load(std::memory_order_acquire);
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
        std::vector<uint32_t> sprite_ids;
    };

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
    std::atomic<bool> shutdown_{false};
};

} // namespace Services
} // namespace MapEditor
