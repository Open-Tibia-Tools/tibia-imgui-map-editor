#include "Services/Replace/ReplacePlanCoordinator.h"

#include "Domain/ChunkedMap.h"
#include "Services/Replace/ReplaceApplyService.h"
#include "Services/Replace/RuleModel.h"
#include "Services/Replace/SyncForkJoinPool.h"

#include <algorithm>
#include <format>
#include <utility>

namespace MapEditor::Services::Replace {

using namespace Domain::Replace;

ReplacePlanCoordinator::ReplacePlanCoordinator()
    : shared_worker_pool_(std::make_unique<SyncForkJoinPool>(
          SyncForkJoinPool::defaultWorkerCount())),
      plan_service_(shared_worker_pool_.get()),
      preview_planner_(shared_worker_pool_.get()),
      telemetry_planner_(shared_worker_pool_.get()) {}

ReplacePlanCoordinator::~ReplacePlanCoordinator() {
  plan_service_.cancel();
  preview_planner_.cancel();
  telemetry_planner_.cancel();
}

void ReplacePlanCoordinator::startPlanForSession(
    uint64_t session_id, ReplaceSessionState &state,
    const PlanTargetBinding &binding,
    const std::function<ViewportRegion()> &build_viewport_region) {
  ReplacePlanRequest req{
      .groups = state.rule_model.getRules(),
      .scope = state.scope,
      .selection_mode = SelectionTargetMode::SelectedEntities,
  };
  if (state.scope == ReplaceScope::Viewport && build_viewport_region) {
    req.viewport = build_viewport_region();
  }
  if (state.live_preview_enabled) {
    if (state.preview_seed == 0ULL) {
      state.preview_seed = generateNonZeroSeed();
    }
    req.seed = state.preview_seed;
    req.use_position_hash_rng = true;
  }

  cancelActivePlan();
  plan_service_.start({
      .map = binding.map,
      .item_store = binding.item_store,
      .selection = binding.selection,
      .map_mutation_epoch = binding.map_mutation_epoch,
      .request = std::move(req),
  });
  active_plan_session_id_ = session_id;
  active_plan_map_ = binding.map;
  active_plan_first_frame_ = true;
}

PlanStepOutcome ReplacePlanCoordinator::stepActivePlan(
    std::chrono::microseconds budget,
    const std::function<PlanTargetBinding(uint64_t)> &resolve_binding,
    const std::function<bool(uint64_t)> &resolve_post_borderize) {
  if (!active_plan_session_id_ || !resolve_binding) {
    cancelActivePlan();
    return {.kind = PlanStepOutcome::Kind::CancelledInvalidBinding};
  }

  const uint64_t sid = *active_plan_session_id_;
  const PlanTargetBinding binding = resolve_binding(sid);
  if (!binding.isValid() || binding.map != active_plan_map_) {
    cancelActivePlan();
    return {.kind = PlanStepOutcome::Kind::CancelledInvalidBinding,
            .session_id = sid};
  }

  active_plan_first_frame_ = false;
  if (!plan_service_.step(budget)) {
    return {.kind = PlanStepOutcome::Kind::IdleOrRunning, .session_id = sid};
  }

  ReplacePlan plan = plan_service_.takePlan();
  active_plan_session_id_.reset();
  active_plan_map_ = nullptr;
  active_plan_first_frame_ = true;

  if (plan.total_potential_matches == 0u) {
    return {.kind = PlanStepOutcome::Kind::NoMatches, .session_id = sid};
  }

  const bool post_borderize =
      resolve_post_borderize ? resolve_post_borderize(sid) : false;
  std::string message = formatConfirmMessage(plan, post_borderize);
  pending_plan_ = PendingPlan{.session_id = sid, .plan = std::move(plan)};

  return {
      .kind = PlanStepOutcome::Kind::ReadyForConfirm,
      .session_id = sid,
      .confirm_title = "Confirm Bulk Replacement",
      .confirm_message = std::move(message),
  };
}

void ReplacePlanCoordinator::cancelRunningPlanOnly() noexcept {
  plan_service_.cancel();
  active_plan_session_id_.reset();
  active_plan_map_ = nullptr;
  active_plan_first_frame_ = true;
}

void ReplacePlanCoordinator::cancelActivePlan() noexcept {
  cancelRunningPlanOnly();
  pending_plan_.reset();
  cancelActiveTelemetry();
}

void ReplacePlanCoordinator::cancelForSession(uint64_t session_id) noexcept {
  if (active_plan_session_id_ && *active_plan_session_id_ == session_id) {
    cancelRunningPlanOnly();
  }
  if (pending_plan_ && pending_plan_->session_id == session_id) {
    pending_plan_.reset();
  }
  cancelTelemetryForSession(session_id);
}

void ReplacePlanCoordinator::cancelIfDifferentSession(
    uint64_t session_id) noexcept {
  if (active_plan_session_id_ && *active_plan_session_id_ != session_id) {
    cancelRunningPlanOnly();
  }
  if (pending_plan_ && pending_plan_->session_id != session_id) {
    pending_plan_.reset();
  }
  if (active_telemetry_session_id_ &&
      *active_telemetry_session_id_ != session_id) {
    cancelActiveTelemetry();
  }
}

std::optional<ReplacePlan>
ReplacePlanCoordinator::takePendingPlanFor(uint64_t session_id) {
  if (!pending_plan_ || pending_plan_->session_id != session_id) {
    return std::nullopt;
  }
  ReplacePlan plan = std::move(pending_plan_->plan);
  pending_plan_.reset();
  return plan;
}

ReplaceApplyResult ReplacePlanCoordinator::applyPendingPlan(
    const PlanTargetBinding &binding, bool post_borderize) {
  if (!pending_plan_) {
    return {.status = ReplaceApplyStatus::EmptyPlan};
  }
  PendingPlan pending = std::move(*pending_plan_);
  pending_plan_.reset();

  return ReplaceApplyService::apply(
      {
          .map = binding.map,
          .item_store = binding.item_store,
          .history = binding.history,
          .selection = binding.selection,
          .brush_registry = binding.brush_registry,
          .expected_map_mutation_epoch = binding.map_mutation_epoch,
          .options = {.post_borderize = post_borderize},
      },
      pending.plan);
}

std::unique_ptr<Core::Jobs::ITimeSlicedTask>
ReplacePlanCoordinator::createPendingApplyTask(
    uint64_t session_id, const PlanTargetBinding &binding, bool post_borderize,
    std::shared_ptr<ReplaceApplyResult> out_result,
    std::function<void(std::span<const Domain::Position>)>
        on_rollback_positions) {
  auto plan = takePendingPlanFor(session_id);
  if (!plan) {
    return nullptr;
  }
  return ReplaceApplyService::createApplyTask({
      .context =
          {
              .map = binding.map,
              .item_store = binding.item_store,
              .history = binding.history,
              .selection = binding.selection,
              .brush_registry = binding.brush_registry,
              .expected_map_mutation_epoch = binding.map_mutation_epoch,
              .options = {.post_borderize = post_borderize},
          },
      .plan = std::move(*plan),
      .result = std::move(out_result),
      .on_rollback_positions = std::move(on_rollback_positions),
  });
}

void ReplacePlanCoordinator::syncStaticDiagnostics(
    ReplaceSessionState &state, const PlanTargetBinding &binding,
    bool force) const {
  const bool store_changed = (state.diag_item_store != binding.item_store) ||
                             (state.diag_catalog_epoch != binding.catalog_epoch);
  if (!force && !store_changed &&
      state.row_telemetry.size() == state.rule_model.getRuleCount()) {
    return;
  }

  auto fresh = RuleModel::computeRowDiagnostics(state.rule_model.getRules(),
                                                binding.item_store);
  if (!force && !store_changed && fresh.size() == state.row_telemetry.size()) {
    for (size_t i = 0u; i < fresh.size(); ++i) {
      fresh[i].potential_hits = state.row_telemetry[i].potential_hits;
      fresh[i].hits_known = state.row_telemetry[i].hits_known;
    }
  }
  state.row_telemetry = std::move(fresh);
  state.diag_item_store = binding.item_store;
  state.diag_catalog_epoch = binding.catalog_epoch;
}

void ReplacePlanCoordinator::refreshDryRunTelemetry(
    ReplaceSessionState &state, const PlanTargetBinding &binding,
    const ViewportRegion &viewport) {
  cancelActiveTelemetry();
  auto telemetry = RuleModel::computeRowDiagnostics(state.rule_model.getRules(),
                                                    binding.item_store);
  const ReplacePlan dry_plan = telemetry_planner_.planAll({
      .map = binding.map,
      .item_store = binding.item_store,
      .selection = binding.selection,
      .map_mutation_epoch = binding.map_mutation_epoch,
      .request =
          {
              .groups = state.rule_model.getRules(),
              .scope = state.scope,
              .viewport = (state.scope == ReplaceScope::Viewport)
                              ? viewport
                              : ViewportRegion{},
              .selection_mode = SelectionTargetMode::SelectedEntities,
              .seed = 1ULL,
              .use_position_hash_rng = true,
          },
  });

  const size_t count =
      std::min(telemetry.size(), dry_plan.per_row_stats.size());
  for (size_t i = 0u; i < count; ++i) {
    telemetry[i].potential_hits = dry_plan.per_row_stats[i].potential_hits;
    telemetry[i].hits_known = true;
  }
  state.row_telemetry = std::move(telemetry);
  state.diag_item_store = binding.item_store;
  state.diag_catalog_epoch = binding.catalog_epoch;
  state.dry_run_dirty = false;
  state.telemetry_cache_key = state.makeTelemetryKey(
      static_cast<uint64_t>(binding.map->getRevision()),
      binding.map_mutation_epoch, viewport);
  state.pending_telemetry_key = state.telemetry_cache_key;
}

void ReplacePlanCoordinator::startDryRunTelemetry(
    uint64_t session_id, ReplaceSessionState &state,
    const PlanTargetBinding &binding, const ViewportRegion &viewport,
    std::chrono::microseconds initial_budget) {
  cancelActiveTelemetry();
  if (!binding.isValid()) {
    return;
  }

  state.row_telemetry = RuleModel::computeRowDiagnostics(
      state.rule_model.getRules(), binding.item_store);
  state.diag_item_store = binding.item_store;
  state.diag_catalog_epoch = binding.catalog_epoch;

  const TelemetryCacheKey key = state.makeTelemetryKey(
      static_cast<uint64_t>(binding.map->getRevision()),
      binding.map_mutation_epoch, viewport);

  telemetry_planner_.start({
      .map = binding.map,
      .item_store = binding.item_store,
      .selection = binding.selection,
      .map_mutation_epoch = binding.map_mutation_epoch,
      .request =
          {
              .groups = state.rule_model.getRules(),
              .scope = state.scope,
              .viewport = (state.scope == ReplaceScope::Viewport)
                              ? viewport
                              : ViewportRegion{},
              .selection_mode = SelectionTargetMode::SelectedEntities,
              .seed = 1ULL,
              .use_position_hash_rng = true,
          },
  });
  active_telemetry_session_id_ = session_id;
  active_telemetry_map_ = binding.map;
  active_telemetry_item_store_ = binding.item_store;
  active_telemetry_catalog_epoch_ = binding.catalog_epoch;
  active_telemetry_key_ = key;

  (void)stepDryRunTelemetry(session_id, state, binding, initial_budget);
}

bool ReplacePlanCoordinator::stepDryRunTelemetry(
    uint64_t session_id, ReplaceSessionState &state,
    const PlanTargetBinding &binding, std::chrono::microseconds budget) {
  if (!telemetry_planner_.isActive() || !active_telemetry_session_id_ ||
      *active_telemetry_session_id_ != session_id) {
    return false;
  }
  if (!binding.isValid() || binding.map != active_telemetry_map_ ||
      binding.item_store != active_telemetry_item_store_ ||
      binding.catalog_epoch != active_telemetry_catalog_epoch_ ||
      static_cast<uint64_t>(binding.map->getRevision()) !=
          active_telemetry_key_.map_revision ||
      binding.map_mutation_epoch != active_telemetry_key_.map_mutation_epoch ||
      state.rule_model.getRevision() != active_telemetry_key_.rules_revision ||
      state.scope != active_telemetry_key_.scope) {
    cancelActiveTelemetry();
    return false;
  }

  if (!telemetry_planner_.step(budget)) {
    return false;
  }

  const ReplacePlan dry_plan = telemetry_planner_.takePlan();
  auto telemetry = RuleModel::computeRowDiagnostics(state.rule_model.getRules(),
                                                    binding.item_store);
  const size_t count =
      std::min(telemetry.size(), dry_plan.per_row_stats.size());
  for (size_t i = 0u; i < count; ++i) {
    telemetry[i].potential_hits = dry_plan.per_row_stats[i].potential_hits;
    telemetry[i].hits_known = true;
  }
  state.row_telemetry = std::move(telemetry);
  state.diag_item_store = binding.item_store;
  state.diag_catalog_epoch = binding.catalog_epoch;
  state.dry_run_dirty = false;
  state.telemetry_cache_key = active_telemetry_key_;
  state.pending_telemetry_key = active_telemetry_key_;

  active_telemetry_session_id_.reset();
  active_telemetry_map_ = nullptr;
  active_telemetry_item_store_ = nullptr;
  active_telemetry_catalog_epoch_ = 0ULL;
  active_telemetry_key_ = {};
  return true;
}

void ReplacePlanCoordinator::cancelActiveTelemetry() noexcept {
  telemetry_planner_.cancel();
  active_telemetry_session_id_.reset();
  active_telemetry_map_ = nullptr;
  active_telemetry_item_store_ = nullptr;
  active_telemetry_catalog_epoch_ = 0ULL;
  active_telemetry_key_ = {};
}

void ReplacePlanCoordinator::cancelTelemetryForSession(
    uint64_t session_id) noexcept {
  if (active_telemetry_session_id_ &&
      *active_telemetry_session_id_ == session_id) {
    cancelActiveTelemetry();
  }
}

void ReplacePlanCoordinator::updatePreviewSnapshot(
    ReplaceSessionState &state, const PlanTargetBinding &binding,
    const ViewportRegion &viewport) {
  if (state.preview_seed == 0ULL) {
    state.preview_seed = generateNonZeroSeed();
  }
  const PreviewCacheKey key = state.makePreviewKey(
      static_cast<uint64_t>(binding.map->getRevision()),
      binding.map_mutation_epoch, viewport);
  if (key == state.preview_cache_key) {
    return;
  }

  // Strictly read-only: never mutates ChunkedMap or HistoryManager.
  state.preview_snapshot = preview_planner_.buildPreviewSnapshotWithPool({
      .map = binding.map,
      .item_store = binding.item_store,
      .selection = binding.selection,
      .map_mutation_epoch = binding.map_mutation_epoch,
      .rules_epoch = state.rule_model.getRevision(),
      .seed = state.preview_seed,
      .scope = state.scope,
      .active_viewport = viewport,
      .selection_mode = SelectionTargetMode::SelectedEntities,
      .groups = state.rule_model.getRules(),
  });
  state.preview_cache_key = key;
}

void ReplacePlanCoordinator::updateLiveArtifacts(
    ReplaceSessionState &state, const PlanTargetBinding &binding,
    const ViewportRegion &viewport,
    std::chrono::milliseconds dry_run_debounce) {
  const auto now = std::chrono::steady_clock::now();
  const TelemetryCacheKey desired_key = state.makeTelemetryKey(
      static_cast<uint64_t>(binding.map->getRevision()),
      binding.map_mutation_epoch, viewport);
  if (desired_key != state.telemetry_cache_key) {
    if (desired_key != state.pending_telemetry_key) {
      state.pending_telemetry_key = desired_key;
      state.dry_run_dirty = true;
      state.dry_run_dirty_since = now;
      for (RuleRowTelemetry &row : state.row_telemetry) {
        row.hits_known = false;
      }
    }
    if (state.scope != ReplaceScope::AllMap && state.dry_run_dirty &&
        !isTelemetryRunning() &&
        (now - state.dry_run_dirty_since >= dry_run_debounce)) {
      refreshDryRunTelemetry(state, binding, viewport);
    }
  }

  if (state.live_preview_enabled) {
    updatePreviewSnapshot(state, binding, viewport);
  } else if (state.preview_snapshot.enabled) {
    state.preview_snapshot = {};
    state.preview_cache_key.valid = false;
  }
}

std::string ReplacePlanCoordinator::formatConfirmMessage(
    const ReplacePlan &plan, bool post_borderize) {
  std::string msg = std::format("Up to {} item(s) can be replaced:",
                                plan.total_potential_matches);
  size_t shown = 0u;
  size_t hidden = 0u;
  for (const auto &row : plan.per_row_stats) {
    if (row.potential_hits == 0u) {
      continue;
    }
    if (shown < kMaxConfirmDisplayedRows) {
      msg += std::format("\n  Rule {}: {} hit(s)", row.row_index + 1u,
                         row.potential_hits);
      ++shown;
    } else {
      ++hidden;
    }
  }
  if (hidden > 0u) {
    msg += std::format("\n  ... and {} more rule(s)", hidden);
  }
  if (post_borderize) {
    msg += "\n\nPost-borderize will re-align affected borders & walls.";
  }
  msg += "\n\nThis operation can be undone with Ctrl+Z.";
  return msg;
}

std::string ReplacePlanCoordinator::formatApplySuccessStatus(
    const ReplaceApplyResult &result) {
  std::string msg =
      (result.added_count == 0u && result.removed_count == 0u)
          ? std::format("Replaced {} item(s) on {} tile(s) (Ctrl+Z to undo)",
                        result.replaced_count, result.affected_tiles)
          : std::format(
                "Replaced {}, added {}, removed {} item(s) on {} tile(s) "
                "(Ctrl+Z to undo)",
                result.replaced_count, result.added_count, result.removed_count,
                result.affected_tiles);
  if (result.post_borderize_applied) {
    msg += " [borders re-aligned]";
  } else if (result.post_borderize_skipped_limit) {
    msg += " [post-borderize skipped: tile limit exceeded]";
  }
  return msg;
}

ApplyNotice ReplacePlanCoordinator::formatApplyNotice(
    const ReplaceApplyResult &result) {
  if (result.status == ReplaceApplyStatus::StalePlan) {
    return {
        ApplyNoticeLevel::Warning,
        "Map changed while confirmation was open. Please run Execute again.",
    };
  }
  if (result.status == ReplaceApplyStatus::InvalidContext) {
    return {
        ApplyNoticeLevel::Error,
        result.error.empty() ? "Failed to apply replacement plan."
                             : result.error,
    };
  }
  if (result.status == ReplaceApplyStatus::EmptyPlan ||
      result.replaced_count + result.added_count + result.removed_count == 0u) {
    return {
        ApplyNoticeLevel::Info,
        "0 items changed (probability rolls missed).",
    };
  }
  return {
      ApplyNoticeLevel::Success,
      formatApplySuccessStatus(result),
  };
}

std::string ReplacePlanCoordinator::formatAutoMatchFeedback(
    std::string_view brush_name, const AutoMatchReport &report) {
  if (report.unmatched_rules_considered == 0u) {
    return "No unmatched rules were available to auto-match.";
  }
  std::string msg = std::format("Matched {} of {} unmatched rule(s) using '{}'.",
                                report.matched_rules,
                                report.unmatched_rules_considered, brush_name);
  if (report.skipped_incompatible > 0u) {
    msg += std::format("\nSkipped {} incompatible rule(s).",
                       report.skipped_incompatible);
  }
  constexpr size_t kMaxShown = 6u;
  const size_t shown = std::min(report.diagnostics.size(), kMaxShown);
  for (size_t i = 0u; i < shown; ++i) {
    msg += std::format("\n- {}", report.diagnostics[i].message);
  }
  if (report.diagnostics.size() > kMaxShown) {
    msg += std::format("\n... and {} more warning(s).",
                       report.diagnostics.size() - kMaxShown);
  }
  return msg;
}

} // namespace MapEditor::Services::Replace
