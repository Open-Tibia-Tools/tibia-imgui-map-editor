#include "Controllers/ReplaceController.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/Jobs/ITimeSlicedTask.h"
#include "Services/Replace/BrushAutoMatcher.h"
#include "Services/Replace/ReplaceApplyService.h"
#include "Services/Replace/ReplaceRuleIdResolver.h"
#include "Services/Selection/SelectionService.h"
#include "Services/StoragePaths.h"

#include <format>
#include <utility>

#include <spdlog/spdlog.h>

namespace MapEditor::Controllers {

using namespace Domain::Replace;
using namespace Services::Replace;

namespace {

[[nodiscard]] PlanTargetBinding
toPlanTargetBinding(const ReplaceSessionBinding &b) noexcept {
  return {
      .map = b.map,
      .item_store = b.item_store,
      .history = b.history,
      .selection = b.selection,
      .brush_registry = b.brush_registry,
      .catalog_epoch = b.catalog_epoch,
      .map_mutation_epoch = b.map_mutation_epoch,
  };
}

[[nodiscard]] Core::UserFeedback::Severity
toFeedbackSeverity(ApplyNoticeLevel level) noexcept {
  using Core::UserFeedback::Severity;
  if (level == ApplyNoticeLevel::Success) return Severity::Success;
  if (level == ApplyNoticeLevel::Warning) return Severity::Warning;
  if (level == ApplyNoticeLevel::Error) return Severity::Error;
  return Severity::Info;
}

void postStatusOrLog(Core::UserFeedback::IFeedbackSink *sink,
                     Core::UserFeedback::Severity severity,
                     std::string message) {
  Core::UserFeedback::postStatusOrLog(
      sink, severity, "Replace", std::move(message), true,
      Core::UserFeedback::StatusNotice::kDefaultTtl,
      severity == Core::UserFeedback::Severity::Warning ||
          severity == Core::UserFeedback::Severity::Error);
}

void postAlertOrLog(Core::UserFeedback::IFeedbackSink *sink, std::string title,
                    std::string summary) {
  Core::UserFeedback::postAlertOrLog(
      sink, Core::UserFeedback::Severity::Error, "Replace", std::move(title),
      std::move(summary));
}

void setBannerAndStatus(ReplaceSessionState &s,
                        Core::UserFeedback::IFeedbackSink *sink,
                        Core::UserFeedback::Severity sev, std::string msg) {
  s.setBanner(sev, msg);
  postStatusOrLog(sink, sev, std::move(msg));
}

} // namespace

ReplaceController::ReplaceController(
    SessionResolver session_resolver,
    std::optional<std::filesystem::path> rules_toml_path,
    std::optional<std::filesystem::path> visual_cache_dir,
    bool enable_visual_disk_cache,
    Services::StoragePaths storage_paths)
    : session_resolver_(std::move(session_resolver)),
      rules_store_(rules_toml_path
                       ? std::move(*rules_toml_path)
                       : storage_paths.getReplaceRulesTomlPath()),
      visual_cache_dir_(
          visual_cache_dir
              ? std::move(*visual_cache_dir)
              : storage_paths.getVisualSimilarityCacheDir()),
      enable_visual_disk_cache_(enable_visual_disk_cache) {
  if (const auto res = rules_store_.load(); !res.ok) {
    initial_rules_load_error_ =
        "Failed to load saved replace rules: " + res.error;
    spdlog::warn("[ReplaceController] {}", initial_rules_load_error_);
  }
}

ReplaceController::~ReplaceController() {
  async_owner_.cancelPending();
  plan_coordinator_.cancelActivePlan();
  visual_similarity_.stopBackgroundIndexing();
}

ReplaceController::SessionState &
ReplaceController::getOrCreateSession(SessionID session_id) {
  auto [it, inserted] = sessions_.try_emplace(session_id);
  if (inserted) {
    it->second.oklab_tuning = default_oklab_tuning_;
    it->second.auto_match_options.strict_door_matching =
        default_strict_door_matching_;
  }
  return it->second;
}

VisualSimilarityContext ReplaceController::buildVisualContext(
    const ReplaceSessionBinding &b) const {
  return {
      .item_store = b.item_store,
      .sprite_source = b.sprite_source,
      .brush_registry = b.brush_registry,
      .catalog_epoch = b.catalog_epoch,
      .brush_epoch = b.brush_epoch,
      .cache_dir = visual_cache_dir_,
      .enable_disk_cache = enable_visual_disk_cache_,
  };
}

// === Entry Points & Window State ===

void ReplaceController::open(SessionID session_id, bool selection_only) {
  active_session_id_ = session_id;
  SessionState &s = getOrCreateSession(session_id);
  s.window_open = true;
  ++focus_request_epoch_;

  const ReplaceSessionBinding b = resolveBinding(session_id);
  const bool has_selection = b.selection && !b.selection->isEmpty();
  s.initializeScopeForOpen(selection_only, has_selection);

  if (b.isValid()) {
    s.syncScopeCachesIfStale(b.map, b.selection, b.brush_registry,
                             b.build_viewport_region,
                             /*load_viewport_if_unloaded=*/true);
    plan_coordinator_.syncStaticDiagnostics(s, toPlanTargetBinding(b),
                                            /*force=*/true);
  }
  s.dry_run_dirty = true;
  s.dry_run_dirty_since = std::chrono::steady_clock::now();
  s.preview_cache_key.valid = false;
  if (!initial_rules_load_error_.empty()) {
    setBannerAndStatus(s, feedback_sink_, Core::UserFeedback::Severity::Warning,
                       std::move(initial_rules_load_error_));
    initial_rules_load_error_.clear();
  }
}

void ReplaceController::openForSelectedItems(SessionID session_id) {
  active_session_id_ = session_id;
  SessionState &s = getOrCreateSession(session_id);
  const ReplaceSessionBinding b = resolveBinding(session_id);

  s.populateRulesFromSelection(b.map, b.selection, b.brush_registry);
  s.window_open = true;
  ++focus_request_epoch_;

  markRulesChangedInternal(session_id, s, b, /*mark_dirty=*/false);
  if (!s.selection_items.empty()) {
    selectSuggestionSourceItem(session_id, s.selection_items.front());
  } else {
    s.selected_suggestion_item_id = 0u;
    s.suggestions.clear();
  }
}

void ReplaceController::close(SessionID session_id) {
  const auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    return;
  }
  it->second.window_open = false;
  it->second.preview_hold_before = false;
  it->second.preview_snapshot = {};
  it->second.preview_cache_key.valid = false;
  plan_coordinator_.cancelForSession(session_id);
}

