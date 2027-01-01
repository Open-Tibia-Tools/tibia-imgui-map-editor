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
#include "Tests/TestEntry.h"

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
  // Long throttle interval verifies delta/stage-change bypass deterministically without sleeps.
  AtomicProgressChannel channel("Test Job", true, true,
                                std::chrono::milliseconds{10000});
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

  // Small delta (< 0.01) within throttle interval on same stage must be throttled
  channel.report(0.104f, "Stage A", "10.4 / 100");
  require(!channel.snapshotIfChanged(seen, snap),
          "Sub-threshold report within throttle interval must be throttled");

  // Stage change MUST bypass throttle even on tiny delta
  channel.report(0.105f, "Stage B", "switched");
  require(channel.snapshotIfChanged(seen, snap),
          "Stage change must bypass throttle");
  require(snap.stage == "Stage B", "Updated stage missing");

  // Delta >= 0.01 publishes immediately
  channel.report(0.12f, "Stage B", "12 / 100");
  require(channel.snapshotIfChanged(seen, snap),
          ">= 0.01 fraction delta must publish");

  // Indeterminate switch publishes
  channel.setIndeterminate("Parsing XML...");
  require(channel.snapshotIfChanged(seen, snap),
          "setIndeterminate must publish");
  require(!snap.determinate && snap.stage == "Parsing XML...",
          "Indeterminate state mismatch");

  // Determinate report restores determinate mode
  channel.report(0.75f, "Finalizing", "3 / 4");
  require(channel.snapshotIfChanged(seen, snap),
          "Determinate report must publish");
  require(snap.determinate && std::fabs(snap.fraction - 0.75f) < 1e-4f &&
              snap.detail == "3 / 4",
          "Determinate report values mismatch");

  // Zero-interval channel publishes even on tiny delta (time-met path)
  {
    AtomicProgressChannel fast_ch("Fast Job", false, true,
                                  std::chrono::milliseconds{0});
    uint64_t fast_seen = 0u;
    ProgressSnapshot fast_snap{};
    fast_ch.report(0.12f, "Stage B");
    require(fast_ch.snapshotIfChanged(fast_seen, fast_snap),
            "First report must publish on zero-interval channel");
    fast_ch.report(0.121f, "Stage B", "12.1 / 100");
    require(fast_ch.snapshotIfChanged(fast_seen, fast_snap),
            "Time-met interval must publish even on tiny delta");
  }

  // Scaled helper + cancel predicate
  auto scaled_int = makeScaledIntProgress(channel, 0.40f, 0.85f, "OTBM");
  scaled_int(0, "Reading OTBM");
  require(channel.snapshotIfChanged(seen, snap), "Scaled int 0% must publish");
  require(std::fabs(snap.fraction - 0.40f) < 1e-4f, "Scaled int low bound");
  scaled_int(100, "Reading OTBM");
  require(channel.snapshotIfChanged(seen, snap),
          "Scaled int 100% must publish");
  require(std::fabs(snap.fraction - 0.85f) < 1e-4f, "Scaled int high bound");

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
  require(coord.isRunning(),
          "isRunning() must be true immediately at t=0ms");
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
  require(!coord.isRunning() && !coord.shouldShowProgressModal(),
          "Coordinator must return to Idle after completion");

  std::cout << "[PASS] Async complete & 150ms deferred-open timer\n";
}

