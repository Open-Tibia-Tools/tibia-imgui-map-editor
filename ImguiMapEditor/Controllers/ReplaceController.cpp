#include "Controllers/ReplaceController.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Services/Replace/BrushAutoMatcher.h"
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

} // namespace

ReplaceController::ReplaceController(
    SessionResolver session_resolver, Core::INotificationSink *notification_sink,
    std::optional<std::filesystem::path> rules_toml_path,
    std::optional<std::filesystem::path> visual_cache_dir,
    bool enable_visual_disk_cache)
    : session_resolver_(std::move(session_resolver)),
      notification_sink_(notification_sink),
      rules_store_(rules_toml_path
                       ? std::move(*rules_toml_path)
                       : Services::StoragePaths::getReplaceRulesTomlPath()),
      visual_cache_dir_(
          visual_cache_dir
              ? std::move(*visual_cache_dir)
              : Services::StoragePaths::getVisualSimilarityCacheDir()),
      enable_visual_disk_cache_(enable_visual_disk_cache) {
  if (const auto res = rules_store_.load(); !res.ok) {
    spdlog::warn("[ReplaceController] Failed to load replace rules: {}",
                 res.error);
  }
}

ReplaceController::~ReplaceController() {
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
  processActiveSessionFrame(*active_session_id_, it->second);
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
    Core::notifyInfo(
        notification_sink_,
        "No items matching the rules were found in the selected scope.");
  } else if (outcome.kind == PlanStepOutcome::Kind::ReadyForConfirm &&
             on_confirm_execute_requested_) {
    on_confirm_execute_requested_(outcome.session_id,
                                  std::move(outcome.confirm_title),
                                  std::move(outcome.confirm_message));
  }
}

void ReplaceController::processActiveSessionFrame(SessionID session_id,
                                                  SessionState &s) {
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

  ViewportRegion vp;
  if (((s.scope == ReplaceScope::Viewport) || s.live_preview_enabled) &&
      b.build_viewport_region) {
    vp = b.build_viewport_region();
  }
  plan_coordinator_.updateLiveArtifacts(s, target, vp, dry_run_debounce_);
}

// === Plan / Execute / Cancel ===

bool ReplaceController::requestExecute(SessionID session_id) {
  const ReplaceSessionBinding b = resolveBinding(session_id);
  if (!b.isValid()) {
    return false;
  }
  SessionState &s = getOrCreateSession(session_id);

  if (s.rule_model.getRuleCount() == 0u) {
    Core::notifyInfo(notification_sink_, "No replacement rules defined.");
    return false;
  }
  if (!s.hasCompleteRule()) {
    Core::notifyWarning(notification_sink_,
                        "All replacement rules are incomplete.");
    return false;
  }
  if (s.scope == ReplaceScope::Selection &&
      (!b.selection || b.selection->isEmpty())) {
    Core::notifyInfo(notification_sink_, "No items are selected on the map.");
    return false;
  }

  plan_coordinator_.startPlanForSession(session_id, s, toPlanTargetBinding(b),
                                        b.build_viewport_region);
  return true;
}

void ReplaceController::cancelActivePlan() {
  plan_coordinator_.cancelActivePlan();
}

ReplaceApplyResult ReplaceController::confirmPendingExecute() {
  const auto pending_sid = plan_coordinator_.getPendingSessionId();
  if (!pending_sid) {
    return {.status = ReplaceApplyStatus::EmptyPlan};
  }

  const ReplaceSessionBinding b = resolveBinding(*pending_sid);
  if (!b.isValid()) {
    plan_coordinator_.dismissPendingExecute();
    Core::notifyWarning(
        notification_sink_,
        "Cannot apply replacement: active map session is no longer available.");
    return {.status = ReplaceApplyStatus::InvalidContext,
            .error = "Invalid session binding."};
  }

  SessionState &s = getOrCreateSession(*pending_sid);
  const ReplaceApplyResult res = plan_coordinator_.applyPendingPlan(
      toPlanTargetBinding(b), s.post_borderize);

  if (res.status == ReplaceApplyStatus::Ok) {
    if (b.notify_tiles_mutated && !res.mutated_positions.empty()) {
      b.notify_tiles_mutated(res.mutated_positions);
    }
    s.invalidateCaches(false, false, true);
  }

  const ApplyNotice notice = ReplacePlanCoordinator::formatApplyNotice(res);
  if (notification_sink_) {
    switch (notice.level) {
    case Core::NotificationLevel::Info:
      notification_sink_->notifyInfo(notice.message);
      break;
    case Core::NotificationLevel::Success:
      notification_sink_->notifySuccess(notice.message);
      break;
    case Core::NotificationLevel::Warning:
      notification_sink_->notifyWarning(notice.message);
      break;
    case Core::NotificationLevel::Error:
      notification_sink_->notifyError(notice.message);
      break;
    }
  }
  return res;
}

