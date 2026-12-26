#include "Controllers/ReplaceController.h"

#include "Brushes/Core/IBrush.h"
#include "Core/FlatHashMap.h"
#include "Domain/ChunkedMap.h"
#include "Services/Replace/BrushAutoMatcher.h"
#include "Services/Replace/MapItemCollector.h"
#include "Services/Replace/ReplaceApplyService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/StoragePaths.h"

#include <algorithm>
#include <format>
#include <random>
#include <utility>

#include <spdlog/spdlog.h>

namespace MapEditor::Controllers {

using namespace Domain::Replace;
using namespace Services::Replace;

namespace {

void invalidateSessionCaches(ReplaceController::SessionState &s,
                             bool clear_sug, bool reset_diag, bool dirty_items) {
  if (clear_sug) s.suggestions.clear();
  s.preview_snapshot = {};
  s.preview_cache_key.valid = false;
  s.telemetry_cache_key.valid = false;
  s.pending_telemetry_key.valid = false;
  s.dry_run_dirty = true;
  s.dry_run_dirty_since = std::chrono::steady_clock::now();
  if (reset_diag) { s.diag_item_store = nullptr; s.diag_catalog_epoch = 0ULL; }
  if (dirty_items) { s.viewport_items_loaded = false; s.selection_items_dirty = true; }
}

[[nodiscard]] ReplaceController::TelemetryCacheKey
makeTelemetryKey(const ReplaceController::SessionState &s,
                 const ReplaceSessionBinding &b, const ViewportRegion &vp) {
  return {.rules_revision = s.rule_model.getRevision(),
          .map_revision = static_cast<uint64_t>(b.map->getRevision()),
          .map_mutation_epoch = b.map_mutation_epoch, .scope = s.scope,
          .selection_epoch = s.selection_epoch,
          .viewport = (s.scope == ReplaceScope::Viewport) ? vp : ViewportRegion{},
          .valid = true};
}

[[nodiscard]] uint64_t generateNonZeroSeed(uint64_t avoid = 0ULL) {
  std::random_device rd;
  for (int i = 0; i < 8; ++i) {
    const uint64_t s = (static_cast<uint64_t>(rd()) << 32) | static_cast<uint64_t>(rd());
    if (s != 0ULL && s != avoid) return s;
  }
  const uint64_t fb = Core::splitMix64(avoid ^ 0x9E3779B97F4A7C15ULL);
  return fb != 0ULL ? fb : 1ULL;
}

[[nodiscard]] std::string formatConfirmMessage(const ReplacePlan &plan, bool post_borderize) {
  std::string msg = std::format("Up to {} item(s) can be replaced:", plan.total_potential_matches);
  for (const auto &row : plan.per_row_stats) {
    if (row.potential_hits > 0u) {
      msg += std::format("\n  Rule {}: {} hit(s)", row.row_index + 1u, row.potential_hits);
    }
  }
  if (post_borderize) msg += "\n\nPost-borderize will re-align affected borders & walls.";
  return msg;
}

[[nodiscard]] std::string formatApplySuccessToast(const ReplaceApplyResult &r) {
  std::string msg =
      (r.added_count == 0u && r.removed_count == 0u)
          ? std::format("Replaced {} item(s) on {} tile(s) (Ctrl+Z to undo)",
                        r.replaced_count, r.affected_tiles)
          : std::format("Replaced {}, added {}, removed {} item(s) on {} tile(s) (Ctrl+Z to undo)",
                        r.replaced_count, r.added_count, r.removed_count, r.affected_tiles);
  if (r.post_borderize_applied) msg += " [borders re-aligned]";
  else if (r.post_borderize_skipped_limit) msg += " [post-borderize skipped: tile limit exceeded]";
  return msg;
}

[[nodiscard]] std::string formatAutoMatchFeedback(std::string_view brush_name,
                                                  const AutoMatchReport &rep) {
  if (rep.unmatched_rules_considered == 0u) {
    return "No unmatched rules were available to auto-match.";
  }
  std::string msg = std::format("Matched {} of {} unmatched rule(s) using '{}'.",
                                rep.matched_rules, rep.unmatched_rules_considered, brush_name);
  if (rep.skipped_incompatible > 0u) {
    msg += std::format("\nSkipped {} incompatible rule(s).", rep.skipped_incompatible);
  }
  constexpr size_t kMaxShown = 6u;
  for (size_t i = 0; i < std::min(rep.diagnostics.size(), kMaxShown); ++i) {
    msg += std::format("\n- {}", rep.diagnostics[i].message);
  }
  if (rep.diagnostics.size() > kMaxShown) {
    msg += std::format("\n... and {} more warning(s).", rep.diagnostics.size() - kMaxShown);
  }
  return msg;
}

void collectSelectionInto(ReplaceController::SessionState &s, const ReplaceSessionBinding &b) {
  s.selection_items = (b.map && b.selection)
                          ? MapItemCollector::collectSelectionItemIds(*b.map, *b.selection)
                          : std::vector<uint16_t>{};
  s.selection_items_dirty = false;
}

void collectViewportInto(ReplaceController::SessionState &s, const ReplaceSessionBinding &b) {
  s.viewport_items = (b.map && b.build_viewport_region)
                         ? MapItemCollector::collectViewportItemIds(*b.map, b.build_viewport_region())
                         : std::vector<uint16_t>{};
  s.viewport_items_loaded = true;
}

} // namespace

ReplaceController::ReplaceController(
    SessionResolver session_resolver, Core::INotificationSink *notification_sink,
    std::optional<std::filesystem::path> rules_toml_path,
    std::optional<std::filesystem::path> visual_cache_dir,
    bool enable_visual_disk_cache)
    : session_resolver_(std::move(session_resolver)),
      notification_sink_(notification_sink),
      rules_store_(rules_toml_path ? std::move(*rules_toml_path)
                                   : Services::StoragePaths::getReplaceRulesTomlPath()),
      visual_cache_dir_(visual_cache_dir ? std::move(*visual_cache_dir)
                                         : Services::StoragePaths::getVisualSimilarityCacheDir()),
      enable_visual_disk_cache_(enable_visual_disk_cache) {
  if (const auto res = rules_store_.load(); !res.ok) {
    spdlog::warn("[ReplaceController] Failed to load replace rules: {}", res.error);
  }
}

ReplaceController::~ReplaceController() {
  plan_service_.cancel();
  visual_similarity_.stopBackgroundIndexing();
}

ReplaceController::SessionState &
ReplaceController::getOrCreateSession(SessionID session_id) {
  auto [it, inserted] = sessions_.try_emplace(session_id);
  if (inserted) {
    it->second.oklab_profile = default_oklab_profile_;
    it->second.oklab_filter_mode = default_oklab_filter_mode_;
    it->second.oklab_tuning = makeDefaultOklabTuningParams(default_oklab_profile_);
    it->second.auto_match_options.strict_door_matching = default_strict_door_matching_;
  }
  return it->second;
}

VisualSimilarityContext ReplaceController::buildVisualContext(
    const ReplaceSessionBinding &b) const {
  return {.item_store = b.item_store, .sprite_source = b.sprite_source,
          .brush_registry = b.brush_registry, .catalog_epoch = b.catalog_epoch,
          .brush_epoch = b.brush_epoch, .cache_dir = visual_cache_dir_,
          .enable_disk_cache = enable_visual_disk_cache_};
}

// === Entry Points & Window State ===

void ReplaceController::open(SessionID session_id, bool selection_only) {
  active_session_id_ = session_id;
  SessionState &s = getOrCreateSession(session_id);
  s.window_open = true;
  ++focus_request_epoch_;

  const ReplaceSessionBinding b = resolveBinding(session_id);
  if (selection_only) {
    s.scope = ReplaceScope::Selection;
    s.scope_initialized = true;
  } else if (!s.scope_initialized) {
    s.scope = (b.selection && !b.selection->isEmpty()) ? ReplaceScope::Selection
                                                       : ReplaceScope::Viewport;
    s.scope_initialized = true;
  }
  if (b.isValid()) {
    if (!s.viewport_items_loaded && b.build_viewport_region) collectViewportInto(s, b);
    if (s.selection_items_dirty && b.selection) collectSelectionInto(s, b);
    syncStaticDiagnostics(s, b, /*force=*/true);
  }
  s.dry_run_dirty = true;
  s.dry_run_dirty_since = std::chrono::steady_clock::now();
  s.preview_cache_key.valid = false;
}

void ReplaceController::openForSelectedItems(SessionID session_id) {
  active_session_id_ = session_id;
  SessionState &s = getOrCreateSession(session_id);
  const ReplaceSessionBinding b = resolveBinding(session_id);
  collectSelectionInto(s, b);

  std::vector<RuleGroup> initial_rules;
  initial_rules.reserve(s.selection_items.size());
  for (const uint16_t id : s.selection_items) {
    if (id != 0u) initial_rules.push_back(RuleGroup{.sources = {id}});
  }
  s.rule_model.setRules(std::move(initial_rules));
  s.scope = ReplaceScope::Selection;
  s.scope_initialized = true;

  // D12 fix: reset active_rule_set_name BEFORE UI refresh.
  s.active_rule_set_name.clear();
  s.rules_dirty = !s.rule_model.getRules().empty();
  s.rules_just_saved = false;
  s.window_open = true;
  ++focus_request_epoch_;

  markRulesChangedInternal(session_id, s, b, /*mark_dirty=*/false);
  if (!s.selection_items.empty()) selectSuggestionSourceItem(session_id, s.selection_items.front());
  else { s.selected_suggestion_item_id = 0u; s.suggestions.clear(); }
}

void ReplaceController::close(SessionID session_id) {
  const auto it = sessions_.find(session_id);
  if (it == sessions_.end()) return;
  it->second.window_open = false;
  it->second.preview_snapshot = {};
  it->second.preview_cache_key.valid = false;
  if (active_plan_session_id_ && *active_plan_session_id_ == session_id) cancelActivePlan();
  if (pending_plan_ && pending_plan_->session_id == session_id) pending_plan_.reset();
}

// === Frame Processing ===

void ReplaceController::processFrame() {
  processFrame(active_plan_first_frame_
                   ? std::chrono::microseconds(kFirstFrameBudget)
                   : std::chrono::microseconds(kContinuationBudget));
}

void ReplaceController::processFrame(std::chrono::microseconds plan_budget) {
  if (visual_similarity_.pollBackgroundIndexing()) {
    for (auto &[_, state] : sessions_) state.suggestions.populated = false;
  }
  if (plan_service_.isActive()) stepActivePlan(plan_budget);
  if (!active_session_id_) return;

  const auto it = sessions_.find(*active_session_id_);
  if (it == sessions_.end()) return;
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
  if (!active_plan_session_id_ || !session_resolver_) { cancelActivePlan(); return; }
  const SessionID sid = *active_plan_session_id_;
  const auto sit = sessions_.find(sid);
  const ReplaceSessionBinding b = resolveBinding(sid);
  if (sit == sessions_.end() || !b.isValid() || b.map != active_plan_map_) {
    cancelActivePlan();
    return;
  }

  active_plan_first_frame_ = false;
  if (!plan_service_.step(budget)) return;

  ReplacePlan plan = plan_service_.takePlan();
  active_plan_session_id_.reset();
  active_plan_map_ = nullptr;
  active_plan_first_frame_ = true;

  if (plan.total_potential_matches == 0u) {
    Core::notifyInfo(notification_sink_,
                     "No items matching the rules were found in the selected scope.");
    return;
  }
  std::string message = formatConfirmMessage(plan, sit->second.post_borderize);
  pending_plan_ = PendingPlan{.session_id = sid, .plan = std::move(plan)};
  if (on_confirm_execute_requested_) {
    on_confirm_execute_requested_("Confirm Bulk Replacement", std::move(message));
  }
}

void ReplaceController::processActiveSessionFrame(SessionID session_id, SessionState &s) {
  const ReplaceSessionBinding b = resolveBinding(session_id);
  if (!b.isValid()) return;
  if (s.selection_items_dirty && b.selection) collectSelectionInto(s, b);

  // 1. P09 background indexing (or warm binary cache hit) & Smart Suggestions.
  if (b.sprite_source) {
    const VisualSimilarityContext vctx = buildVisualContext(b);
    if (!visual_similarity_.isIndexed(vctx) && !visual_similarity_.isBackgroundIndexing()) {
      (void)visual_similarity_.startBackgroundIndexing(vctx);
    }
    if (visual_similarity_.isIndexed(vctx) && s.selected_suggestion_item_id != 0u &&
        (!s.suggestions.populated ||
         s.suggestions.source_item_id != s.selected_suggestion_item_id)) {
      refreshSuggestionsInternal(s, b, /*oklab_only=*/false);
    }
  }

  if (s.rule_model.getRevision() != s.observed_rules_revision) {
    markRulesChangedInternal(session_id, s, b, /*mark_dirty=*/true);
  } else {
    syncStaticDiagnostics(s, b, /*force=*/false);
  }

  ViewportRegion vp;
  if (((s.scope == ReplaceScope::Viewport) || s.live_preview_enabled) && b.build_viewport_region) {
    vp = b.build_viewport_region();
  }

  // 2. P01 debounced dry-run counts (Selection/Viewport only; NEVER auto AllMap).
  const auto now = std::chrono::steady_clock::now();
  const TelemetryCacheKey desired_key = makeTelemetryKey(s, b, vp);
  if (desired_key != s.telemetry_cache_key) {
    if (desired_key != s.pending_telemetry_key) {
      s.pending_telemetry_key = desired_key;
      s.dry_run_dirty = true;
      s.dry_run_dirty_since = now;
      for (RuleRowTelemetry &row : s.row_telemetry) row.hits_known = false;
    }
    if (s.scope != ReplaceScope::AllMap && s.dry_run_dirty &&
        (now - s.dry_run_dirty_since >= dry_run_debounce_)) {
      refreshDryRunTelemetryInternal(s, b, vp);
    }
  }

  // 3. P04 non-destructive live preview snapshot (read-only; cached by key).
  if (s.live_preview_enabled) {
    updatePreviewSnapshotInternal(s, b, vp);
  } else if (s.preview_snapshot.enabled) {
    s.preview_snapshot = {};
    s.preview_cache_key.valid = false;
  }
}

// === Plan / Execute / Cancel ===

bool ReplaceController::requestExecute(SessionID session_id) {
  const ReplaceSessionBinding b = resolveBinding(session_id);
  if (!b.isValid()) return false;
  SessionState &s = getOrCreateSession(session_id);

  if (s.rule_model.getRuleCount() == 0u) {
    Core::notifyInfo(notification_sink_, "No replacement rules defined.");
    return false;
  }
  if (RuleModel::expandRuleGroups(s.rule_model.getRules()).empty()) {
    Core::notifyWarning(notification_sink_, "All replacement rules are incomplete.");
    return false;
  }
  if (s.scope == ReplaceScope::Selection && (!b.selection || b.selection->isEmpty())) {
    Core::notifyInfo(notification_sink_, "No items are selected on the map.");
    return false;
  }

  cancelActivePlan();
  ReplacePlanRequest req{.groups = s.rule_model.getRules(), .scope = s.scope,
                         .selection_mode = SelectionTargetMode::SelectedEntities};
  if (s.scope == ReplaceScope::Viewport && b.build_viewport_region) {
    req.viewport = b.build_viewport_region();
  }
  if (s.live_preview_enabled) {
    if (s.preview_seed == 0ULL) s.preview_seed = generateNonZeroSeed();
    req.seed = s.preview_seed;
    req.use_position_hash_rng = true;
  }

  plan_service_.start({.map = b.map, .item_store = b.item_store, .selection = b.selection,
                       .map_mutation_epoch = b.map_mutation_epoch, .request = std::move(req)});
  active_plan_session_id_ = session_id;
  active_plan_map_ = b.map;
  active_plan_first_frame_ = true;
  return true;
}

void ReplaceController::cancelActivePlan() {
  plan_service_.cancel();
  active_plan_session_id_.reset();
  active_plan_map_ = nullptr;
  active_plan_first_frame_ = true;
  pending_plan_.reset();
}

ReplaceApplyResult ReplaceController::confirmPendingExecute() {
  if (!pending_plan_) return {.status = ReplaceApplyStatus::EmptyPlan};
  PendingPlan pending = std::move(*pending_plan_);
  pending_plan_.reset();

  const ReplaceSessionBinding b = resolveBinding(pending.session_id);
  if (!b.isValid()) {
    Core::notifyWarning(notification_sink_,
                        "Cannot apply replacement: active map session is no longer available.");
    return {.status = ReplaceApplyStatus::InvalidContext, .error = "Invalid session binding."};
  }

  SessionState &s = getOrCreateSession(pending.session_id);
  const ReplaceApplyResult res = ReplaceApplyService::apply(
      {.map = b.map, .item_store = b.item_store, .history = b.history,
       .selection = b.selection, .brush_registry = b.brush_registry,
       .expected_map_mutation_epoch = b.map_mutation_epoch,
       .options = {.post_borderize = s.post_borderize}},
      pending.plan);

  if (res.status == ReplaceApplyStatus::StalePlan) {
    Core::notifyWarning(notification_sink_,
                        "Map changed while confirmation was open. Please run Execute again.");
    return res;
  }
  if (res.status == ReplaceApplyStatus::InvalidContext) {
    Core::notifyError(notification_sink_,
                      res.error.empty() ? "Failed to apply replacement plan." : res.error);
    return res;
  }
  if (res.status == ReplaceApplyStatus::EmptyPlan) {
    Core::notifyInfo(notification_sink_, "0 items changed (probability rolls missed).");
    return res;
  }

  if (b.notify_tiles_mutated && !res.mutated_positions.empty()) {
    b.notify_tiles_mutated(res.mutated_positions);
  }
  invalidateSessionCaches(s, false, false, true);

  if (res.replaced_count + res.added_count + res.removed_count > 0u) {
    Core::notifySuccess(notification_sink_, formatApplySuccessToast(res));
  } else {
    Core::notifyInfo(notification_sink_, "0 items changed (probability rolls missed).");
  }
  return res;
}

// === Session Mutations ===

void ReplaceController::notifyRulesMutated(SessionID session_id) {
  SessionState &s = getOrCreateSession(session_id);
  markRulesChangedInternal(session_id, s, resolveBinding(session_id), true);
}

void ReplaceController::setScope(SessionID session_id, ReplaceScope scope) {
  SessionState &s = getOrCreateSession(session_id);
  s.scope_initialized = true;
  if (s.scope == scope) return;
  s.scope = scope;
  invalidateSessionCaches(s, false, false, false);
  for (RuleRowTelemetry &row : s.row_telemetry) row.hits_known = false;
}

void ReplaceController::refreshViewportItems(SessionID session_id) {
  collectViewportInto(getOrCreateSession(session_id), resolveBinding(session_id));
}

void ReplaceController::refreshSelectionItems(SessionID session_id) {
  collectSelectionInto(getOrCreateSession(session_id), resolveBinding(session_id));
}

void ReplaceController::selectSuggestionSourceItem(SessionID session_id, uint16_t item_id) {
  SessionState &s = getOrCreateSession(session_id);
  s.selected_suggestion_item_id = item_id;
  if (item_id == 0u) { s.suggestions.clear(); return; }
  refreshSuggestionsInternal(s, resolveBinding(session_id), false);
}

void ReplaceController::setOklabProfile(SessionID session_id, SimilarityProfile profile) {
  SessionState &s = getOrCreateSession(session_id);
  OklabTuningParams next = makeDefaultOklabTuningParams(profile);
  next.min_score = s.oklab_tuning.min_score;
  if (s.oklab_profile == profile && s.oklab_tuning == next) return;
  s.oklab_profile = profile;
  s.oklab_tuning = next;
  if (s.selected_suggestion_item_id != 0u) {
    refreshSuggestionsInternal(s, resolveBinding(session_id),
                               s.suggestions.populated &&
                                   s.suggestions.source_item_id == s.selected_suggestion_item_id);
  }
}

void ReplaceController::setOklabFilterMode(SessionID session_id, SuggestionFilterMode mode) {
  SessionState &s = getOrCreateSession(session_id);
  if (s.oklab_filter_mode == mode) return;
  s.oklab_filter_mode = mode;
  if (s.selected_suggestion_item_id != 0u) {
    refreshSuggestionsInternal(s, resolveBinding(session_id),
                               s.suggestions.populated &&
                                   s.suggestions.source_item_id == s.selected_suggestion_item_id);
  }
}

void ReplaceController::setOklabTuningParams(SessionID session_id, const OklabTuningParams &params) {
  SessionState &s = getOrCreateSession(session_id);
  if (s.oklab_tuning == params) return;
  s.oklab_tuning = params;
  if (s.selected_suggestion_item_id != 0u) {
    refreshSuggestionsInternal(s, resolveBinding(session_id),
                               s.suggestions.populated &&
                                   s.suggestions.source_item_id == s.selected_suggestion_item_id);
  }
}

void ReplaceController::triggerManualDryRunCount(SessionID session_id) {
  SessionState &s = getOrCreateSession(session_id);
  const ReplaceSessionBinding b = resolveBinding(session_id);
  if (!b.isValid()) return;
  ViewportRegion vp;
  if (s.scope == ReplaceScope::Viewport && b.build_viewport_region) vp = b.build_viewport_region();
  refreshDryRunTelemetryInternal(s, b, vp);
}

void ReplaceController::setLivePreviewEnabled(SessionID session_id, bool enabled) {
  SessionState &s = getOrCreateSession(session_id);
  if (s.live_preview_enabled == enabled) return;
  s.live_preview_enabled = enabled;
  s.preview_cache_key.valid = false;
  if (enabled) { if (s.preview_seed == 0ULL) s.preview_seed = generateNonZeroSeed(); }
  else { s.preview_hold_before = false; s.preview_snapshot = {}; }
}

void ReplaceController::setPreviewHighlightOnlyHint(SessionID session_id, bool highlight_only) {
  SessionState &s = getOrCreateSession(session_id);
  if (s.preview_highlight_only_hint == highlight_only) return;
  s.preview_highlight_only_hint = highlight_only;
  s.preview_cache_key.valid = false;
}

uint64_t ReplaceController::rerollPreviewSeed(SessionID session_id) {
  SessionState &s = getOrCreateSession(session_id);
  s.preview_seed = generateNonZeroSeed(s.preview_seed);
  s.preview_cache_key.valid = false;
  return s.preview_seed;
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
  if (rep.matched_rules > 0u) markRulesChangedInternal(session_id, s, b, true);
  if (on_auto_match_feedback_) {
    on_auto_match_feedback_("Auto Match Rules",
                            formatAutoMatchFeedback(target_brush.getName(), rep),
                            rep.hasWarnings() || rep.matched_rules == 0u);
  }
  return rep;
}

// === Persisted Rule Set CRUD ===

bool ReplaceController::saveActiveRuleSet(SessionID session_id) {
  const SessionState &s = getOrCreateSession(session_id);
  return !s.active_rule_set_name.empty() && saveRuleSetAs(session_id, s.active_rule_set_name).ok;
}

IO::AtomicWriteResult ReplaceController::saveRuleSetAs(SessionID session_id,
                                                       std::string_view name) {
  SessionState &s = getOrCreateSession(session_id);
  const auto res = rules_store_.saveRuleSet(name, s.rule_model.getRules());
  if (!res.ok) { Core::notifyError(notification_sink_, res.error); return res; }
  s.active_rule_set_name = std::string(name);
  s.rules_dirty = false;
  s.rules_just_saved = true;
  return res;
}

bool ReplaceController::loadRuleSet(SessionID session_id, std::string_view name) {
  const RuleSet *rs = rules_store_.findRuleSet(name);
  if (!rs) return false;
  SessionState &s = getOrCreateSession(session_id);
  s.rule_model.setRules(rs->rules);
  s.active_rule_set_name = rs->name;
  s.rules_dirty = false;
  s.rules_just_saved = false;
  markRulesChangedInternal(session_id, s, resolveBinding(session_id), false);
  return true;
}

IO::AtomicWriteResult ReplaceController::renameRuleSet(std::string_view old_name,
                                                       std::string_view new_name) {
  const auto res = rules_store_.renameRuleSet(old_name, new_name);
  if (!res.ok) { Core::notifyError(notification_sink_, res.error); return res; }
  for (auto &[_, s] : sessions_) {
    if (s.active_rule_set_name == old_name) s.active_rule_set_name = std::string(new_name);
  }
  return res;
}

IO::AtomicWriteResult ReplaceController::deleteRuleSet(std::string_view name) {
  const auto res = rules_store_.deleteRuleSet(name);
  if (!res.ok) { Core::notifyError(notification_sink_, res.error); return res; }
  for (auto &[_, s] : sessions_) {
    if (s.active_rule_set_name == name) {
      s.active_rule_set_name.clear();
      s.rules_just_saved = false;
      s.rules_dirty = !s.rule_model.getRules().empty();
    }
  }
  return res;
}

// === Lifecycle Hooks (All 6 Boundaries) ===

void ReplaceController::onTabChanged(SessionID session_id) {
  active_session_id_ = session_id;
  if (pending_plan_ && pending_plan_->session_id != session_id) pending_plan_.reset();
  if (const auto it = sessions_.find(session_id); it != sessions_.end() && it->second.window_open) {
    const ReplaceSessionBinding b = resolveBinding(session_id);
    if (b.isValid()) {
      if (it->second.selection_items_dirty && b.selection) collectSelectionInto(it->second, b);
      syncStaticDiagnostics(it->second, b, false);
    }
    it->second.preview_cache_key.valid = false;
  }
}

void ReplaceController::onSessionDestroyed(SessionID session_id) {
  if (active_plan_session_id_ && *active_plan_session_id_ == session_id) cancelActivePlan();
  if (pending_plan_ && pending_plan_->session_id == session_id) pending_plan_.reset();
  sessions_.erase(session_id);
  if (active_session_id_ && *active_session_id_ == session_id) active_session_id_.reset();
}
void ReplaceController::onAllSessionsClosed() {
  cancelActivePlan(); sessions_.clear(); active_session_id_.reset();
  visual_similarity_.onClientUnloaded();
}
void ReplaceController::onClientUnloaded() {
  cancelActivePlan(); visual_similarity_.onClientUnloaded();
  for (auto &[_, s] : sessions_) invalidateSessionCaches(s, true, true, true);
}
void ReplaceController::onClientLoaded() {
  visual_similarity_.reset();
  for (auto &[_, s] : sessions_) invalidateSessionCaches(s, true, true, true);
}
void ReplaceController::onSelectionChanged(SessionID session_id) {
  const auto it = sessions_.find(session_id);
  if (it == sessions_.end()) return;
  ++it->second.selection_epoch;
  it->second.selection_items_dirty = true;
  if (it->second.scope == ReplaceScope::Selection) invalidateSessionCaches(it->second, false, false, false);
}
bool ReplaceController::isVisualIndexReady(SessionID session_id) const {
  const ReplaceSessionBinding b = resolveBinding(session_id);
  return b.isValid() && visual_similarity_.isIndexed(buildVisualContext(b));
}

// === Private Helpers ===

void ReplaceController::syncStaticDiagnostics(SessionState &s, const ReplaceSessionBinding &b,
                                              bool force) {
  const bool store_changed =
      (s.diag_item_store != b.item_store) || (s.diag_catalog_epoch != b.catalog_epoch);
  if (!force && !store_changed && s.row_telemetry.size() == s.rule_model.getRuleCount()) return;
  auto fresh = RuleModel::computeRowDiagnostics(s.rule_model.getRules(), b.item_store);
  if (!force && !store_changed && fresh.size() == s.row_telemetry.size()) {
    for (size_t i = 0; i < fresh.size(); ++i) {
      fresh[i].potential_hits = s.row_telemetry[i].potential_hits;
      fresh[i].hits_known = s.row_telemetry[i].hits_known;
    }
  }
  s.row_telemetry = std::move(fresh);
  s.diag_item_store = b.item_store;
  s.diag_catalog_epoch = b.catalog_epoch;
}

void ReplaceController::markRulesChangedInternal(SessionID session_id, SessionState &s,
                                                 const ReplaceSessionBinding &b, bool mark_dirty) {
  s.observed_rules_revision = s.rule_model.getRevision();
  if (mark_dirty) { s.rules_dirty = true; s.rules_just_saved = false; }
  if (pending_plan_ && pending_plan_->session_id == session_id) pending_plan_.reset();
  syncStaticDiagnostics(s, b, /*force=*/true);
  invalidateSessionCaches(s, false, false, false);
}

void ReplaceController::refreshSuggestionsInternal(SessionState &s, const ReplaceSessionBinding &b,
                                                   bool oklab_only) {
  const uint16_t id = s.selected_suggestion_item_id;
  if (id == 0u || !b.isValid()) { s.suggestions.clear(); return; }
  const VisualSimilarityContext vctx = buildVisualContext(b);
  if (!visual_similarity_.isIndexed(vctx)) { s.suggestions.clear(); return; }

  if (!oklab_only) {
    auto classicQuery = [&](SuggestionFilterMode mode) {
      return visual_similarity_.findSimilar(
          vctx, {.item_id = id, .max_results = kDefaultSimilarLimit, .filter_mode = mode,
                 .profile = SimilarityProfile::ReduxClassic, .min_score = kMinimumSimilarityScore});
    };
    s.suggestions.classic_none = classicQuery(SuggestionFilterMode::None);
    s.suggestions.classic_similar = classicQuery(SuggestionFilterMode::Similar);
    s.suggestions.classic_exact = classicQuery(SuggestionFilterMode::Exact);
  }
  s.suggestions.oklab_hybrid = visual_similarity_.findSimilar(
      vctx, {.item_id = id, .max_results = kDefaultSimilarLimit, .filter_mode = s.oklab_filter_mode,
             .profile = s.oklab_profile, .min_score = static_cast<double>(s.oklab_tuning.min_score),
             .oklab_tuning = s.oklab_tuning});
  s.suggestions.source_item_id = id;
  s.suggestions.populated = true;
}

void ReplaceController::refreshDryRunTelemetryInternal(SessionState &s,
                                                       const ReplaceSessionBinding &b,
                                                       const ViewportRegion &vp) {
  auto telemetry = RuleModel::computeRowDiagnostics(s.rule_model.getRules(), b.item_store);
  ReplacePlanService dry_planner;
  const ReplacePlan dry_plan = dry_planner.planAll({
      .map = b.map, .item_store = b.item_store, .selection = b.selection,
      .map_mutation_epoch = b.map_mutation_epoch,
      .request = {.groups = s.rule_model.getRules(), .scope = s.scope,
                  .viewport = (s.scope == ReplaceScope::Viewport) ? vp : ViewportRegion{},
                  .selection_mode = SelectionTargetMode::SelectedEntities,
                  .seed = 1ULL, .use_position_hash_rng = true},
  });
  const size_t n = std::min(telemetry.size(), dry_plan.per_row_stats.size());
  for (size_t i = 0; i < n; ++i) {
    telemetry[i].potential_hits = dry_plan.per_row_stats[i].potential_hits;
    telemetry[i].hits_known = true;
  }
  s.row_telemetry = std::move(telemetry);
  s.diag_item_store = b.item_store;
  s.diag_catalog_epoch = b.catalog_epoch;
  s.dry_run_dirty = false;
  s.telemetry_cache_key = makeTelemetryKey(s, b, vp);
  s.pending_telemetry_key = s.telemetry_cache_key;
}

void ReplaceController::updatePreviewSnapshotInternal(SessionState &s,
                                                      const ReplaceSessionBinding &b,
                                                      const ViewportRegion &vp) {
  if (s.preview_seed == 0ULL) s.preview_seed = generateNonZeroSeed();
  const PreviewCacheKey key{
      .rules_revision = s.rule_model.getRevision(),
      .map_revision = static_cast<uint64_t>(b.map->getRevision()),
      .map_mutation_epoch = b.map_mutation_epoch, .scope = s.scope,
      .preview_seed = s.preview_seed, .selection_epoch = s.selection_epoch,
      .viewport = vp, .highlight_only = s.preview_highlight_only_hint, .valid = true};
  if (key == s.preview_cache_key) return;

  // Strictly read-only: NEVER mutates ChunkedMap or HistoryManager.
  s.preview_snapshot = ReplacePlanService::buildPreviewSnapshot(
      {.map = b.map, .item_store = b.item_store, .selection = b.selection,
       .map_mutation_epoch = b.map_mutation_epoch, .rules_epoch = s.rule_model.getRevision(),
       .seed = s.preview_seed, .scope = s.scope, .active_viewport = vp,
       .selection_mode = SelectionTargetMode::SelectedEntities,
       .groups = s.rule_model.getRules(), .highlight_only = s.preview_highlight_only_hint});
  s.preview_cache_key = key;
}

} // namespace MapEditor::Controllers