void testAsyncCancelPreLockAndRelease() {
  std::optional<uint64_t> pre_lock_called_for;
  std::promise<void> worker_entered;
  std::atomic<bool> saw_cancel{false};
  std::atomic<bool> done{false};
  bool running_during_on_complete = true;
  JobState final_state = JobState::Idle;

  OperationCoordinator coord;
  coord.setPreLockHook([&](uint64_t sid) { pre_lock_called_for = sid; });

  const bool started = coord.startAsync(AsyncOperationSpec{
      .title = "Saving Map",
      .initial_stage = "Writing OTBM...",
      .cancellable = true,
      .determinate = true,
      .session_id = 42u,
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
        running_during_on_complete = coord.isRunning();
        final_state = st;
        done.store(true, std::memory_order_release);
      },
  });
  require(started, "Locked async job must start");
  require(pre_lock_called_for == 42u,
          "Pre-Lock hook must fire synchronously for session 42");
  require(coord.isRunning(), "Coordinator must be running while worker executes");

  require(worker_entered.get_future().wait_for(std::chrono::seconds{10}) ==
              std::future_status::ready,
          "Timed out waiting for cancellable worker to enter");
  coord.requestCancel();
  require(coord.state() == JobState::Cancelling,
          "State must transition to Cancelling on requestCancel()");

  waitUntilTickCompletes(coord, done);
  require(saw_cancel.load(), "Worker must observe cancellation");
  require(final_state == JobState::Cancelled, "Expected Cancelled state");
  require(!running_during_on_complete,
          "Active state must be released BEFORE on_complete fires");
  require(!coord.isRunning(),
          "Coordinator must stay idle after cancel");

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
      .session_id = 77u,
      .worker =
          [](IProgressReporter &) -> JobState {
        throw std::runtime_error("simulated disk error");
      },
      .on_complete =
          [&](JobState st) {
        first_state = st;
        require(!coord.isRunning(),
                "Coordinator must be idle on failure before on_complete");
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
              .is_operation_blocking = [&]() { return coord.isRunning(); },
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
  require(!coord.isRunning(),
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

void testOperationResourceLocksLifecycle() {
  struct DummyTimeSlicedTask final : ITimeSlicedTask {
    int steps = 0;
    [[nodiscard]] std::string title() const override { return "Dummy Task"; }
    [[nodiscard]] bool isCancellable() const noexcept override { return true; }
    bool begin(IProgressReporter &) override { return true; }
    [[nodiscard]] TaskStepStatus step(Duration, IProgressReporter &) override {
      return ++steps >= 2 ? TaskStepStatus::Completed : TaskStepStatus::Running;
    }
    void commit() override {}
    void cancel() override {}
    [[nodiscard]] std::string error() const override { return {}; }
    [[nodiscard]] std::vector<std::string> warnings() const override {
      return {};
    }
  };

  require(hasOperationLock(
              OperationResourceLock::None | OperationResourceLock::ClientRegistries,
              OperationResourceLock::ClientRegistries),
          "Bitwise OR must preserve ClientRegistries lock flag");
  require((OperationResourceLock::ClientRegistries &
           OperationResourceLock::ClientRegistries) ==
              OperationResourceLock::ClientRegistries,
          "Bitwise AND must match ClientRegistries lock flag");
  require(!hasOperationLock(OperationResourceLock::None,
                            OperationResourceLock::ClientRegistries),
          "None must not report ClientRegistries lock");

  // 1. Default async job has no resource lock.
  {
    OperationCoordinator coord;
    require(coord.activeResourceLocks() == OperationResourceLock::None &&
                !coord.locksClientRegistries(),
            "Idle coordinator must hold no resource locks");
    std::promise<void> entered;
    std::atomic<bool> release{false};
    std::atomic<bool> done{false};
    require(coord.startAsync(AsyncOperationSpec{
                .title = "Save Map",
                .worker =
                    [&](IProgressReporter &reporter) {
                      entered.set_value();
                      while (!release.load(std::memory_order_acquire) &&
                             !reporter.isCancelled()) {
                        std::this_thread::sleep_for(std::chrono::milliseconds{1});
                      }
                      return JobState::Completed;
                    },
                .on_complete = [&](JobState) { done.store(true); },
            }),
            "Default async job must start");
    require(coord.activeResourceLocks() == OperationResourceLock::None &&
                !coord.locksClientRegistries(),
            "Default async job must not lock ClientRegistries");
    require(entered.get_future().wait_for(std::chrono::seconds{5}) ==
                std::future_status::ready,
            "Worker must enter");
    release.store(true, std::memory_order_release);
    waitUntilTickCompletes(coord, done);
    require(coord.activeResourceLocks() == OperationResourceLock::None &&
                !coord.locksClientRegistries(),
            "Completed default async job must stay unlocked");
  }

  // 2. ClientRegistries lock stays active through Running/Cancelling, clears
  //    before on_complete, and does not leak into a chained Stage-2 job.
  {
    OperationCoordinator coord;
    std::promise<void> s1_entered;
    std::promise<void> s2_entered;
    std::atomic<bool> s2_release{false};
    std::atomic<bool> s2_done{false};
    OperationResourceLock locks_in_on_complete =
        OperationResourceLock::ClientRegistries;
    OperationResourceLock locks_during_s2 =
        OperationResourceLock::ClientRegistries;
    require(coord.startAsync(AsyncOperationSpec{
                .title = "Stage 1 Client",
                .cancellable = true,
                .resource_locks = OperationResourceLock::ClientRegistries,
                .worker =
                    [&](IProgressReporter &reporter) {
                      s1_entered.set_value();
                      while (!reporter.isCancelled()) {
                        std::this_thread::sleep_for(std::chrono::milliseconds{1});
                      }
                      return JobState::Cancelled;
                    },
                .on_complete =
                    [&](JobState) {
                      locks_in_on_complete = coord.activeResourceLocks();
                      require(coord.startAsync(AsyncOperationSpec{
                                  .title = "Stage 2 Map",
                                  .worker =
                                      [&](IProgressReporter &reporter) {
                                        s2_entered.set_value();
                                        while (!s2_release.load(
                                                   std::memory_order_acquire) &&
                                               !reporter.isCancelled()) {
                                          std::this_thread::sleep_for(
                                              std::chrono::milliseconds{1});
                                        }
                                        return JobState::Completed;
                                      },
                                  .on_complete =
                                      [&](JobState) { s2_done.store(true); },
                              }),
                              "Stage 2 chained job must start");
                      locks_during_s2 = coord.activeResourceLocks();
                    },
            }),
            "Stage 1 job must start");
    require(coord.activeResourceLocks() ==
                    OperationResourceLock::ClientRegistries &&
                coord.locksClientRegistries(),
            "Stage 1 must immediately report ClientRegistries lock");
    require(s1_entered.get_future().wait_for(std::chrono::seconds{5}) ==
                std::future_status::ready,
            "Stage 1 worker must enter");
    coord.requestCancel();
    require(coord.activeResourceLocks() ==
                    OperationResourceLock::ClientRegistries &&
                coord.locksClientRegistries(),
            "Cancelling Stage 1 must keep ClientRegistries lock until join");
    for (int i = 0; i < 5000 && locks_in_on_complete != OperationResourceLock::None;
         ++i) {
      coord.tick();
      if (locks_in_on_complete == OperationResourceLock::None) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(locks_in_on_complete == OperationResourceLock::None,
            "ClientRegistries lock must clear before on_complete fires");
    require(s2_entered.get_future().wait_for(std::chrono::seconds{5}) ==
                std::future_status::ready,
            "Stage 2 worker must enter");
    require(locks_during_s2 == OperationResourceLock::None,
            "Chained Stage 2 job must not inherit Stage 1 ClientRegistries lock");
    s2_release.store(true, std::memory_order_release);
    waitUntilTickCompletes(coord, s2_done);
    require(!coord.locksClientRegistries(),
            "Coordinator must hold no lock after Stage 2 completes");
  }

  // 3. Failure clears ClientRegistries lock.
  {
    OperationCoordinator coord;
    std::atomic<bool> done{false};
    require(coord.startAsync(AsyncOperationSpec{
                .title = "Stage 1 Failing",
                .resource_locks = OperationResourceLock::ClientRegistries,
                .worker =
                    [](IProgressReporter &) -> JobState {
                      throw std::runtime_error("boom");
                    },
                .on_complete = [&](JobState) { done.store(true); },
            }),
            "Failing locked job must start");
    require(coord.locksClientRegistries(),
            "Failing job must report ClientRegistries while active");
    waitUntilTickCompletes(coord, done);
    require(!coord.locksClientRegistries(),
            "Failed locked job must clear ClientRegistries lock");
  }

  // 4. Time-sliced task holds no ClientRegistries lock.
  {
    OperationCoordinator coord;
    require(coord.startTimeSlicedTask(TimeSlicedJobSpec{
                .task = std::make_unique<DummyTimeSlicedTask>(),
            }),
            "Time-sliced task must start");
    require(coord.activeResourceLocks() == OperationResourceLock::None &&
                !coord.locksClientRegistries(),
            "Time-sliced task must report no resource locks");
    coord.tick();
    coord.tick();
    require(!coord.isRunning() &&
                coord.activeResourceLocks() == OperationResourceLock::None,
            "Coordinator must remain unlocked after time-sliced task finishes");
  }

  // 5. shutdown() clears ClientRegistries lock.
  {
    OperationCoordinator coord;
    std::promise<void> entered;
    require(coord.startAsync(AsyncOperationSpec{
                .title = "Stage 1 Shutdown",
                .resource_locks = OperationResourceLock::ClientRegistries,
                .worker =
                    [&](IProgressReporter &reporter) {
                      entered.set_value();
                      while (!reporter.isCancelled()) {
                        std::this_thread::sleep_for(std::chrono::milliseconds{1});
                      }
                      return JobState::Cancelled;
                    },
            }),
            "Shutdown locked job must start");
    require(entered.get_future().wait_for(std::chrono::seconds{5}) ==
                std::future_status::ready,
            "Shutdown locked worker must enter");
    require(coord.locksClientRegistries(),
            "Lock must be active before shutdown()");
    coord.shutdown();
    require(!coord.isRunning() && !coord.locksClientRegistries(),
            "shutdown() must clear ClientRegistries lock");
  }

  std::cout << "[PASS] OperationResourceLock lifecycle (None, ClientRegistries, cancel, chain, failure, time-sliced, shutdown)\n";
}

} // namespace

TME_TEST_MAIN(OperationCoordinatorTests) {
  try {
    testAtomicProgressChannelThrottleAndScaling();
    testAsyncCompleteAndDeferredOpenTimer();
    testAsyncCancelPreLockAndRelease();
    testAsyncFailureReleaseAndJobChaining();
    testCloseFlowRejectedWhileOperationBlocking();
    testCrossJobProgressVersionCollisionReset();
    testAtomicProgressChannelNoTornOrLostSnapshots();
    testShutdownCancelsAndJoinsWithoutCallback();
    testTimeSlicedOwnerExpiryCancelsWithoutCommit();
    testOperationResourceLocksLifecycle();
    std::cout << "ALL OperationCoordinatorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "OperationCoordinatorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