// === Frame Processing ===

void ReplaceController::processFrame() {
  processFrame(plan_coordinator_.isActivePlanFirstFrame()
                   ? std::chrono::microseconds(kFirstFrameBudget)
                   : std::chrono::microseconds(kContinuationBudget));
}

void ReplaceController::processFrame(std::chrono::microseconds plan_budget) {
  if (visual_similarity_.pollBackgroundIndexing()) {
    for (auto &[_, state] : sessions_) {
      state.suggestions.populated = false;
    }
  }
  if (plan_coordinator_.isPlanRunning()) {
    stepActivePlan(plan_budget);
  }
  if (!active_session_id_) {
    return;
  }

  const auto it = sessions_.find(*active_session_id_);
  if (it == sessions_.end()) {
    return;
  }
  if (!it->second.window_open) {
    if (it->second.preview_snapshot.enabled) {
      it->second.preview_snapshot = {};
      it->second.preview_cache_key.valid = false;
    }
    return;
  }
  processActiveSessionFrame(*active_session_id_, it->second, plan_budget);
}

void ReplaceController::stepActivePlan(std::chrono::microseconds budget) {
  if (!session_resolver_) {
    cancelActivePlan();
    return;
  }
  auto outcome = plan_coordinator_.stepActivePlan(
      budget,
      [this](uint64_t sid) -> PlanTargetBinding {
        return sessions_.contains(sid) ? toPlanTargetBinding(resolveBinding(sid))
                                       : PlanTargetBinding{};
      },
      [this](uint64_t sid) -> bool {
        const SessionState *state = findSessionState(sid);
        return state != nullptr && state->post_borderize;
      });

  if (outcome.kind == PlanStepOutcome::Kind::NoMatches) {
    const std::string msg =
        "No items matching the rules were found in the selected scope.";
    if (auto it = sessions_.find(outcome.session_id); it != sessions_.end()) {
      setBannerAndStatus(it->second, feedback_sink_,
                         Core::UserFeedback::Severity::Info, msg);
    } else {
      postStatusOrLog(feedback_sink_, Core::UserFeedback::Severity::Info, msg);
    }
  } else if (outcome.kind == PlanStepOutcome::Kind::ReadyForConfirm &&
             on_confirm_execute_requested_) {
    on_confirm_execute_requested_(outcome.session_id,
                                  std::move(outcome.confirm_title),
                                  std::move(outcome.confirm_message));
  }
}

