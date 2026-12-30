#include "Application/Coordination/OperationCoordinator.h"

#include <algorithm>
#include <exception>
#include <format>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::AppLogic {

namespace {

void reportTimeSlicedFeedback(
    Core::UserFeedback::IFeedbackSink *sink,
    Core::UserFeedback::JobState final_state, const std::string &title,
    const std::string &source, std::optional<uint64_t> scope_session_id,
    const std::string &error, const std::vector<std::string> &warnings) {
  if (!sink) {
    return;
  }
  const std::string src = source.empty() ? std::string("Operation") : source;
  if (final_state == Core::UserFeedback::JobState::Failed) {
    sink->postAlert({
        .severity = Core::UserFeedback::Severity::Error,
        .title = title.empty() ? "Operation Failed" : (title + " Failed"),
        .summary = error.empty() ? "The operation failed." : error,
        .source = src,
        .scope_session_id = scope_session_id,
    });
  }
  if (!warnings.empty() &&
      final_state != Core::UserFeedback::JobState::Cancelled) {
    sink->postWarnings({
        .title = title.empty() ? "Operation Warnings" : (title + " Warnings"),
        .summary = std::format("{} completed with {} warning(s).",
                               title.empty() ? "Operation" : title,
                               warnings.size()),
        .warnings = warnings,
        .source = src,
        .respect_suppress_preference = false,
        .scope_session_id = scope_session_id,
    });
  }
}

} // namespace

OperationCoordinator::OperationCoordinator(
    std::chrono::milliseconds deferred_open_delay, ClockFn clock)
    : deferred_open_delay_(deferred_open_delay),
      clock_(clock ? std::move(clock) : ClockFn{&Clock::now}) {}

OperationCoordinator::~OperationCoordinator() { shutdown(); }

bool OperationCoordinator::startAsync(
    Core::UserFeedback::AsyncOperationSpec spec) {
  if (shutting_down_) {
    spdlog::warn("[OperationCoordinator] Rejecting async job '{}' during shutdown",
                 spec.title);
    return false;
  }
  if (isRunning()) {
    spdlog::warn(
        "[OperationCoordinator] Rejecting async job '{}' while another job is active",
        spec.title);
    return false;
  }
  if (!spec.worker) {
    spdlog::error("[OperationCoordinator] Rejecting async job '{}' with null worker",
                  spec.title);
    return false;
  }
  if (spec.owner_token.has_value() && !spec.owner_token->isAlive()) {
    return false;
  }

  // Ensure any previously joined thread handle is clean.
  if (worker_thread_.joinable()) {
    worker_thread_.join();
  }

  const Core::UserFeedback::FreezeScope effective_freeze_scope =
      spec.lock_session_id.has_value()
          ? (spec.freeze_scope == Core::UserFeedback::FreezeScope::Workspace
                 ? Core::UserFeedback::FreezeScope::Workspace
                 : Core::UserFeedback::FreezeScope::Session)
          : spec.freeze_scope;

  // Pre-Lock hook runs synchronously on the main thread BEFORE spawning worker.
  if (effective_freeze_scope != Core::UserFeedback::FreezeScope::None &&
      pre_lock_hook_) {
    const uint64_t hook_sid =
        (effective_freeze_scope == Core::UserFeedback::FreezeScope::Workspace)
            ? 0u
            : spec.lock_session_id.value_or(0u);
    pre_lock_hook_(hook_sid);
  }

  const uint64_t job_id = next_job_id_++;
  current_job_id_ = job_id;
  locked_session_id_ = spec.lock_session_id;
  active_freeze_scope_ = effective_freeze_scope;
  async_cancel_overrides_completion_ = spec.cancel_overrides_completion;
  async_owner_token_ = spec.owner_token;
  async_on_complete_ = std::move(spec.on_complete);
  started_at_ = chained_started_at_.value_or(now());
  chained_started_at_.reset();
  state_ = JobState::Running;
  worker_finished_.store(false, std::memory_order_release);
  worker_final_state_.store(JobState::Running, std::memory_order_release);

  channel_ = std::make_shared<Core::UserFeedback::AtomicProgressChannel>(
      spec.title, spec.cancellable, spec.determinate,
      Core::UserFeedback::AtomicProgressChannel::kDefaultThrottleInterval,
      Core::UserFeedback::AtomicProgressChannel::ClockFn{}, job_id);
  if (spec.determinate) {
    channel_->report(std::clamp(spec.initial_progress, 0.0f, 1.0f),
                     spec.initial_stage);
  } else {
    channel_->setIndeterminate(spec.initial_stage);
  }

  auto channel = channel_;
  auto worker_fn = std::move(spec.worker);
  std::string job_title = spec.title;

  try {
    worker_thread_ = std::jthread([this, channel = std::move(channel),
                                   worker_fn = std::move(worker_fn),
                                   job_title = std::move(job_title)]() mutable {
      JobState final_state = JobState::Failed;
      try {
        final_state = worker_fn(*channel);
        if (final_state == JobState::Running ||
            final_state == JobState::Cancelling ||
            final_state == JobState::Idle) {
          final_state = channel->isCancelled() ? JobState::Cancelled
                                               : JobState::Completed;
        }
      } catch (const std::exception &e) {
        spdlog::error(
            "[OperationCoordinator] Unhandled exception in job '{}': {}",
            job_title, e.what());
        final_state = JobState::Failed;
      } catch (...) {
        spdlog::error(
            "[OperationCoordinator] Unknown unhandled exception in job '{}'",
            job_title);
        final_state = JobState::Failed;
      }

      worker_final_state_.store(final_state, std::memory_order_release);
      worker_finished_.store(true, std::memory_order_release);
    });
  } catch (const std::exception &e) {
    spdlog::error(
        "[OperationCoordinator] Failed to spawn worker thread for job '{}': {}",
        spec.title, e.what());
    clearActiveJobState();
    return false;
  }

  return true;
}

