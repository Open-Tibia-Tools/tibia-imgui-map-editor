#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace MapEditor::Core::UserFeedback {

enum class JobState : uint8_t {
  Idle = 0,
  Running = 1,
  Cancelling = 2,
  Completed = 3,
  Cancelled = 4,
  Failed = 5,
};

enum class FreezeScope : uint8_t {
  None = 0,
  Session = 1,
  Workspace = 2,
};

struct ProgressSnapshot {
  uint64_t job_id = 0;        // Monotonic per-job ID assigned by OperationCoordinator
  uint64_t version = 0;       // Monotonic; main thread skips copy when unchanged
  float fraction = 0.0f;      // [0.0, 1.0]
  bool determinate = true;
  bool cancellable = false;
  bool cancel_requested = false;
  std::string title;
  std::string stage;
  std::string detail;         // e.g. "92,160 / 144,000 tiles"
};

class IProgressReporter {
public:
  virtual ~IProgressReporter() = default;

  virtual void report(float fraction, std::string_view stage,
                      std::string_view detail = {}) = 0;
  virtual void setIndeterminate(std::string_view stage) = 0;
  [[nodiscard]] virtual bool isCancelled() const noexcept = 0;

  // Non-virtual convenience wrapper delegating to report(...).
  void reportPercent(int percent, std::string_view stage,
                     std::string_view detail = {}) {
    const float clamped =
        static_cast<float>(std::clamp(percent, 0, 100)) / 100.0f;
    report(clamped, stage, detail);
  }
};

/**
 * Thread-safe progress channel bridging worker threads and the ImGui main
 * thread with lock-free cancellation & unchanged-version fast paths and
 * 30 ms / >= 0.01 fraction throttling (stage changes always bypass throttle).
 */
class AtomicProgressChannel final : public IProgressReporter {
public:
  using Clock = std::chrono::steady_clock;
  using ClockFn = std::function<Clock::time_point()>;

  static constexpr std::chrono::milliseconds kDefaultThrottleInterval{30};
  static constexpr float kMinFractionDelta = 0.01f;

  explicit AtomicProgressChannel(
      std::string title = {}, bool cancellable = false,
      bool determinate = true,
      std::chrono::milliseconds throttle_interval = kDefaultThrottleInterval,
      ClockFn clock = {}, uint64_t job_id = 0u)
      : cancellable_atomic_(cancellable),
        throttle_interval_(throttle_interval),
        clock_(clock ? std::move(clock) : ClockFn{&Clock::now}),
        job_id_(job_id),
        title_(std::move(title)),
        determinate_(determinate),
        cancellable_(cancellable) {
    version_.store(1u, std::memory_order_release);
  }

  void requestCancel() noexcept {
    cancel_requested_.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(text_mutex_);
    if (!cancelled_) {
      cancelled_ = true;
      version_.store(version_.load(std::memory_order_relaxed) + 1u,
                     std::memory_order_release);
    }
  }

  [[nodiscard]] bool isCancelled() const noexcept override {
    return cancel_requested_.load(std::memory_order_acquire);
  }

  [[nodiscard]] bool isCancellable() const noexcept {
    return cancellable_atomic_.load(std::memory_order_acquire);
  }

  [[nodiscard]] uint64_t version() const noexcept {
    return version_.load(std::memory_order_acquire);
  }

  [[nodiscard]] float fraction() const noexcept {
    return fraction_.load(std::memory_order_acquire);
  }

  void report(float fraction, std::string_view stage,
              std::string_view detail = {}) override {
    const float clamped =
        std::isfinite(fraction) ? std::clamp(fraction, 0.0f, 1.0f) : 0.0f;
    const Clock::time_point now = clock_ ? clock_() : Clock::now();
    std::lock_guard<std::mutex> lock(text_mutex_);
    fraction_.store(clamped, std::memory_order_release);

    const bool stage_changed = !stage.empty() && (stage != stage_);
    const bool mode_changed = !determinate_;
    const bool reached_end =
        (clamped >= 1.0f && last_published_fraction_ < 1.0f);
    const bool delta_met =
        std::fabs(clamped - last_published_fraction_) >= kMinFractionDelta;
    const bool time_met =
        !has_published_ || (now - last_publish_time_) >= throttle_interval_;

    if (!has_published_ || stage_changed || mode_changed || reached_end ||
        delta_met || time_met) {
      if (!stage.empty()) {
        stage_.assign(stage);
      }
      detail_.assign(detail);
      determinate_ = true;
      last_published_fraction_ = clamped;
      last_publish_time_ = now;
      has_published_ = true;
      version_.store(version_.load(std::memory_order_relaxed) + 1u,
                     std::memory_order_release);
    }
  }