void ReplaceController::processActiveSessionFrame(
    SessionID session_id, SessionState &s,
    std::chrono::microseconds telemetry_budget) {
  const ReplaceSessionBinding b = resolveBinding(session_id);
  if (!b.isValid()) {
    return;
  }
  s.syncScopeCachesIfStale(b.map, b.selection, b.brush_registry,
                           b.build_viewport_region,
                           /*load_viewport_if_unloaded=*/false);

  if (b.sprite_source) {
    (void)s.syncBackgroundSuggestions(visual_similarity_,
                                      buildVisualContext(b));
  }

  const PlanTargetBinding target = toPlanTargetBinding(b);
  if (s.rule_model.getRevision() != s.observed_rules_revision) {
    markRulesChangedInternal(session_id, s, b, /*mark_dirty=*/true);
  } else {
    plan_coordinator_.syncStaticDiagnostics(s, target, /*force=*/false);
  }

  if (plan_coordinator_.isTelemetryRunningFor(session_id)) {
    (void)plan_coordinator_.stepDryRunTelemetry(session_id, s, target,
                                                telemetry_budget);
  }

  ViewportRegion vp;
  if (((s.scope == ReplaceScope::Viewport) || s.live_preview_enabled) &&
      b.build_viewport_region) {
    vp = b.build_viewport_region();
  }
  plan_coordinator_.updateLiveArtifacts(s, target, vp, kDefaultDryRunDebounce);
}

// === Plan / Execute / Cancel ===

bool ReplaceController::requestExecute(SessionID session_id) {
  const ReplaceSessionBinding b = resolveBinding(session_id);
  if (!b.isValid()) {
    return false;
  }
  SessionState &s = getOrCreateSession(session_id);

  if (s.rule_model.getRuleCount() == 0u) {
    setBannerAndStatus(s, feedback_sink_, Core::UserFeedback::Severity::Info,
                       "No replacement rules defined.");
    return false;
  }
  if (!s.hasCompleteRule()) {
    setBannerAndStatus(s, feedback_sink_, Core::UserFeedback::Severity::Warning,
                       "All replacement rules are incomplete.");
    return false;
  }
  if (s.scope == ReplaceScope::Selection &&
      (!b.selection || b.selection->isEmpty())) {
    setBannerAndStatus(s, feedback_sink_, Core::UserFeedback::Severity::Info,
                       "No items are selected on the map.");
    return false;
  }

  s.clearBanner();
  plan_coordinator_.startPlanForSession(session_id, s, toPlanTargetBinding(b),
                                        b.build_viewport_region);
  return true;
}

void ReplaceController::cancelActivePlan() {
  plan_coordinator_.cancelActivePlan();
}