bool OperationCoordinator::startTimeSlicedTask(
    Core::UserFeedback::TimeSlicedJobSpec spec) {
  if (shutting_down_ || isRunning() || !spec.task) {
    return false;
  }
  if (spec.owner_token.has_value() && !spec.owner_token->isAlive()) {
    return false;
  }

  const Core::UserFeedback::FreezeScope effective_freeze_scope =
      spec.lock_session_id.has_value()
          ? (spec.freeze_scope == Core::UserFeedback::FreezeScope::Workspace
                 ? Core::UserFeedback::FreezeScope::Workspace
                 : Core::UserFeedback::FreezeScope::Session)
          : spec.freeze_scope;

  const std::string effective_title =
      !spec.title.empty() ? spec.title : spec.task->title();
  const bool effective_cancellable =
      spec.task->isCancellable() && spec.cancellable.value_or(true);
  const auto effective_budget =
      spec.frame_budget < Clock::duration::zero() ? kDefaultTimeSliceBudget
                                                  : spec.frame_budget;
  Core::UserFeedback::IFeedbackSink *sink =
      spec.feedback_sink ? spec.feedback_sink : feedback_sink_;

  const uint64_t job_id = next_job_id_++;
  channel_ = std::make_shared<Core::UserFeedback::AtomicProgressChannel>(
      effective_title, effective_cancellable, true,
      Core::UserFeedback::AtomicProgressChannel::kDefaultThrottleInterval,
      Core::UserFeedback::AtomicProgressChannel::ClockFn{}, job_id);
  channel_->report(0.0f, spec.initial_stage.empty() ? "Starting..."
                                                    : spec.initial_stage);

  bool began = false;
  std::string begin_exception;
  try {
    began = spec.task->begin(*channel_);
  } catch (const std::exception &e) {
    begin_exception = e.what();
    spdlog::error(
        "[OperationCoordinator] Exception in time-sliced task '{}' begin(): {}",
        effective_title, e.what());
  } catch (...) {
    begin_exception = "Unknown exception while starting task.";
    spdlog::error(
        "[OperationCoordinator] Unknown exception in time-sliced task '{}' begin()",
        effective_title);
  }

  if (!began) {
    const std::string err =
        !spec.task->error().empty() ? spec.task->error() : begin_exception;
    const auto warns = spec.task->warnings();
    const auto on_complete = std::move(spec.on_complete);
    const auto owner = spec.owner_token;
    const auto scope_sid = spec.lock_session_id;
    const std::string fb_src = spec.feedback_source;
    channel_.reset();
    if (!owner.has_value() || owner->isAlive()) {
      reportTimeSlicedFeedback(sink, JobState::Failed, effective_title, fb_src,
                               scope_sid, err, warns);
      if (on_complete) {
        on_complete(JobState::Failed, err, warns);
      }
    }
    return false;
  }

  // Run Pre-Lock hook only after begin() succeeds so rejected/failed tasks
  // never cancel active Search/Replace scans or strokes unnecessarily.
  if (effective_freeze_scope != Core::UserFeedback::FreezeScope::None &&
      pre_lock_hook_) {
    const uint64_t hook_sid =
        (effective_freeze_scope == Core::UserFeedback::FreezeScope::Workspace)
            ? 0u
            : spec.lock_session_id.value_or(0u);
    pre_lock_hook_(hook_sid);
  }

  current_job_id_ = job_id;
  locked_session_id_ = spec.lock_session_id;
  active_freeze_scope_ = effective_freeze_scope;
  active_task_ = std::move(spec.task);
  active_task_title_ = effective_title;
  active_task_budget_ = effective_budget;
  task_owner_token_ = spec.owner_token;
  task_feedback_sink_ = sink;
  task_feedback_source_ = std::move(spec.feedback_source);
  task_on_complete_ = std::move(spec.on_complete);
  started_at_ = chained_started_at_.value_or(now());
  chained_started_at_.reset();
  state_ = JobState::Running;
  return true;
}

