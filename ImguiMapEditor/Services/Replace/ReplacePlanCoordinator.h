#pragma once

#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/Position.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/ReplacePlanService.h"
#include "Services/Replace/ReplaceSessionState.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
class ItemDefinitionStore;
namespace History {
class HistoryManager;
} // namespace History
} // namespace Domain

namespace Services {

namespace Selection {
class SelectionService;
} // namespace Selection

namespace Replace {

struct PlanTargetBinding {
  Domain::ChunkedMap *map = nullptr;
  const Domain::ItemDefinitionStore *item_store = nullptr;
  Domain::History::HistoryManager *history = nullptr;
  Services::Selection::SelectionService *selection = nullptr;
  Brushes::BrushRegistry *brush_registry = nullptr;
  uint64_t catalog_epoch = 0ULL;
  uint64_t map_mutation_epoch = 0ULL;

  [[nodiscard]] bool isValid() const noexcept {
    return map != nullptr && item_store != nullptr;
  }
};

struct PlanStepOutcome {
  enum class Kind : uint8_t {
    IdleOrRunning = 0,
    CancelledInvalidBinding = 1,
    NoMatches = 2,
    ReadyForConfirm = 3,
  };

  Kind kind = Kind::IdleOrRunning;
  uint64_t session_id = 0ULL;
  std::string confirm_title;
  std::string confirm_message;
};

enum class ApplyNoticeLevel : uint8_t {
  Info,
  Success,
  Warning,
  Error,
};

struct ApplyNotice {
  ApplyNoticeLevel level = ApplyNoticeLevel::Info;
  std::string message;
};

/**
 * Coordinates ReplacePlanService execution, persistent pooled dry-run
 * telemetry and live preview snapshots, pending-confirmation plan state,
 * and human-readable feedback formatting.
 */
class ReplacePlanCoordinator {
public:
  static constexpr size_t kMaxConfirmDisplayedRows = 15u;

  ReplacePlanCoordinator();
  ~ReplacePlanCoordinator();

  ReplacePlanCoordinator(const ReplacePlanCoordinator &) = delete;
  ReplacePlanCoordinator &operator=(const ReplacePlanCoordinator &) = delete;

  void startPlanForSession(
      uint64_t session_id, ReplaceSessionState &state,
      const PlanTargetBinding &binding,
      const std::function<Domain::Replace::ViewportRegion()>
          &build_viewport_region);

  [[nodiscard]] PlanStepOutcome stepActivePlan(
      std::chrono::microseconds budget,
      const std::function<PlanTargetBinding(uint64_t)> &resolve_binding,
      const std::function<bool(uint64_t)> &resolve_post_borderize);

  void cancelActivePlan() noexcept;
  void cancelForSession(uint64_t session_id) noexcept;
  void cancelIfDifferentSession(uint64_t session_id) noexcept;
  void dismissPendingExecute() noexcept { pending_plan_.reset(); }

  [[nodiscard]] std::optional<uint64_t> getPendingSessionId() const noexcept {
    return pending_plan_ ? std::optional<uint64_t>(pending_plan_->session_id)
                         : std::nullopt;
  }
  [[nodiscard]] size_t getPendingPlanTileCount() const noexcept {
    return pending_plan_ ? pending_plan_->plan.tile_ops.size() : 0u;
  }
  [[nodiscard]] std::optional<Domain::Replace::ReplacePlan>
  takePendingPlanFor(uint64_t session_id);

  [[nodiscard]] Domain::Replace::ReplaceApplyResult
  applyPendingPlan(const PlanTargetBinding &binding, bool post_borderize);

  [[nodiscard]] std::unique_ptr<Core::Jobs::ITimeSlicedTask>
  createPendingApplyTask(
      uint64_t session_id, const PlanTargetBinding &binding,
      bool post_borderize,
      std::shared_ptr<Domain::Replace::ReplaceApplyResult> out_result,
      std::function<void(std::span<const Domain::Position>)>
          on_rollback_positions);