void ReplaceController::finalizeApplyResult(SessionID session_id,
                                            const ReplaceApplyResult &res,
                                            bool cancelled,
                                            bool alert_already_posted) {
  auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    return;
  }
  SessionState &s = it->second;
  if (cancelled) {
    s.invalidateCaches({.dirty_items = true});
    setBannerAndStatus(s, feedback_sink_, Core::UserFeedback::Severity::Info,
                       "Replace cancelled; all changes were rolled back.");
    return;
  }
  if (res.status == ReplaceApplyStatus::Ok) {
    const ReplaceSessionBinding b = resolveBinding(session_id);
    if (b.notify_tiles_mutated && !res.mutated_positions.empty()) {
      b.notify_tiles_mutated(res.mutated_positions);
    }
    s.invalidateCaches({.dirty_items = true});
  }
  const ApplyNotice notice = ReplacePlanCoordinator::formatApplyNotice(res);
  const auto severity = toFeedbackSeverity(notice.level);
  s.setBanner(severity, notice.message);
  if (notice.level == ApplyNoticeLevel::Error) {
    if (!alert_already_posted) {
      postAlertOrLog(feedback_sink_, "Replace Failed", notice.message);
    }
  } else {
    postStatusOrLog(feedback_sink_, severity, notice.message);
  }
}

ReplaceApplyResult ReplaceController::confirmPendingExecute() {
  const auto pending_sid = plan_coordinator_.getPendingSessionId();
  if (!pending_sid) {
    return {.status = ReplaceApplyStatus::EmptyPlan};
  }

  const ReplaceSessionBinding b = resolveBinding(*pending_sid);
  if (!b.isValid()) {
    plan_coordinator_.dismissPendingExecute();
    postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Warning,
        "Cannot apply replacement: active map session is no longer available.");
    return {.status = ReplaceApplyStatus::InvalidContext,
            .error = "Invalid session binding."};
  }

  SessionState &s = getOrCreateSession(*pending_sid);
  if (operation_runner_ &&
      plan_coordinator_.getPendingPlanTileCount() >
          ReplaceApplyService::kTimeSlicedTileThreshold) {
    if (operation_runner_->isRunning()) {
      const std::string msg =
          "Cannot replace items while another operation is in progress.";
      setBannerAndStatus(s, feedback_sink_,
                         Core::UserFeedback::Severity::Warning, msg);
      return {.status = ReplaceApplyStatus::InvalidContext, .error = msg};
    }
    const SessionID sid = *pending_sid;
    auto shared_res = std::make_shared<ReplaceApplyResult>();
    auto task = plan_coordinator_.createPendingApplyTask(
        sid, toPlanTargetBinding(b), s.post_borderize, shared_res,
        [this, sid](std::span<const Domain::Position> restored) {
          if (const auto live = resolveBinding(sid);
              live.notify_tiles_visual_rollback && !restored.empty()) {
            live.notify_tiles_visual_rollback(restored);
          }
        });
    if (!task) {
      return {.status = ReplaceApplyStatus::EmptyPlan};
    }
    const bool started = operation_runner_->startTimeSlicedTask({
        .task = std::move(task),
        .title = "Replacing Items",
        .initial_stage = "Replacing items...",
        .cancellable = (b.history != nullptr),
        .lock_session_id = sid,
        .owner_token = async_owner_.token(),
        .feedback_sink = feedback_sink_,
        .feedback_source = "Replace",
        .on_complete =
            [this, sid, shared_res](Core::UserFeedback::JobState final_state,
                                    const std::string &,
                                    const std::vector<std::string> &) {
              finalizeApplyResult(
                  sid, *shared_res,
                  final_state == Core::UserFeedback::JobState::Cancelled,
                  /*alert_already_posted=*/feedback_sink_ != nullptr);
            },
    });
    if (!started) {
      const std::string msg =
          "Cannot replace items while another operation is in progress.";
      setBannerAndStatus(s, feedback_sink_,
                         Core::UserFeedback::Severity::Warning, msg);
      return {.status = ReplaceApplyStatus::InvalidContext, .error = msg};
    }
    return {.status = ReplaceApplyStatus::Ok};
  }

  const ReplaceApplyResult res = plan_coordinator_.applyPendingPlan(
      toPlanTargetBinding(b), s.post_borderize);
  finalizeApplyResult(*pending_sid, res, /*cancelled=*/false,
                      /*alert_already_posted=*/false);
  return res;
}