void OperationCoordinator::requestCancel() noexcept {
  if (!isRunning()) {
    return;
  }
  if (channel_) {
    if (!channel_->isCancellable() && !shutting_down_) {
      return;
    }
    channel_->requestCancel();
  }
  state_ = JobState::Cancelling;
}

void OperationCoordinator::tick() {
  if (!isRunning()) {
    return;
  }

  if (active_task_) {
    stepTimeSlicedOnMainThread();
    return;
  }

  if (worker_finished_.load(std::memory_order_acquire)) {
    finishAsyncWorkerOnMainThread();
  }
}

void OperationCoordinator::finishAsyncWorkerOnMainThread() {
  if (worker_thread_.joinable()) {
    worker_thread_.join();
  }

  JobState final_state =
      worker_final_state_.load(std::memory_order_acquire);
  if (async_cancel_overrides_completion_ &&
      (state_ == JobState::Cancelling ||
       (channel_ && channel_->isCancelled()))) {
    final_state = JobState::Cancelled;
  }
  auto on_complete = std::move(async_on_complete_);
  const auto owner_token = async_owner_token_;
  const auto prev_started_at = started_at_;

  // Release lock and reset active job BEFORE invoking on_complete so chained
  // operations (e.g. two-stage client+map load, CloseFlow next map save, or
  // Save & Convert) can start seamlessly without flickering the modal delay.
  clearActiveJobState();

  if (shutting_down_) {
    return;
  }
  if (owner_token.has_value() && !owner_token->isAlive()) {
    return;
  }
  if (on_complete) {
    struct ChainedStartGuard {
      std::optional<Clock::time_point> &slot;
      ~ChainedStartGuard() { slot.reset(); }
    };
    chained_started_at_ = prev_started_at;
    ChainedStartGuard guard{chained_started_at_};
    on_complete(final_state);
  }
}

