#pragma once

#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Core/Jobs/ITimeSlicedTask.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace MapEditor::AppLogic {

/**
 * Exclusive blocking job coordinator supporting:
 *  - Track A: background std::jthread worker jobs (I/O & exports)
 *  - Track B: main-thread time-sliced ITimeSlicedTask jobs
 *
 * Guarantees:
 *  - Only one exclusive job runs at a time; isRunning() is true immediately.
 *  - shouldShowProgressModal() waits kDefaultDeferredOpenDelay (150 ms) to
 *    avoid flicker on fast operations.
 *  - Pre-Lock hook runs synchronously on the main thread before starting each
 *    job (pausing/cancelling active Search/Replace scans & strokes).
 *  - Worker completion drains strictly on the main thread inside tick() AFTER
 *    joining the thread and clearing active state (enabling safe job chaining).
 *  - shutdown() cancels and synchronously joins any active worker thread
 *    without firing UI callbacks.
 */
class OperationCoordinator final : public Core::UserFeedback::IOperationRunner {
public:
  using Clock = std::chrono::steady_clock;
  using ClockFn = std::function<Clock::time_point()>;
  using PreLockHook = std::function<void(uint64_t session_id)>;
  using JobState = Core::UserFeedback::JobState;
  using ProgressSnapshot = Core::UserFeedback::ProgressSnapshot;

  static constexpr std::chrono::milliseconds kDefaultDeferredOpenDelay{150};
  static constexpr std::chrono::milliseconds kDefaultTimeSliceBudget{12};

  explicit OperationCoordinator(
      std::chrono::milliseconds deferred_open_delay = kDefaultDeferredOpenDelay,
      ClockFn clock = {});
  ~OperationCoordinator() override;

  OperationCoordinator(const OperationCoordinator &) = delete;
  OperationCoordinator &operator=(const OperationCoordinator &) = delete;

  void setPreLockHook(PreLockHook hook) { pre_lock_hook_ = std::move(hook); }
  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *sink) noexcept {
    feedback_sink_ = sink;
  }

  // === IOperationRunner ===
  [[nodiscard]] bool isRunning() const noexcept override {
    return state_ == JobState::Running || state_ == JobState::Cancelling;
  }
  [[nodiscard]] Core::UserFeedback::OperationResourceLock
  activeResourceLocks() const noexcept override;
  [[nodiscard]] bool
  startAsync(Core::UserFeedback::AsyncOperationSpec spec) override;
  [[nodiscard]] bool
  startTimeSlicedTask(Core::UserFeedback::TimeSlicedJobSpec spec) override;
  void requestCancel() noexcept override;

  // === Main-Thread Frame Tick & Shutdown ===
  void tick();
  void shutdown() noexcept;

  // === UI Modal Queries ===
  [[nodiscard]] JobState state() const noexcept { return state_; }
  [[nodiscard]] uint64_t currentJobId() const noexcept {
    return current_job_id_;
  }
  [[nodiscard]] bool shouldShowProgressModal() const noexcept;
  [[nodiscard]] bool pollProgressSnapshot(uint64_t &last_seen_job_id,
                                          uint64_t &last_seen_version,
                                          ProgressSnapshot &out) const;

private:
  void finishAsyncWorkerOnMainThread();
  void stepTimeSlicedOnMainThread();
  void clearActiveJobState() noexcept;
  [[nodiscard]] Clock::time_point now() const noexcept {
    return clock_ ? clock_() : Clock::now();
  }

  std::chrono::milliseconds deferred_open_delay_{kDefaultDeferredOpenDelay};
  std::chrono::milliseconds active_open_delay_{kDefaultDeferredOpenDelay};
  std::optional<std::chrono::milliseconds> chained_open_delay_;
  ClockFn clock_;
  PreLockHook pre_lock_hook_;
  Core::UserFeedback::IFeedbackSink *feedback_sink_ = nullptr;

  JobState state_ = JobState::Idle;
  Core::UserFeedback::OperationResourceLock active_resource_locks_ =
      Core::UserFeedback::OperationResourceLock::None;
  uint64_t next_job_id_ = 1u;
  uint64_t current_job_id_ = 0u;
  Clock::time_point started_at_{};
  std::optional<Clock::time_point> chained_started_at_;
  bool shutting_down_ = false;

  std::shared_ptr<Core::UserFeedback::AtomicProgressChannel> channel_;

  // Track A state
  std::jthread worker_thread_;
  std::atomic<bool> worker_finished_{false};
  std::atomic<JobState> worker_final_state_{JobState::Idle};
  bool async_cancel_overrides_completion_ = false;
  std::optional<Core::ScopedOwnerToken> async_owner_token_;
  std::function<void(JobState)> async_on_complete_;

  // Track B state
  std::unique_ptr<Core::Jobs::ITimeSlicedTask> active_task_;
  std::string active_task_title_;
  std::chrono::steady_clock::duration active_task_budget_{
      kDefaultTimeSliceBudget};
  std::optional<uint64_t> task_session_id_;
  std::optional<Core::ScopedOwnerToken> task_owner_token_;
  Core::UserFeedback::IFeedbackSink *task_feedback_sink_ = nullptr;
  std::string task_feedback_source_;
  std::function<void(JobState final_state, const std::string &error,
                     const std::vector<std::string> &warnings)>
      task_on_complete_;
};

} // namespace MapEditor::AppLogic