// === Rule Mutations & Brush Matching ===

bool ReplaceController::applyBrushWeights(SessionID session_id, size_t row) {
  SessionState &s = getOrCreateSession(session_id);
  const RuleGroup *rule = s.rule_model.getRule(row);
  if (!rule || rule->targets.empty()) {
    return false;
  }
  const ReplaceSessionBinding b = resolveBinding(session_id);
  const auto weights =
      s.extractBrushWeightsForRow(row, b.item_store, b.brush_registry);
  if (!weights) {
    setBannerAndStatus(s, feedback_sink_, Core::UserFeedback::Severity::Info,
                       "Targets do not share a single weighted brush bucket.");
    return false;
  }
  return setTargetProbabilities(session_id, row, *weights);
}

// === Session Controls ===

void ReplaceController::setScope(SessionID session_id, ReplaceScope scope) {
  SessionState &s = getOrCreateSession(session_id);
  s.scope_initialized = true;
  if (s.scope == scope) {
    return;
  }
  s.scope = scope;
  plan_coordinator_.cancelForSession(session_id);
  s.invalidateCaches({});
  for (RuleRowTelemetry &row : s.row_telemetry) {
    row.hits_known = false;
  }
}

void ReplaceController::refreshViewportItems(SessionID session_id) {
  const ReplaceSessionBinding b = resolveBinding(session_id);
  getOrCreateSession(session_id)
      .collectViewport(b.map, b.build_viewport_region, b.brush_registry);
}

void ReplaceController::selectSuggestionSourceItem(SessionID session_id,
                                                   uint16_t item_id) {
  SessionState &s = getOrCreateSession(session_id);
  s.selected_suggestion_item_id = item_id;
  s.refreshSuggestions(visual_similarity_,
                       buildVisualContext(resolveBinding(session_id)));
}

void ReplaceController::setOklabTuningParams(SessionID session_id,
                                             const OklabTuningParams &params) {
  SessionState &s = getOrCreateSession(session_id);
  if (s.oklab_tuning == params) {
    return;
  }
  s.oklab_tuning = params;
  if (s.selected_suggestion_item_id != 0u) {
    s.refreshSuggestions(visual_similarity_,
                         buildVisualContext(resolveBinding(session_id)));
  }
}

void ReplaceController::triggerManualDryRunCount(
    SessionID session_id, std::chrono::microseconds initial_budget) {
  SessionState &s = getOrCreateSession(session_id);
  const ReplaceSessionBinding b = resolveBinding(session_id);
  if (!b.isValid()) {
    return;
  }
  ViewportRegion vp;
  if (s.scope == ReplaceScope::Viewport && b.build_viewport_region) {
    vp = b.build_viewport_region();
  }
  if (s.scope == ReplaceScope::AllMap) {
    plan_coordinator_.startDryRunTelemetry(
        session_id, s, toPlanTargetBinding(b), vp, initial_budget);
    return;
  }
  plan_coordinator_.refreshDryRunTelemetry(s, toPlanTargetBinding(b), vp);
}

AutoMatchReport ReplaceController::runAutoMatch(
    SessionID session_id, const Brushes::IBrush &target_brush,
    std::optional<AutoMatchOptions> options_override) {
  SessionState &s = getOrCreateSession(session_id);
  const ReplaceSessionBinding b = resolveBinding(session_id);
  AutoMatchReport rep = BrushAutoMatcher::autoMatchUnmatchedRules(
      s.rule_model, target_brush,
      {.item_store = b.item_store, .brush_registry = b.brush_registry},
      options_override.value_or(s.auto_match_options));
  if (rep.matched_rules > 0u) {
    markRulesChangedInternal(session_id, s, b, true);
  }
  if (on_auto_match_feedback_) {
    on_auto_match_feedback_(
        "Auto Match Rules",
        ReplacePlanCoordinator::formatAutoMatchFeedback(target_brush.getName(),
                                                        rep),
        rep.hasWarnings() || rep.matched_rules == 0u);
  }
  return rep;
}