void OperationCoordinator::stepTimeSlicedOnMainThread() {
  if (!active_task_ || !channel_) {
    clearActiveJobState();
    return;
  }

  using Core::Jobs::TaskStepStatus;
  TaskStepStatus status = TaskStepStatus::Running;
  std::string step_exception;
  const bool owner_expired_before_step =
      task_owner_token_.has_value() && !task_owner_token_->isAlive();
  if (channel_->isCancelled() || owner_expired_before_step) {
    status = TaskStepStatus::Cancelled;
  } else {
    try {
      status = active_task_->step(active_task_budget_, *channel_);
    } catch (const std::exception &e) {
      step_exception = e.what();
      spdlog::error(
          "[OperationCoordinator] Exception in time-sliced task '{}' step(): {}",
          active_task_title_, e.what());
      status = TaskStepStatus::Failed;
    } catch (...) {
      step_exception = "Unknown exception during operation step.";
      spdlog::error(
          "[OperationCoordinator] Unknown exception in time-sliced task '{}' step()",
          active_task_title_);
      status = TaskStepStatus::Failed;
    }
  }

  if (status == TaskStepStatus::Running) {
    return;
  }

  auto task = std::move(active_task_);
  const std::string title = std::move(active_task_title_);
  const auto owner_token = task_owner_token_;
  const auto scope_sid = locked_session_id_;
  auto *sink = task_feedback_sink_;
  const std::string fb_source = std::move(task_feedback_source_);
  auto on_complete = std::move(task_on_complete_);
  const auto prev_started_at = started_at_;
  clearActiveJobState();

  const bool owner_alive = !owner_token.has_value() || owner_token->isAlive();
  JobState final_state = JobState::Failed;
  std::string finalize_exception;
  try {
    if (status == TaskStepStatus::Completed && owner_alive) {
      task->commit();
      final_state = JobState::Completed;
    } else if (status == TaskStepStatus::Cancelled || !owner_alive) {
      task->cancel();
      final_state = JobState::Cancelled;
    } else {
      task->cancel();
      final_state = JobState::Failed;
    }
  } catch (const std::exception &e) {
    finalize_exception = e.what();
    spdlog::error(
        "[OperationCoordinator] Exception finalizing time-sliced task '{}': {}",
        title, e.what());
    final_state = JobState::Failed;
  } catch (...) {
    finalize_exception = "Unknown exception while finalizing operation.";
    spdlog::error(
        "[OperationCoordinator] Unknown exception finalizing time-sliced task '{}'",
        title);
    final_state = JobState::Failed;
  }

  if (shutting_down_) {
    return;
  }
  if (owner_token.has_value() && !owner_token->isAlive()) {
    return;
  }

  const std::string err = !task->error().empty()
                              ? task->error()
                              : (!finalize_exception.empty()
                                     ? finalize_exception
                                     : step_exception);
  const auto warns = task->warnings();
  reportTimeSlicedFeedback(sink, final_state, title, fb_source, scope_sid, err,
                           warns);
  if (on_complete) {
    struct ChainedStartGuard {
      std::optional<Clock::time_point> &slot;
      ~ChainedStartGuard() { slot.reset(); }
    };
    chained_started_at_ = prev_started_at;
    ChainedStartGuard guard{chained_started_at_};
    on_complete(final_state, err, warns);
  }
}

void OperationCoordinator::shutdown() noexcept {
  shutting_down_ = true;
  if (channel_) {
    channel_->requestCancel();
  }
  if (worker_thread_.joinable()) {
    worker_thread_.join();
  }
  if (active_task_) {
    try {
      active_task_->cancel();
    } catch (...) {
      // Destructor/shutdown must stay noexcept.
    }
    active_task_.reset();
  }
  clearActiveJobState();
}

void OperationCoordinator::clearActiveJobState() noexcept {
  state_ = JobState::Idle;
  current_job_id_ = 0u;
  locked_session_id_.reset();
  active_freeze_scope_ = Core::UserFeedback::FreezeScope::None;
  async_cancel_overrides_completion_ = false;
  async_owner_token_.reset();
  async_on_complete_ = nullptr;
  active_task_.reset();
  active_task_title_.clear();
  active_task_budget_ = kDefaultTimeSliceBudget;
  task_owner_token_.reset();
  task_feedback_sink_ = nullptr;
  task_feedback_source_.clear();
  task_on_complete_ = nullptr;
  channel_.reset();
  worker_finished_.store(false, std::memory_order_release);
  worker_final_state_.store(JobState::Idle, std::memory_order_release);
}

bool OperationCoordinator::shouldShowProgressModal() const noexcept {
  if (!isRunning()) {
    return false;
  }
  return (now() - started_at_) >= deferred_open_delay_;
}

bool OperationCoordinator::pollProgressSnapshot(
    uint64_t &last_seen_job_id, uint64_t &last_seen_version,
    ProgressSnapshot &out) const {
  if (!channel_ || current_job_id_ == 0u) {
    if (last_seen_job_id != 0u || last_seen_version != 0u) {
      last_seen_job_id = 0u;
      last_seen_version = 0u;
      out = ProgressSnapshot{};
    }
    return false;
  }
  if (last_seen_job_id != current_job_id_) {
    last_seen_job_id = current_job_id_;
    last_seen_version = 0u;
  }
  return channel_->snapshotIfChanged(last_seen_version, out);
}

OperationCoordinator::ProgressSnapshot
OperationCoordinator::currentProgressSnapshot() const {
  return channel_ ? channel_->snapshot() : ProgressSnapshot{};
}

} // namespace MapEditor::AppLogic