  void setIndeterminate(std::string_view stage) override {
    const Clock::time_point now = clock_ ? clock_() : Clock::now();
    std::lock_guard<std::mutex> lock(text_mutex_);
    const bool stage_changed = !stage.empty() && (stage != stage_);
    const bool mode_changed = determinate_;
    if (!has_published_ || stage_changed || mode_changed) {
      if (!stage.empty()) {
        stage_.assign(stage);
      }
      detail_.clear();
      determinate_ = false;
      last_publish_time_ = now;
      has_published_ = true;
      version_.store(version_.load(std::memory_order_relaxed) + 1u,
                     std::memory_order_release);
    }
  }

  [[nodiscard]] bool snapshotIfChanged(uint64_t &last_seen_version,
                                       ProgressSnapshot &out) const {
    if (version_.load(std::memory_order_acquire) == last_seen_version) {
      return false;
    }
    std::lock_guard<std::mutex> lock(text_mutex_);
    const uint64_t cur = version_.load(std::memory_order_relaxed);
    if (cur == last_seen_version) {
      return false;
    }
    out.job_id = job_id_;
    out.version = cur;
    out.fraction = last_published_fraction_;
    out.determinate = determinate_;
    out.cancellable = cancellable_;
    out.cancel_requested = cancelled_;
    out.title = title_;
    out.stage = stage_;
    out.detail = detail_;
    last_seen_version = cur;
    return true;
  }

  [[nodiscard]] ProgressSnapshot snapshot() const {
    ProgressSnapshot out;
    std::lock_guard<std::mutex> lock(text_mutex_);
    out.job_id = job_id_;
    out.version = version_.load(std::memory_order_relaxed);
    out.fraction = last_published_fraction_;
    out.determinate = determinate_;
    out.cancellable = cancellable_;
    out.cancel_requested = cancelled_;
    out.title = title_;
    out.stage = stage_;
    out.detail = detail_;
    return out;
  }

private:
  std::atomic<bool> cancel_requested_{false};
  std::atomic<bool> cancellable_atomic_{false};
  std::atomic<uint64_t> version_{0u};
  std::atomic<float> fraction_{0.0f};
  std::chrono::milliseconds throttle_interval_{kDefaultThrottleInterval};
  ClockFn clock_;

  mutable std::mutex text_mutex_;
  uint64_t job_id_ = 0u;
  std::string title_;
  std::string stage_;
  std::string detail_;
  bool determinate_ = true;
  bool cancellable_ = false;
  bool cancelled_ = false;
  bool has_published_ = false;
  float last_published_fraction_ = 0.0f;
  Clock::time_point last_publish_time_{};
};

[[nodiscard]] inline std::function<void(int, const std::string &)>
makeScaledIntProgress(IProgressReporter &reporter, float start, float end,
                      std::string detail = {}) {
  const float lo = std::clamp(start, 0.0f, 1.0f);
  const float hi = std::clamp(end, lo, 1.0f);
  return [&reporter, lo, hi, detail = std::move(detail)](
             int percent, const std::string &status) {
    const float t = static_cast<float>(std::clamp(percent, 0, 100)) / 100.0f;
    reporter.report(lo + (hi - lo) * t, status, detail);
  };
}

[[nodiscard]] inline std::function<void(float)>
makeScaledFloatProgress(IProgressReporter &reporter, float start, float end,
                        std::string stage = {}) {
  const float lo = std::clamp(start, 0.0f, 1.0f);
  const float hi = std::clamp(end, lo, 1.0f);
  return [&reporter, lo, hi, stage = std::move(stage)](float fraction) {
    const float t =
        std::isfinite(fraction) ? std::clamp(fraction, 0.0f, 1.0f) : 0.0f;
    reporter.report(lo + (hi - lo) * t, stage);
  };
}

[[nodiscard]] inline std::function<bool()>
makeCancelPredicate(const IProgressReporter &reporter) {
  return [&reporter]() noexcept { return reporter.isCancelled(); };
}

} // namespace MapEditor::Core::UserFeedback