  void syncStaticDiagnostics(ReplaceSessionState &state,
                             const PlanTargetBinding &binding,
                             bool force = false) const;
  void refreshDryRunTelemetry(ReplaceSessionState &state,
                              const PlanTargetBinding &binding,
                              const Domain::Replace::ViewportRegion &viewport);
  void startDryRunTelemetry(
      uint64_t session_id, ReplaceSessionState &state,
      const PlanTargetBinding &binding,
      const Domain::Replace::ViewportRegion &viewport,
      std::chrono::microseconds initial_budget = std::chrono::milliseconds(12));
  bool stepDryRunTelemetry(
      uint64_t session_id, ReplaceSessionState &state,
      const PlanTargetBinding &binding,
      std::chrono::microseconds budget = std::chrono::milliseconds(12));
  void cancelActiveTelemetry() noexcept;
  void cancelTelemetryForSession(uint64_t session_id) noexcept;
  [[nodiscard]] bool isTelemetryRunning() const noexcept {
    return telemetry_planner_.isActive();
  }
  [[nodiscard]] bool isTelemetryRunningFor(uint64_t session_id) const noexcept {
    return telemetry_planner_.isActive() && active_telemetry_session_id_ &&
           *active_telemetry_session_id_ == session_id;
  }
  [[nodiscard]] ReplacePlanProgress getTelemetryProgress() const noexcept {
    return telemetry_planner_.getProgress();
  }
  void updatePreviewSnapshot(ReplaceSessionState &state,
                             const PlanTargetBinding &binding,
                             const Domain::Replace::ViewportRegion &viewport);
  void updateLiveArtifacts(ReplaceSessionState &state,
                           const PlanTargetBinding &binding,
                           const Domain::Replace::ViewportRegion &viewport,
                           std::chrono::milliseconds dry_run_debounce);

  [[nodiscard]] bool isPlanRunning() const noexcept {
    return plan_service_.isActive();
  }
  [[nodiscard]] ReplacePlanProgress getPlanProgress() const noexcept {
    return plan_service_.getProgress();
  }
  [[nodiscard]] ReplacePlanState getPlanState() const noexcept {
    return plan_service_.getState();
  }
  [[nodiscard]] bool hasPendingConfirmation() const noexcept {
    return pending_plan_.has_value();
  }
  [[nodiscard]] bool
  hasPendingConfirmationFor(uint64_t session_id) const noexcept {
    return pending_plan_.has_value() && pending_plan_->session_id == session_id;
  }
  [[nodiscard]] bool isActivePlanFirstFrame() const noexcept {
    return active_plan_first_frame_;
  }

  [[nodiscard]] static std::string
  formatConfirmMessage(const Domain::Replace::ReplacePlan &plan,
                       bool post_borderize);
  [[nodiscard]] static std::string
  formatApplySuccessStatus(const Domain::Replace::ReplaceApplyResult &result);
  [[nodiscard]] static ApplyNotice
  formatApplyNotice(const Domain::Replace::ReplaceApplyResult &result);
  [[nodiscard]] static std::string
  formatAutoMatchFeedback(std::string_view brush_name,
                          const Domain::Replace::AutoMatchReport &report);

private:
  struct PendingPlan {
    uint64_t session_id = 0ULL;
    Domain::Replace::ReplacePlan plan{};
  };

  void cancelRunningPlanOnly() noexcept;

  // Shared across all three planners; declared first so planners are destroyed
  // before the pool tears down its worker threads.
  std::unique_ptr<SyncForkJoinPool> shared_worker_pool_;
  ReplacePlanService plan_service_;
  ReplacePlanService preview_planner_;
  ReplacePlanService telemetry_planner_;

  std::optional<uint64_t> active_plan_session_id_;
  const Domain::ChunkedMap *active_plan_map_ = nullptr;
  bool active_plan_first_frame_ = true;
  std::optional<PendingPlan> pending_plan_;

  std::optional<uint64_t> active_telemetry_session_id_;
  const Domain::ChunkedMap *active_telemetry_map_ = nullptr;
  const Domain::ItemDefinitionStore *active_telemetry_item_store_ = nullptr;
  uint64_t active_telemetry_catalog_epoch_ = 0ULL;
  TelemetryCacheKey active_telemetry_key_{};
};

} // namespace Replace
} // namespace Services
} // namespace MapEditor