AutoMatchReport ReplaceController::runAutoMatch(
    SessionID session_id, Core::BrushId target_brush_id,
    std::optional<AutoMatchOptions> options_override) {
  if (target_brush_id == Core::InvalidBrushId) {
    return {};
  }
  const ReplaceSessionBinding b = resolveBinding(session_id);
  if (!b.brush_registry) {
    return {};
  }
  const Brushes::IBrush *brush = b.brush_registry->getBrushById(target_brush_id);
  if (!brush) {
    setBannerAndStatus(getOrCreateSession(session_id), feedback_sink_,
                       Core::UserFeedback::Severity::Warning,
                       "Selected brush is no longer available.");
    return {};
  }
  return runAutoMatch(session_id, *brush, options_override);
}

// === Persisted Rule Set CRUD ===

bool ReplaceController::saveActiveRuleSet(SessionID session_id) {
  const SessionState &s = getOrCreateSession(session_id);
  return !s.active_rule_set_name.empty() &&
         saveRuleSetAs(session_id, s.active_rule_set_name).ok;
}

IO::AtomicWriteResult ReplaceController::saveRuleSetAs(SessionID session_id,
                                                       std::string_view name) {
  SessionState &s = getOrCreateSession(session_id);
  const ReplaceSessionBinding b = resolveBinding(session_id);
  const auto res = rules_store_.saveRuleSet(
      name, ReplaceRuleIdResolver::encodeForPersistence(
                s.rule_model.getRules(), b.item_store, b.has_otb));
  if (!res.ok) {
    const std::string err =
        res.error.empty() ? "Failed to save rule set." : res.error;
    s.setBanner(Core::UserFeedback::Severity::Error, err);
    postAlertOrLog(feedback_sink_, "Failed to Save Rule Set", err);
    return res;
  }
  s.markSavedRuleSet(name);
  s.clearBanner();
  postStatusOrLog(feedback_sink_, Core::UserFeedback::Severity::Success,
                  std::format("Saved replace rule set '{}'.", name));
  return res;
}

bool ReplaceController::loadRuleSet(SessionID session_id,
                                    std::string_view name) {
  const PersistedRuleSet *rs = rules_store_.findRuleSet(name);
  if (!rs) {
    setBannerAndStatus(
        getOrCreateSession(session_id), feedback_sink_,
        Core::UserFeedback::Severity::Warning,
        std::format("Saved rule set '{}' was not found.", name));
    return false;
  }
  SessionState &s = getOrCreateSession(session_id);
  const ReplaceSessionBinding b = resolveBinding(session_id);
  auto resolved = ReplaceRuleIdResolver::resolveForActiveClient(
      rs->rules, b.item_store, b.has_otb);
  s.applyLoadedRuleSet(rs->name, std::move(resolved.rules));
  markRulesChangedInternal(session_id, s, b, false);
  if (resolved.unresolved_items > 0u) {
    setBannerAndStatus(
        s, feedback_sink_, Core::UserFeedback::Severity::Warning,
        std::format(
            "Loaded '{}' (skipped {} item(s) not found in current client).",
            rs->name, resolved.unresolved_items));
  } else {
    s.clearBanner();
  }
  return true;
}

IO::AtomicWriteResult
ReplaceController::renameRuleSet(std::string_view old_name,
                                 std::string_view new_name) {
  const auto res = rules_store_.renameRuleSet(old_name, new_name);
  if (!res.ok) {
    const std::string err =
        res.error.empty() ? "Failed to rename rule set." : res.error;
    if (active_session_id_) {
      getOrCreateSession(*active_session_id_)
          .setBanner(Core::UserFeedback::Severity::Error, err);
    }
    postAlertOrLog(feedback_sink_, "Failed to Rename Rule Set", err);
    return res;
  }
  for (auto &[_, s] : sessions_) {
    s.onRuleSetRenamed(old_name, new_name);
  }
  postStatusOrLog(feedback_sink_, Core::UserFeedback::Severity::Success,
                  std::format("Renamed rule set '{}' to '{}'.", old_name,
                              new_name));
  return res;
}

