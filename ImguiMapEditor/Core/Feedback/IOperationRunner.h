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

enum class OperationResourceLock : uint8_t {
  None = 0u,
  ClientRegistries = 1u << 0,
};

[[nodiscard]] constexpr OperationResourceLock
operator|(OperationResourceLock lhs, OperationResourceLock rhs) noexcept {
  return static_cast<OperationResourceLock>(static_cast<uint8_t>(lhs) |
                                            static_cast<uint8_t>(rhs));
}

[[nodiscard]] constexpr OperationResourceLock
operator&(OperationResourceLock lhs, OperationResourceLock rhs) noexcept {
  return static_cast<OperationResourceLock>(static_cast<uint8_t>(lhs) &
                                            static_cast<uint8_t>(rhs));
}

[[nodiscard]] constexpr bool
hasOperationLock(OperationResourceLock mask,
                 OperationResourceLock flag) noexcept {
  return (static_cast<uint8_t>(mask) & static_cast<uint8_t>(flag)) != 0u;
}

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
  OperationResourceLock resource_locks = OperationResourceLock::None;

  // Optional override for deferred progress-modal open delay (nullopt uses the
  // coordinator's default delay, e.g. 150 ms). Pass 0ms for instant feedback.
  std::optional<std::chrono::milliseconds> modal_open_delay;

  // Optional session scope passed to the pre-lock hook (0 = workspace-wide).
  std::optional<uint64_t> session_id;

  // If set and expired when the worker finishes, on_complete is skipped safely.
  std::optional<Core::ScopedOwnerToken> owner_token;

  // Runs on background std::jthread (zero SDL_GPU / ImGui / live-map writes).
  std::function<JobState(IProgressReporter &)> worker;

  // Runs strictly on the main thread from OperationCoordinator::tick() AFTER
  // the worker thread has joined and active state has been cleared.
  std::function<void(JobState final_state)> on_complete;
};

struct TimeSlicedJobSpec {
  std::unique_ptr<Core::Jobs::ITimeSlicedTask> task;
  std::string title; // Optional override; defaults to task->title()
  std::string initial_stage = "Starting...";
  std::optional<bool> cancellable; // Intersected with task->isCancellable()
  std::optional<std::chrono::milliseconds> modal_open_delay;
  std::optional<uint64_t> session_id;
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
  [[nodiscard]] virtual OperationResourceLock
  activeResourceLocks() const noexcept {
    return OperationResourceLock::None;
  }
  [[nodiscard]] bool locksClientRegistries() const noexcept {
    return hasOperationLock(activeResourceLocks(),
                            OperationResourceLock::ClientRegistries);
  }

  [[nodiscard]] virtual bool startAsync(AsyncOperationSpec spec) = 0;
  [[nodiscard]] virtual bool startTimeSlicedTask(TimeSlicedJobSpec spec) = 0;
  virtual void requestCancel() noexcept = 0;
};

} // namespace MapEditor::Core::UserFeedback
