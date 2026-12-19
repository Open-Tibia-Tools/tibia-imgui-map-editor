#pragma once

#include "Services/ClientAssetDetector.h"
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace MapEditor {
namespace Services {

struct AsyncDetectionRequest {
  std::filesystem::path client_path;
  std::string metadata_file;
  std::string sprites_file;
  std::vector<ClientVersionHint> hints;
  std::filesystem::path bundled_data_root;
  uint32_t target_client_index = 0;
};

struct AsyncDetectionCompleted {
  uint64_t request_id = 0;
  uint32_t target_client_index = 0;
  std::filesystem::path client_path;
  DetailedAssetDetection result;
};

/**
 * Thread-safe background worker for UI folder/asset detection.
 *
 * - Owns a single joinable worker thread (zero detached threads).
 * - Latest-wins queue: submitting a newer request supersedes older queued or
 *   in-flight jobs so stale results are never surfaced to the UI.
 * - Call process() on the main thread each frame to drain completed results.
 * - Destructor calls shutdown() and joins cleanly.
 */
class AsyncClientDetector {
public:
  AsyncClientDetector() = default;
  ~AsyncClientDetector();

  AsyncClientDetector(const AsyncClientDetector &) = delete;
  AsyncClientDetector &operator=(const AsyncClientDetector &) = delete;
  AsyncClientDetector(AsyncClientDetector &&) = delete;
  AsyncClientDetector &operator=(AsyncClientDetector &&) = delete;

  /**
   * Submit a detection request using an immutable snapshot of hints.
   * Returns a monotonic request_id (> 0).
   */
  [[nodiscard]] uint64_t submit(AsyncDetectionRequest request);

  /**
   * Convenience overload accepting individual parameters.
   */
  [[nodiscard]] uint64_t submit(
      std::filesystem::path client_path,
      std::vector<ClientVersionHint> hints,
      std::string metadata_file = {},
      std::string sprites_file = {},
      std::filesystem::path bundled_data_root = {},
      uint32_t target_client_index = 0);

  /**
   * Cancel any queued or in-flight request so its result is discarded.
   */
  void cancel();

  /**
   * Main-thread non-blocking drain. Returns the latest completed detection if
   * it matches the active request_id; otherwise returns std::nullopt.
   */
  [[nodiscard]] std::optional<AsyncDetectionCompleted> process();

  /**
   * True while a non-cancelled detection job is queued or running.
   */
  [[nodiscard]] bool isBusy() const noexcept;

  /**
   * Monotonic ID of the most recent request/cancellation generation.
   */
  [[nodiscard]] uint64_t latestRequestId() const noexcept;

  /**
   * Stop the worker thread and join it cleanly. Safe to call multiple times.
   */
  void shutdown();

private:
  struct QueuedJob {
    uint64_t request_id = 0;
    AsyncDetectionRequest request;
  };

  void ensureWorkerStartedLocked();
  void workerLoop();

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::thread worker_;
  bool stopping_ = false;
  uint64_t latest_request_id_ = 0;
  uint64_t active_request_id_ = 0;
  std::optional<QueuedJob> pending_;
  std::optional<AsyncDetectionCompleted> completed_;
};

} // namespace Services
} // namespace MapEditor
