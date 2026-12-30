#pragma once

#include "Core/Feedback/ProgressTypes.h"
#include "Core/Jobs/ITimeSlicedTask.h"
#include "Core/ScopedOwnerToken.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Core::UserFeedback {

class IFeedbackSink;

struct AsyncOperationSpec {
  std::string title;
  std::string initial_stage = "Working...";
  float initial_progress = 0.0f;
  bool cancellable = true;
  bool determinate = true;
  // When true (e.g. read-only loads), a cancel requested after the worker
  // finishes but before tick() drains completion forces JobState::Cancelled
  // instead of committing and chaining follow-up stages.
  bool cancel_overrides_completion = false;

  // When set (Track A2), OperationCoordinator invokes its pre-lock hook to
  // pause/cancel Search & Replace scans and engages the centralized Read-Freeze
  // concurrency gate for this session until the worker finishes & joins.
  std::optional<uint64_t> lock_session_id;
  FreezeScope freeze_scope = FreezeScope::None;

  // If set and expired when the worker finishes, on_complete is skipped safely.
  std::optional<Core::ScopedOwnerToken> owner_token;

  // Runs on background std::jthread (zero SDL_GPU / ImGui / live-map writes).
  std::function<JobState(IProgressReporter &)> worker;

  // Runs strictly on the main thread from OperationCoordinator::tick() AFTER
  // the worker thread has joined and locked_session_id has been released.
  std::function<void(JobState final_state)> on_complete;
};

struct TimeSlicedJobSpec {
  std::unique_ptr<Core::Jobs::ITimeSlicedTask> task;
  std::string title; // Optional override; defaults to task->title()
  std::string initial_stage = "Starting...";
  std::optional<bool> cancellable; // Intersected with task->isCancellable()
  std::optional<uint64_t> lock_session_id;
  FreezeScope freeze_scope = FreezeScope::None;
  std::optional<Core::ScopedOwnerToken> owner_token;
  std::chrono::steady_clock::duration frame_budget{
      std::chrono::milliseconds{12}};
  IFeedbackSink *feedback_sink = nullptr;
  std::string feedback_source;
  std::function<void(JobState final_state, const std::string &error,
                     const std::vector<std::string> &warnings)>
      on_complete;
};

/**
 * Narrow, dependency-inverted runner interface allowing Presentation,
 * Controllers, and Application collaborators to submit exclusive blocking
 * Track A (async jthread) and Track B (main-thread time-sliced) jobs without
 * depending on concrete Application/ types.
 */
class IOperationRunner {
public:
  virtual ~IOperationRunner() = default;

  [[nodiscard]] virtual bool isRunning() const noexcept = 0;
  [[nodiscard]] virtual bool isBlockingUi() const noexcept = 0;
  [[nodiscard]] virtual bool isReadFrozen() const noexcept {
    return getLockedSessionId().has_value();
  }
  [[nodiscard]] virtual std::optional<uint64_t>
  getLockedSessionId() const noexcept = 0;

  [[nodiscard]] virtual bool startAsync(AsyncOperationSpec spec) = 0;
  [[nodiscard]] virtual bool startTimeSlicedTask(TimeSlicedJobSpec spec) = 0;
  virtual void requestCancel() noexcept = 0;
};

} // namespace MapEditor::Core::UserFeedback
