#include "Application/AppStateManager.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapTabManager.h"
#include "Application/SessionLifecycleManager.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/ChunkedMap.h"
#include "Services/AppSettings.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Feedback/FeedbackService.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::AppLogic;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Core::Jobs;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

using Clock = std::chrono::steady_clock;

Clock::time_point msPoint(int64_t ms) {
  return Clock::time_point{std::chrono::milliseconds{ms}};
}

void waitUntilTickCompletes(OperationCoordinator &coord,
                            const std::atomic<bool> &done_flag,
                            int max_iters = 5000) {
  for (int i = 0; i < max_iters; ++i) {
    coord.tick();
    if (done_flag.load(std::memory_order_acquire)) {
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  throw std::runtime_error("Timed out waiting for OperationCoordinator::tick()");
}

void testAtomicProgressChannelThrottleAndScaling() {
  std::atomic<int64_t> fake_ms{1000};
  auto clock = [&fake_ms]() { return msPoint(fake_ms.load()); };

  AtomicProgressChannel channel("Test Job", true, true,
                                std::chrono::milliseconds{30}, clock);
  ProgressSnapshot snap{};
  uint64_t seen = 0u;
  require(channel.snapshotIfChanged(seen, snap),
          "Initial snapshotIfChanged must return true");
  require(snap.title == "Test Job" && snap.cancellable && snap.determinate,
          "Initial snapshot fields mismatch");
  require(!channel.snapshotIfChanged(seen, snap),
          "Unchanged version must skip copy lock-free");

  // First report always publishes
  channel.report(0.10f, "Stage A", "10 / 100");
  require(channel.snapshotIfChanged(seen, snap), "First report must publish");
  require(snap.stage == "Stage A" && snap.detail == "10 / 100",
          "Stage/detail mismatch on first report");
  require(std::fabs(snap.fraction - 0.10f) < 1e-4f, "Fraction mismatch");

  // Small delta (< 0.01) within < 30 ms on same stage must be throttled
  fake_ms.store(1010);
  channel.report(0.104f, "Stage A", "10.4 / 100");
  require(!channel.snapshotIfChanged(seen, snap),
          "Sub-threshold report within 30ms must be throttled");

  // Stage change MUST bypass throttle even at 15 ms & tiny delta
  fake_ms.store(1015);
  channel.report(0.105f, "Stage B", "switched");
  require(channel.snapshotIfChanged(seen, snap),
          "Stage change must bypass throttle");
  require(snap.stage == "Stage B", "Updated stage missing");

  // Delta >= 0.01 publishes immediately
  fake_ms.store(1016);
  channel.report(0.12f, "Stage B", "12 / 100");
  require(channel.snapshotIfChanged(seen, snap),
          ">= 0.01 fraction delta must publish");

  // Time >= 30 ms publishes even on tiny delta
  fake_ms.store(1050);
  channel.report(0.121f, "Stage B", "12.1 / 100");
  require(channel.snapshotIfChanged(seen, snap),
          ">= 30ms interval must publish");

  // Indeterminate switch publishes
  channel.setIndeterminate("Parsing XML...");
  require(channel.snapshotIfChanged(seen, snap),
          "setIndeterminate must publish");
  require(!snap.determinate && snap.stage == "Parsing XML...",
          "Indeterminate state mismatch");

  // reportPercent restores determinate mode
  channel.reportPercent(75, "Finalizing", "3 / 4");
  require(channel.snapshotIfChanged(seen, snap),
          "reportPercent must publish");
  require(snap.determinate && std::fabs(snap.fraction - 0.75f) < 1e-4f &&
              snap.detail == "3 / 4",
          "reportPercent values mismatch");

  // Scaled helpers + cancel predicate
  fake_ms.store(2000);
  auto scaled_int = makeScaledIntProgress(channel, 0.40f, 0.85f, "OTBM");
  scaled_int(0, "Reading OTBM");
  require(channel.snapshotIfChanged(seen, snap), "Scaled int 0% must publish");
  require(std::fabs(snap.fraction - 0.40f) < 1e-4f, "Scaled int low bound");
  scaled_int(100, "Reading OTBM");
  require(channel.snapshotIfChanged(seen, snap),
          "Scaled int 100% must publish");
  require(std::fabs(snap.fraction - 0.85f) < 1e-4f, "Scaled int high bound");

  auto scaled_float = makeScaledFloatProgress(channel, 0.85f, 1.0f, "Sidecars");
  scaled_float(0.5f);
  require(channel.snapshotIfChanged(seen, snap),
          "Scaled float 50% must publish");
  require(std::fabs(snap.fraction - 0.925f) < 1e-4f,
          "Scaled float midpoint mismatch");

  auto pred = makeCancelPredicate(channel);
  require(!pred(), "Cancel predicate should be false initially");
  channel.requestCancel();
  require(pred(), "Cancel predicate must observe requestCancel()");
  require(channel.snapshotIfChanged(seen, snap) && snap.cancel_requested,
          "Cancel request must bump version and set cancel_requested");

  std::cout << "[PASS] AtomicProgressChannel throttle, version skip & scaling\n";
}

void testAsyncCompleteAndDeferredOpenTimer() {
  std::atomic<int64_t> fake_ms{5000};
  std::promise<void> worker_started;
  std::atomic<bool> allow_finish{false};
  std::atomic<bool> completed{false};
  JobState final_state = JobState::Idle;

  OperationCoordinator coord(std::chrono::milliseconds{150},
                             [&fake_ms]() { return msPoint(fake_ms.load()); });

  const bool started = coord.startAsync(AsyncOperationSpec{
      .title = "Loading Map",
      .initial_stage = "Opening...",
      .cancellable = true,
      .determinate = true,
      .worker =
          [&](IProgressReporter &reporter) -> JobState {
        reporter.report(0.5f, "Reading tiles...", "50 / 100");
        worker_started.set_value();
        while (!allow_finish.load(std::memory_order_acquire) &&
               !reporter.isCancelled()) {
          std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        if (reporter.isCancelled()) {
          return JobState::Cancelled;
        }
        reporter.report(1.0f, "Done");
        return JobState::Completed;
      },
      .on_complete =
          [&](JobState st) {
        final_state = st;
        completed.store(true, std::memory_order_release);
      },
  });
  require(started, "startAsync must succeed when idle");
  require(coord.isBlockingUi(),
          "isBlockingUi() must be true immediately at t=0ms");
  require(!coord.shouldShowProgressModal(),
          "ProgressModal must stay hidden at t=0ms");

  // Reject overlapping exclusive jobs
  require(!coord.startAsync(AsyncOperationSpec{
              .title = "Second Job",
              .worker = [](IProgressReporter &) { return JobState::Completed; },
          }),
          "Overlapping exclusive job must be rejected");

  require(worker_started.get_future().wait_for(std::chrono::seconds{10}) ==
              std::future_status::ready,
          "Timed out waiting for async worker to start");

  fake_ms.store(5149);
  require(!coord.shouldShowProgressModal(),
          "ProgressModal must stay hidden at t=149ms");

  fake_ms.store(5150);
  require(coord.shouldShowProgressModal(),
          "ProgressModal must open at t=150ms");

  uint64_t job_id = 0u;
  uint64_t ver = 0u;
  ProgressSnapshot snap{};
  require(coord.pollProgressSnapshot(job_id, ver, snap),
          "pollProgressSnapshot must deliver worker updates");
  require(job_id > 0u && snap.job_id == job_id,
          "pollProgressSnapshot must populate monotonic job_id");
  require(snap.stage == "Reading tiles..." && snap.detail == "50 / 100",
          "Snapshot stage/detail mismatch");

  allow_finish.store(true, std::memory_order_release);
  waitUntilTickCompletes(coord, completed);

  require(final_state == JobState::Completed, "Expected Completed final state");
  require(!coord.isBlockingUi() && !coord.isRunning() &&
              !coord.shouldShowProgressModal(),
          "Coordinator must return to Idle after completion");
  require(!coord.getLockedSessionId().has_value(),
          "Lock must remain empty after completion");

  std::cout << "[PASS] Async complete & 150ms deferred-open timer\n";
}

void testAsyncCancelPreLockAndRelease() {
  std::optional<uint64_t> pre_lock_called_for;
  std::promise<void> worker_entered;
  std::atomic<bool> saw_cancel{false};
  std::atomic<bool> done{false};
  std::optional<uint64_t> lock_during_on_complete;
  JobState final_state = JobState::Idle;

  OperationCoordinator coord;
  coord.setPreLockHook([&](uint64_t sid) { pre_lock_called_for = sid; });

  const bool started = coord.startAsync(AsyncOperationSpec{
      .title = "Saving Map",
      .initial_stage = "Writing OTBM...",
      .cancellable = true,
      .determinate = true,
      .lock_session_id = 42u,
      .worker =
          [&](IProgressReporter &reporter) -> JobState {
        worker_entered.set_value();
        while (!reporter.isCancelled()) {
          std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        saw_cancel.store(true, std::memory_order_release);
        return JobState::Cancelled;
      },
      .on_complete =
          [&](JobState st) {
        lock_during_on_complete = coord.getLockedSessionId();
        final_state = st;
        done.store(true, std::memory_order_release);
      },
  });
  require(started, "Locked async job must start");
  require(pre_lock_called_for == 42u,
          "Pre-Lock hook must fire synchronously for session 42");
  require(coord.getLockedSessionId() == 42u,
          "Locked session ID must be exposed while running");

  require(worker_entered.get_future().wait_for(std::chrono::seconds{10}) ==
              std::future_status::ready,
          "Timed out waiting for cancellable worker to enter");
  coord.requestCancel();
  require(coord.state() == JobState::Cancelling,
          "State must transition to Cancelling on requestCancel()");

  waitUntilTickCompletes(coord, done);
  require(saw_cancel.load(), "Worker must observe cancellation");
  require(final_state == JobState::Cancelled, "Expected Cancelled state");
  require(!lock_during_on_complete.has_value(),
          "Session lock must be released BEFORE on_complete fires");
  require(!coord.getLockedSessionId().has_value(),
          "Session lock must stay released after cancel");

  std::cout << "[PASS] Async cancel, Pre-Lock hook & lock release\n";
}

void testAsyncFailureReleaseAndJobChaining() {
  std::atomic<bool> second_done{false};
  JobState first_state = JobState::Idle;
  JobState second_state = JobState::Idle;
  bool chained_started = false;
  OperationCoordinator coord;

  const bool started = coord.startAsync(AsyncOperationSpec{
      .title = "Failing Job",
      .lock_session_id = 77u,
      .worker =
          [](IProgressReporter &) -> JobState {
        throw std::runtime_error("simulated disk error");
      },
      .on_complete =
          [&](JobState st) {
        first_state = st;
        require(!coord.getLockedSessionId().has_value(),
                "Lock must be released on failure before on_complete");
        chained_started = coord.startAsync(AsyncOperationSpec{
            .title = "Chained Job",
            .worker = [](IProgressReporter &) { return JobState::Completed; },
            .on_complete =
                [&](JobState st2) {
              second_state = st2;
              second_done.store(true, std::memory_order_release);
            },
        });
      },
  });
  require(started, "Failing job failed to start");

  waitUntilTickCompletes(coord, second_done);
  require(first_state == JobState::Failed,
          "Thrown worker exception must map to JobState::Failed");
  require(chained_started && second_state == JobState::Completed,
          "Chained job started inside on_complete must succeed");

  std::cout << "[PASS] Failure lock release & on_complete job chaining\n";
}

void testCloseFlowRejectedWhileOperationBlocking() {
  std::atomic<bool> release{false};
  std::atomic<bool> done{false};
  OperationCoordinator coord;
  MapTabManager tabs;
  SessionLifecycleManager lifecycle;
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  Services::ClientVersionRegistry version_reg;
  Services::AppSettings app_settings;
  Services::UserFeedback::FeedbackService feedback;

  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(32, 32, 1098, 2, 3, 57);
  tabs.openMap(std::move(map), std::filesystem::path{"test.otbm"});
  tabs.getSession(0)->setModified(true);

  bool quit_called = false;
  CloseFlowCoordinator close_flow(CloseFlowCoordinator::Dependencies{
      .tab_manager = &tabs,
      .session_lifecycle = &lifecycle,
      .state_manager = &state_mgr,
      .version_registry = &version_reg,
      .app_settings = &app_settings,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .quit_application = [&]() { quit_called = true; },
              .is_operation_blocking = [&]() { return coord.isBlockingUi(); },
          },
  });

  require(coord.startAsync(AsyncOperationSpec{
              .title = "Exporting",
              .cancellable = true,
              .worker =
                  [&release](IProgressReporter &reporter) {
                while (!release.load(std::memory_order_acquire) &&
                       !reporter.isCancelled()) {
                  std::this_thread::sleep_for(std::chrono::milliseconds{1});
                }
                return reporter.isCancelled() ? JobState::Cancelled
                                              : JobState::Completed;
              },
              .on_complete = [&](JobState) { done.store(true); },
          }),
          "Job failed to start");

  close_flow.requestWindowClose();
  require(!close_flow.isActive() && !quit_called,
          "CloseFlow must reject window close while exclusive job is running");
  const auto status = feedback.activeStatus();
  require(status.has_value() && status->severity == Severity::Warning,
          "Blocked close request must emit warning status notice");

  release.store(true, std::memory_order_release);
  waitUntilTickCompletes(coord, done);

  std::cout << "[PASS] CloseFlowCoordinator rejects close during exclusive job\n";
}

class MockSlicedTask final : public ITimeSlicedTask {
public:
  explicit MockSlicedTask(int total_steps) : total_steps_(total_steps) {}

  [[nodiscard]] std::string title() const override { return "Mock Slice"; }
  [[nodiscard]] bool isCancellable() const noexcept override { return true; }

  bool begin(IProgressReporter &reporter) override {
    began_ = true;
    reporter.report(0.0f, "Starting slice...");
    return true;
  }

  TaskStepStatus step(Duration, IProgressReporter &reporter) override {
    ++steps_;
    reporter.report(static_cast<float>(steps_) /
                        static_cast<float>(total_steps_),
                    "Stepping...");
    return steps_ >= total_steps_ ? TaskStepStatus::Completed
                                  : TaskStepStatus::Running;
  }

  void cancel() override { cancelled_ = true; }
  void commit() override { committed_ = true; }

  [[nodiscard]] std::string error() const override { return error_; }
  [[nodiscard]] std::vector<std::string> warnings() const override {
    return warnings_;
  }

  bool began_ = false;
  bool cancelled_ = false;
  bool committed_ = false;
  int steps_ = 0;

private:
  int total_steps_ = 3;
  std::string error_;
  std::vector<std::string> warnings_{"sample warning"};
};

void testTimeSlicedTrackB() {
  // 1) Normal completion
  {
    auto task = std::make_unique<MockSlicedTask>(3);
    auto *task_ptr = task.get();
    bool finished = false;
    JobState final_state = JobState::Idle;
    size_t warn_count = 0u;
    OperationCoordinator coord;
    require(coord.startTimeSlicedTask(TimeSlicedJobSpec{
                .task = std::move(task),
                .lock_session_id = 9u,
                .on_complete =
                    [&](JobState st, const std::string &,
                        const std::vector<std::string> &w) {
                  finished = true;
                  final_state = st;
                  warn_count = w.size();
                },
            }),
            "startTimeSlicedTask failed");
    require(task_ptr->began_ && coord.getLockedSessionId() == 9u,
            "Track B begin/lock mismatch");
    coord.tick();
    require(!finished, "Should still be running after step 1");
    coord.tick();
    require(!finished, "Should still be running after step 2");
    coord.tick();
    require(finished && final_state == JobState::Completed && warn_count == 1u,
            "Track B completion mismatch");
    require(!coord.getLockedSessionId().has_value(),
            "Track B must release lock on completion");
  }

  // 2) Cancellation
  {
    auto task2 = std::make_unique<MockSlicedTask>(5);
    bool cancelled_cb = false;
    JobState cancel_state = JobState::Idle;
    OperationCoordinator coord;
    require(coord.startTimeSlicedTask(TimeSlicedJobSpec{
                .task = std::move(task2),
                .on_complete =
                    [&](JobState st, const std::string &,
                        const std::vector<std::string> &) {
                  cancelled_cb = true;
                  cancel_state = st;
                },
            }),
            "startTimeSlicedTask (cancel case) failed");
    coord.tick();
    coord.requestCancel();
    coord.tick();
    require(cancelled_cb && cancel_state == JobState::Cancelled,
            "Track B cancel mismatch");
  }

  std::cout << "[PASS] Track B ITimeSlicedTask complete & cancel\n";
}

void testCrossJobProgressVersionCollisionReset() {
  std::promise<void> job1_entered;
  std::promise<void> job2_entered;
  std::atomic<bool> allow_job2_finish{false};
  std::atomic<bool> job1_done{false};
  std::atomic<bool> job2_done{false};

  OperationCoordinator coord;

  require(coord.startAsync(AsyncOperationSpec{
              .title = "Job One",
              .initial_stage = "Indeterminate One",
              .cancellable = true,
              .determinate = false,
              .worker =
                  [&](IProgressReporter &reporter) {
                job1_entered.set_value();
                while (!reporter.isCancelled()) {
                  std::this_thread::sleep_for(std::chrono::milliseconds{1});
                }
                return JobState::Cancelled;
              },
              .on_complete =
                  [&](JobState) {
                job1_done.store(true, std::memory_order_release);
                require(coord.startAsync(AsyncOperationSpec{
                            .title = "Job Two",
                            .initial_stage = "Indeterminate Two",
                            .cancellable = true,
                            .determinate = false,
                            .worker =
                                [&](IProgressReporter &reporter) {
                              job2_entered.set_value();
                              while (!allow_job2_finish.load(
                                         std::memory_order_acquire) &&
                                     !reporter.isCancelled()) {
                                std::this_thread::sleep_for(
                                    std::chrono::milliseconds{1});
                              }
                              return reporter.isCancelled()
                                         ? JobState::Cancelled
                                         : JobState::Completed;
                            },
                            .on_complete =
                                [&](JobState) {
                              job2_done.store(true, std::memory_order_release);
                            },
                        }),
                        "Chained Job Two must start");
              },
          }),
          "Job One must start");

  require(job1_entered.get_future().wait_for(std::chrono::seconds{10}) ==
              std::future_status::ready,
          "Timed out waiting for Job One worker to enter");

  uint64_t seen_job_id = 0u;
  uint64_t seen_version = 0u;
  ProgressSnapshot snap{};
  require(coord.pollProgressSnapshot(seen_job_id, seen_version, snap),
          "Initial Job One snapshot must be delivered");
  const uint64_t job1_id = seen_job_id;
  require(job1_id > 0u && snap.job_id == job1_id && snap.title == "Job One" &&
              snap.stage == "Indeterminate One" && !snap.cancel_requested,
          "Job One snapshot mismatch");

  // Cancel Job One (bumps version on Job One) and poll it so cached version
  // matches a new job's initial version if job_id were ignored.
  coord.requestCancel();
  require(coord.pollProgressSnapshot(seen_job_id, seen_version, snap) &&
              snap.cancel_requested,
          "Job One cancel snapshot must be observed");

  waitUntilTickCompletes(coord, job1_done);
  require(job2_entered.get_future().wait_for(std::chrono::seconds{10}) ==
              std::future_status::ready,
          "Timed out waiting for Job Two worker to enter");

  // Even without an idle poll between chained Job One and Job Two, a new
  // job_id must reset seen_version and immediately deliver Job Two's snapshot.
  require(coord.pollProgressSnapshot(seen_job_id, seen_version, snap),
          "Chained Job Two must never collide with Job One cached version");
  require(seen_job_id > job1_id && snap.job_id == seen_job_id &&
              snap.title == "Job Two" && snap.stage == "Indeterminate Two" &&
              !snap.cancel_requested,
          "Job Two snapshot must replace Job One stale title/cancel state");

  allow_job2_finish.store(true, std::memory_order_release);
  waitUntilTickCompletes(coord, job2_done);

  // Idle poll clears cached job_id/version cleanly.
  require(!coord.pollProgressSnapshot(seen_job_id, seen_version, snap),
          "Idle poll must return false");
  require(seen_job_id == 0u && seen_version == 0u && snap.title.empty(),
          "Idle poll must reset cached job_id, version, and snapshot");

  std::cout << "[PASS] Cross-job job_id prevents version collision across chained jobs\n";
}

void testAtomicProgressChannelNoTornOrLostSnapshots() {
  constexpr int kIterations = 2000;
  AtomicProgressChannel channel("Stress Job", true, true,
                                std::chrono::milliseconds{0});
  std::atomic<bool> producer_done{false};

  std::jthread producer([&](std::stop_token stop_token) {
    for (int i = 1; i <= kIterations && !stop_token.stop_requested(); ++i) {
      const float frac = static_cast<float>(i) / static_cast<float>(kIterations);
      const std::string stage = "stage_" + std::to_string(i);
      const std::string detail = "detail_" + std::to_string(i);
      channel.report(frac, stage, detail);
    }
    producer_done.store(true, std::memory_order_release);
  });

  uint64_t seen_version = 0u;
  ProgressSnapshot snap{};
  auto verifyConsistent = [](const ProgressSnapshot &s) {
    if (s.stage.empty()) {
      return;
    }
    require(s.stage.rfind("stage_", 0) == 0 && s.detail.rfind("detail_", 0) == 0,
            "Unexpected stage/detail format");
    const int stage_idx = std::stoi(s.stage.substr(6));
    const int detail_idx = std::stoi(s.detail.substr(7));
    const float expected_frac =
        static_cast<float>(stage_idx) / static_cast<float>(kIterations);
    require(stage_idx == detail_idx &&
                std::fabs(s.fraction - expected_frac) < 1e-5f,
            "Torn snapshot detected in AtomicProgressChannel");
  };

  while (!producer_done.load(std::memory_order_acquire)) {
    if (channel.snapshotIfChanged(seen_version, snap)) {
      verifyConsistent(snap);
    }
    verifyConsistent(channel.snapshot());
  }
  producer.join();

  // Final update must NEVER be lost even if a poll raced right before it.
  if (channel.snapshotIfChanged(seen_version, snap)) {
    verifyConsistent(snap);
  }
  require(snap.stage == ("stage_" + std::to_string(kIterations)) &&
              snap.detail == ("detail_" + std::to_string(kIterations)) &&
              std::fabs(snap.fraction - 1.0f) < 1e-5f,
          "Final AtomicProgressChannel update was lost");

  std::cout << "[PASS] AtomicProgressChannel zero torn snapshots and zero lost updates\n";
}

void testShutdownCancelsAndJoinsWithoutCallback() {
  std::promise<void> entered;
  std::atomic<bool> callback_fired{false};
  std::atomic<bool> worker_exited{false};
  OperationCoordinator coord;

  require(coord.startAsync(AsyncOperationSpec{
              .title = "Shutdown Test",
              .cancellable = true,
              .worker =
                  [&](IProgressReporter &reporter) {
                entered.set_value();
                while (!reporter.isCancelled()) {
                  std::this_thread::sleep_for(std::chrono::milliseconds{1});
                }
                worker_exited.store(true, std::memory_order_release);
                return JobState::Cancelled;
              },
              .on_complete = [&](JobState) { callback_fired.store(true); },
          }),
          "Shutdown test job failed to start");

  require(entered.get_future().wait_for(std::chrono::seconds{10}) ==
              std::future_status::ready,
          "Timed out waiting for shutdown test worker to enter");
  coord.shutdown();
  require(worker_exited.load(), "shutdown() must synchronously join worker");
  require(!callback_fired.load(),
          "shutdown() must NOT invoke UI on_complete callback");
  require(!coord.isRunning() && !coord.isBlockingUi(),
          "Coordinator must be idle after shutdown()");

  std::cout << "[PASS] shutdown() cancels and joins without firing callbacks\n";
}

void testTimeSlicedOwnerExpiryCancelsWithoutCommit() {
  struct OwnerExpiryTask final : ITimeSlicedTask {
    int &steps_run;
    bool &committed;
    bool &cancelled;
    Core::ScopedOwner *expire_during_step;

    OwnerExpiryTask(int &s, bool &c, bool &x, Core::ScopedOwner *exp)
        : steps_run(s), committed(c), cancelled(x), expire_during_step(exp) {}

    [[nodiscard]] std::string title() const override { return "Owner Expiry"; }
    [[nodiscard]] bool isCancellable() const noexcept override { return true; }
    bool begin(IProgressReporter &) override { return true; }

    [[nodiscard]] TaskStepStatus step(Duration, IProgressReporter &) override {
      ++steps_run;
      if (expire_during_step != nullptr) {
        expire_during_step->cancelPending();
        return TaskStepStatus::Completed;
      }
      return steps_run >= 2 ? TaskStepStatus::Completed
                            : TaskStepStatus::Running;
    }
    void commit() override { committed = true; }
    void cancel() override { cancelled = true; }
    [[nodiscard]] std::string error() const override { return {}; }
    [[nodiscard]] std::vector<std::string> warnings() const override {
      return {};
    }
  };

  // Case A: owner expires before step() runs -> step() & commit() skipped, cancel() runs.
  {
    OperationCoordinator coord;
    Core::ScopedOwner owner;
    int steps = 0;
    bool committed = false;
    bool cancelled = false;
    bool cb_called = false;
    require(coord.startTimeSlicedTask(TimeSlicedJobSpec{
                .task = std::make_unique<OwnerExpiryTask>(steps, committed,
                                                          cancelled, nullptr),
                .owner_token = owner.token(),
                .on_complete =
                    [&](JobState, const std::string &,
                        std::vector<std::string>) { cb_called = true; },
            }),
            "Failed to start Expiry Before Step task");
    owner.cancelPending();
    coord.tick();
    require(!coord.isRunning() && steps == 0 && !committed && cancelled &&
                !cb_called,
            "Expired owner_token before step() must skip step/commit, call cancel(), and drop on_complete");
  }

  // Case B: owner expires inside final step() -> commit() skipped, cancel() runs.
  {
    OperationCoordinator coord;
    Core::ScopedOwner owner;
    int steps = 0;
    bool committed = false;
    bool cancelled = false;
    bool cb_called = false;
    require(coord.startTimeSlicedTask(TimeSlicedJobSpec{
                .task = std::make_unique<OwnerExpiryTask>(steps, committed,
                                                          cancelled, &owner),
                .owner_token = owner.token(),
                .on_complete =
                    [&](JobState, const std::string &,
                        std::vector<std::string>) { cb_called = true; },
            }),
            "Failed to start Expiry Inside Step task");
    coord.tick();
    require(!coord.isRunning() && steps == 1 && !committed && cancelled &&
                !cb_called,
            "Expired owner_token during step() must skip commit(), call cancel(), and drop on_complete");
  }

  std::cout << "[PASS] Time-sliced task owner_token expiry skips step/commit and cancels cleanly\n";
}

} // namespace

int main() {
  try {
    testAtomicProgressChannelThrottleAndScaling();
    testAsyncCompleteAndDeferredOpenTimer();
    testAsyncCancelPreLockAndRelease();
    testAsyncFailureReleaseAndJobChaining();
    testCloseFlowRejectedWhileOperationBlocking();
    testTimeSlicedTrackB();
    testCrossJobProgressVersionCollisionReset();
    testAtomicProgressChannelNoTornOrLostSnapshots();
    testShutdownCancelsAndJoinsWithoutCallback();
    testTimeSlicedOwnerExpiryCancelsWithoutCommit();
    std::cout << "ALL OperationCoordinatorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "OperationCoordinatorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
