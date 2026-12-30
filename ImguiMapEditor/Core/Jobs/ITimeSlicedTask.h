#pragma once

#include "Core/Feedback/ProgressTypes.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MapEditor::Core::Jobs {

enum class TaskStepStatus : uint8_t {
  Running = 0,
  Completed = 1,
  Cancelled = 2,
  Failed = 3,
};

/**
 * Main-thread time-sliced job interface (Track B) executed in bounded frame
 * budgets by OperationCoordinator for bulk map operations.
 */
class ITimeSlicedTask {
public:
  using Duration = std::chrono::steady_clock::duration;

  virtual ~ITimeSlicedTask() = default;

  [[nodiscard]] virtual std::string title() const = 0;
  [[nodiscard]] virtual bool isCancellable() const noexcept { return true; }

  virtual bool begin(Core::UserFeedback::IProgressReporter &reporter) = 0;

  [[nodiscard]] virtual TaskStepStatus
  step(Duration budget, Core::UserFeedback::IProgressReporter &reporter) = 0;

  virtual void cancel() = 0;
  virtual void commit() = 0;

  [[nodiscard]] virtual std::string error() const { return {}; }
  [[nodiscard]] virtual std::vector<std::string> warnings() const { return {}; }
};

/**
 * Execute an ITimeSlicedTask synchronously to completion on the caller's thread
 * so synchronous service entry points share the exact same implementation as
 * Track B time-sliced jobs without divergence.
 */
inline TaskStepStatus
runTaskSynchronously(ITimeSlicedTask &task,
                     std::function<void(int)> progress_cb = nullptr) {
  struct SyncReporter final : Core::UserFeedback::IProgressReporter {
    explicit SyncReporter(std::function<void(int)> callback)
        : cb(std::move(callback)) {}
    std::function<void(int)> cb;
    void report(float fraction, std::string_view, std::string_view) override {
      if (cb) {
        const float clamped =
            std::isfinite(fraction) ? std::clamp(fraction, 0.0f, 1.0f) : 0.0f;
        cb(static_cast<int>(clamped * 100.0f + 0.5f));
      }
    }
    void setIndeterminate(std::string_view) override {}
    [[nodiscard]] bool isCancelled() const noexcept override { return false; }
  };

  SyncReporter reporter{std::move(progress_cb)};
  if (!task.begin(reporter)) {
    return TaskStepStatus::Failed;
  }
  constexpr auto kSyncBudget = std::chrono::hours(24);
  TaskStepStatus status = TaskStepStatus::Running;
  while (status == TaskStepStatus::Running) {
    status = task.step(kSyncBudget, reporter);
  }
  if (status == TaskStepStatus::Completed) {
    task.commit();
  } else {
    task.cancel();
  }
  return status;
}

} // namespace MapEditor::Core::Jobs
