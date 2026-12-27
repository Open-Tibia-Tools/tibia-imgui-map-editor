#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

namespace MapEditor::Services::Replace {

/**
 * Reusable synchronous fork-join worker pool.
 *
 * Worker 0 executes inline on the calling thread while workers 1..N-1 run on
 * persistent `std::jthread` workers spawned lazily on the first parallel
 * `run()` and parked on a condition variable between calls (zero per-call
 * thread churn and zero active background work between frames).
 */
class SyncForkJoinPool {
public:
  [[nodiscard]] static size_t defaultWorkerCount() noexcept {
    const unsigned hw = std::thread::hardware_concurrency();
    return static_cast<size_t>(std::clamp(hw == 0u ? 1u : hw, 1u, 16u));
  }

  explicit SyncForkJoinPool(size_t total_workers) noexcept
      : total_workers_(std::max<size_t>(1u, total_workers)) {}

  ~SyncForkJoinPool() { shutdownWorkers(); }

  SyncForkJoinPool(const SyncForkJoinPool &) = delete;
  SyncForkJoinPool &operator=(const SyncForkJoinPool &) = delete;

  [[nodiscard]] size_t workerCount() const noexcept { return total_workers_; }

  void run(size_t active_workers, const std::function<void(size_t)> &fn) {
    const size_t clamped =
        std::clamp<size_t>(active_workers, 1u, total_workers_);
    if (clamped <= 1u) {
      fn(0);
      return;
    }

    ensureStarted();
    if (threads_.empty()) {
      fn(0);
      return;
    }

    {
      std::lock_guard<std::mutex> lock(mutex_);
      current_fn_ = &fn;
      active_workers_ = clamped;
      remaining_bg_ = clamped - 1u;
      first_error_ = nullptr;
      ++generation_;
    }
    start_cv_.notify_all();

    std::exception_ptr main_err;
    try {
      fn(0);
    } catch (...) {
      main_err = std::current_exception();
    }

    std::exception_ptr bg_err;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      done_cv_.wait(lock, [this]() noexcept { return remaining_bg_ == 0u; });
      current_fn_ = nullptr;
      bg_err = std::exchange(first_error_, nullptr);
    }
    if (main_err) {
      if (bg_err) {
        logSuppressedBackgroundError(bg_err);
      }
      std::rethrow_exception(main_err);
    }
    if (bg_err) {
      std::rethrow_exception(bg_err);
    }
  }

private:
  static void logSuppressedBackgroundError(std::exception_ptr bg_err) noexcept {
    try {
      std::rethrow_exception(bg_err);
    } catch (const std::exception &e) {
      spdlog::error("[SyncForkJoinPool] Suppressed background worker exception "
                    "while rethrowing main-thread exception: {}",
                    e.what());
    } catch (...) {
      spdlog::error("[SyncForkJoinPool] Suppressed unknown background worker "
                    "exception while rethrowing main-thread exception.");
    }
  }

  void ensureStarted() {
    if (started_ || total_workers_ <= 1u) {
      return;
    }
    try {
      threads_.reserve(total_workers_ - 1u);
      for (size_t i = 1; i < total_workers_; ++i) {
        threads_.emplace_back(
            [this, i](std::stop_token st) { workerLoop(i, st); });
      }
      started_ = true;
    } catch (...) {
      shutdownWorkers();
      throw;
    }
  }

  void shutdownWorkers() noexcept {
    if (threads_.empty()) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    for (auto &t : threads_) {
      t.request_stop();
    }
    start_cv_.notify_all();
    threads_.clear();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = false;
      started_ = false;
    }
  }

  void workerLoop(size_t idx, std::stop_token stop_token) {
    uint64_t seen_gen = 0;
    for (;;) {
      const std::function<void(size_t)> *task = nullptr;
      size_t active = 0;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        start_cv_.wait(lock, stop_token, [this, seen_gen]() noexcept {
          return stopping_ || generation_ != seen_gen;
        });
        if (stopping_ || stop_token.stop_requested()) {
          return;
        }
        seen_gen = generation_;
        active = active_workers_;
        task = current_fn_;
      }

      if (idx >= active || task == nullptr) {
        continue;
      }

      std::exception_ptr err;
      try {
        (*task)(idx);
      } catch (...) {
        err = std::current_exception();
      }

      std::lock_guard<std::mutex> lock(mutex_);
      if (err && !first_error_) {
        first_error_ = err;
      }
      if (--remaining_bg_ == 0u) {
        done_cv_.notify_one();
      }
    }
  }

  size_t total_workers_ = 1;
  bool started_ = false;
  std::mutex mutex_;
  std::condition_variable_any start_cv_;
  std::condition_variable done_cv_;
  const std::function<void(size_t)> *current_fn_ = nullptr;
  size_t active_workers_ = 0;
  size_t remaining_bg_ = 0;
  uint64_t generation_ = 0;
  std::exception_ptr first_error_;
  bool stopping_ = false;
  // Declared last so jthreads request_stop() and join while all synchronization
  // primitives above remain alive even if partial construction unwinds.
  std::vector<std::jthread> threads_;
};

} // namespace MapEditor::Services::Replace