IO::AtomicWriteResult
ReplaceController::deleteRuleSet(std::string_view name) {
  const auto res = rules_store_.deleteRuleSet(name);
  if (!res.ok) {
    const std::string err =
        res.error.empty() ? "Failed to delete rule set." : res.error;
    if (active_session_id_) {
      getOrCreateSession(*active_session_id_)
          .setBanner(Core::UserFeedback::Severity::Error, err);
    }
    postAlertOrLog(feedback_sink_, "Failed to Delete Rule Set", err);
    return res;
  }
  for (auto &[_, s] : sessions_) {
    s.onRuleSetDeleted(name);
  }
  postStatusOrLog(feedback_sink_, Core::UserFeedback::Severity::Success,
                  std::format("Deleted replace rule set '{}'.", name));
  return res;
}

void ReplaceController::resetRulesToEmpty(SessionID session_id) {
  auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    return;
  }
  SessionState &s = it->second;
  const ReplaceSessionBinding b = resolveBinding(session_id);
  s.applyLoadedRuleSet({}, {});
  s.clearBanner();
  markRulesChangedInternal(session_id, s, b, /*mark_dirty=*/false);
}

// === Lifecycle Hooks ===

void ReplaceController::onTabChanged(SessionID session_id) {
  active_session_id_ = session_id;
  plan_coordinator_.cancelIfDifferentSession(session_id);
  if (const auto it = sessions_.find(session_id);
      it != sessions_.end() && it->second.window_open) {
    const ReplaceSessionBinding b = resolveBinding(session_id);
    if (b.isValid()) {
      it->second.syncScopeCachesIfStale(b.map, b.selection, b.brush_registry,
                                        b.build_viewport_region,
                                        /*load_viewport_if_unloaded=*/false);
      plan_coordinator_.syncStaticDiagnostics(it->second, toPlanTargetBinding(b),
                                              false);
    }
    it->second.preview_cache_key.valid = false;
  }
}

void ReplaceController::onSessionDestroyed(SessionID session_id) {
  plan_coordinator_.cancelForSession(session_id);
  sessions_.erase(session_id);
  if (active_session_id_ && *active_session_id_ == session_id) {
    active_session_id_.reset();
  }
}

void ReplaceController::onAllSessionsClosed() {
  plan_coordinator_.cancelActivePlan();
  sessions_.clear();
  active_session_id_.reset();
}

void ReplaceController::onClientUnloaded() {
  plan_coordinator_.cancelActivePlan();
  visual_similarity_.onClientUnloaded();
  for (auto &[_, s] : sessions_) {
    s.resetForClientChange();
  }
}

void ReplaceController::onClientLoaded() {
  visual_similarity_.reset();
  for (auto &[_, s] : sessions_) {
    s.resetForClientChange();
  }
}

void ReplaceController::onSelectionChanged(SessionID session_id) {
  if (const auto it = sessions_.find(session_id); it != sessions_.end()) {
    it->second.onSelectionChanged();
    if (it->second.scope == ReplaceScope::Selection) {
      plan_coordinator_.cancelForSession(session_id);
    }
  }
}

// === Private Helpers ===

void ReplaceController::markRulesChangedInternal(SessionID session_id,
                                                 SessionState &s,
                                                 const ReplaceSessionBinding &b,
                                                 bool mark_dirty) {
  s.observed_rules_revision = s.rule_model.getRevision();
  if (mark_dirty) {
    s.rules_dirty = true;
    s.rules_just_saved = false;
  }
  plan_coordinator_.cancelForSession(session_id);
  plan_coordinator_.syncStaticDiagnostics(s, toPlanTargetBinding(b),
                                          /*force=*/true);
  s.invalidateCaches({});
}

} // namespace MapEditor::Controllers
