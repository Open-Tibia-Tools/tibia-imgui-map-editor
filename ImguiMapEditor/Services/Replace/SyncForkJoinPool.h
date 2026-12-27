#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace MapEditor::Services::Replace {

/**
 * Reusable synchronous fork-join worker pool.
 *
 * Worker 0 executes inline on the calling thread while workers 1..N-1 run on
 * persistent OS threads that stay parked on a condition variable between
 * `run()` calls (zero per-call thread spawn/join overhead and zero active
 * background work between frames).
 */
class SyncForkJoinPool {
public:
  explicit SyncForkJoinPool(size_t total_workers)
      : total_workers_(std::max<size_t>(1u, total_workers)) {
    threads_.reserve(total_workers_ - 1u);
    for (size_t i = 1; i < total_workers_; ++i) {
      threads_.emplace_back([this, i]() { workerLoop(i); });
    }
  }

  ~SyncForkJoinPool() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    start_cv_.notify_all();
    for (auto &t : threads_) {
      if (t.joinable()) {
        t.join();
      }
    }
  }

  SyncForkJoinPool(const SyncForkJoinPool &) = delete;
  SyncForkJoinPool &operator=(const SyncForkJoinPool &) = delete;

  [[nodiscard]] size_t workerCount() const noexcept { return total_workers_; }

  void run(size_t active_workers, const std::function<void(size_t)> &fn) {
    const size_t clamped =
        std::clamp<size_t>(active_workers, 1u, total_workers_);
    if (clamped <= 1u || threads_.empty()) {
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
      std::rethrow_exception(main_err);
    }
    if (bg_err) {
      std::rethrow_exception(bg_err);
    }
  }

private:
  void workerLoop(size_t idx) {
    uint64_t seen_gen = 0;
    for (;;) {
      const std::function<void(size_t)> *task = nullptr;
      size_t active = 0;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        start_cv_.wait(lock, [this, seen_gen]() noexcept {
          return stopping_ || generation_ != seen_gen;
        });
        if (stopping_) {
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
  std::vector<std::thread> threads_;
  std::mutex mutex_;
  std::condition_variable start_cv_;
  std::condition_variable done_cv_;
  const std::function<void(size_t)> *current_fn_ = nullptr;
  size_t active_workers_ = 0;
  size_t remaining_bg_ = 0;
  uint64_t generation_ = 0;
  std::exception_ptr first_error_;
  bool stopping_ = false;
};

} // namespace MapEditor::Services::Replace