// === Rule Mutations & Brush Matching ===

bool ReplaceController::applyBrushWeights(SessionID session_id, size_t row) {
  const SessionState &s = getOrCreateSession(session_id);
  const RuleGroup *rule = s.rule_model.getRule(row);
  if (!rule || rule->targets.empty()) {
    return false;
  }
  const ReplaceSessionBinding b = resolveBinding(session_id);
  const auto weights =
      s.extractBrushWeightsForRow(row, b.item_store, b.brush_registry);
  if (!weights) {
    Core::notifyInfo(notification_sink_,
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
  s.invalidateCaches(false, false, false);
  for (RuleRowTelemetry &row : s.row_telemetry) {
    row.hits_known = false;
  }
}

void ReplaceController::refreshViewportItems(SessionID session_id) {
  const ReplaceSessionBinding b = resolveBinding(session_id);
  getOrCreateSession(session_id)
      .collectViewport(b.map, b.build_viewport_region, b.brush_registry);
}

void ReplaceController::refreshSelectionItems(SessionID session_id) {
  const ReplaceSessionBinding b = resolveBinding(session_id);
  getOrCreateSession(session_id)
      .collectSelection(b.map, b.selection, b.brush_registry);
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

void ReplaceController::triggerManualDryRunCount(SessionID session_id) {
  SessionState &s = getOrCreateSession(session_id);
  const ReplaceSessionBinding b = resolveBinding(session_id);
  if (!b.isValid()) {
    return;
  }
  ViewportRegion vp;
  if (s.scope == ReplaceScope::Viewport && b.build_viewport_region) {
    vp = b.build_viewport_region();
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
    Core::notifyWarning(notification_sink_,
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
    Core::notifyError(notification_sink_, res.error);
    return res;
  }
  s.markSavedRuleSet(name);
  return res;
}

bool ReplaceController::loadRuleSet(SessionID session_id,
                                    std::string_view name) {
  const PersistedRuleSet *rs = rules_store_.findRuleSet(name);
  if (!rs) {
    return false;
  }
  SessionState &s = getOrCreateSession(session_id);
  const ReplaceSessionBinding b = resolveBinding(session_id);
  auto resolved = ReplaceRuleIdResolver::resolveForActiveClient(
      rs->rules, b.item_store, b.has_otb);
  s.applyLoadedRuleSet(rs->name, std::move(resolved.rules));
  markRulesChangedInternal(session_id, s, b, false);
  if (resolved.unresolved_items > 0u) {
    Core::notifyWarning(
        notification_sink_,
        std::format(
            "Loaded '{}' (skipped {} item(s) not found in current client).",
            rs->name, resolved.unresolved_items));
  }
  return true;
}

IO::AtomicWriteResult
ReplaceController::renameRuleSet(std::string_view old_name,
                                 std::string_view new_name) {
  const auto res = rules_store_.renameRuleSet(old_name, new_name);
  if (!res.ok) {
    Core::notifyError(notification_sink_, res.error);
    return res;
  }
  for (auto &[_, s] : sessions_) {
    s.onRuleSetRenamed(old_name, new_name);
  }
  return res;
}

IO::AtomicWriteResult
ReplaceController::deleteRuleSet(std::string_view name) {
  const auto res = rules_store_.deleteRuleSet(name);
  if (!res.ok) {
    Core::notifyError(notification_sink_, res.error);
    return res;
  }
  for (auto &[_, s] : sessions_) {
    s.onRuleSetDeleted(name);
  }
  return res;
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

bool ReplaceController::isVisualIndexReady(SessionID session_id) const {
  const ReplaceSessionBinding b = resolveBinding(session_id);
  return b.isValid() && visual_similarity_.isIndexed(buildVisualContext(b));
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
  s.invalidateCaches(false, false, false);
}

} // namespace MapEditor::Controllers
