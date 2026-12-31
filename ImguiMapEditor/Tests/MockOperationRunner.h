#pragma once

#include "Core/Feedback/IOperationRunner.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Core/Jobs/ITimeSlicedTask.h"
#include <chrono>
#include <string_view>

namespace MapEditor::TestSupport {

struct NullProgressReporter final : Core::UserFeedback::IProgressReporter {
  bool cancelled = false;
  void report(float, std::string_view, std::string_view) override {}
  void setIndeterminate(std::string_view) override {}
  bool isCancelled() const noexcept override { return cancelled; }
};

struct BusyOperationRunner final : Core::UserFeedback::IOperationRunner {
  bool isRunning() const noexcept override { return true; }
  bool startAsync(Core::UserFeedback::AsyncOperationSpec) override {
    return false;
  }
  bool startTimeSlicedTask(Core::UserFeedback::TimeSlicedJobSpec) override {
    return false;
  }
  void requestCancel() noexcept override {}
};

struct TrackingOperationRunner final : Core::UserFeedback::IOperationRunner {
  int async_starts = 0;
  int time_sliced_starts = 0;
  bool isRunning() const noexcept override { return false; }
  bool startAsync(Core::UserFeedback::AsyncOperationSpec) override {
    ++async_starts;
    return true;
  }
  bool startTimeSlicedTask(Core::UserFeedback::TimeSlicedJobSpec) override {
    ++time_sliced_starts;
    return true;
  }
  void requestCancel() noexcept override {}
};

struct StepOnceCancelOperationRunner final
    : Core::UserFeedback::IOperationRunner {
  bool isRunning() const noexcept override { return false; }
  bool startAsync(Core::UserFeedback::AsyncOperationSpec) override {
    return false;
  }
  bool startTimeSlicedTask(Core::UserFeedback::TimeSlicedJobSpec spec) override {
    NullProgressReporter rep;
    if (!spec.task || !spec.task->begin(rep)) {
      return false;
    }
    (void)spec.task->step(std::chrono::nanoseconds(0), rep);
    rep.cancelled = true;
    spec.task->cancel();
    if (spec.on_complete) {
      spec.on_complete(Core::UserFeedback::JobState::Cancelled, {}, {});
    }
    return true;
  }
  void requestCancel() noexcept override {}
};

} // namespace MapEditor::TestSupport
