#pragma once

#include "Core/INotificationSink.h"
#include "Domain/Position.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "IO/AtomicFile.h"
#include "Services/Replace/ReplacePlanService.h"
#include "Services/Replace/ReplaceRulesStore.h"
#include "Services/Replace/RuleModel.h"
#include "Services/Replace/VisualSimilarityService.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
class IBrush;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
class ItemDefinitionStore;
namespace History {
class HistoryManager;
} // namespace History
} // namespace Domain

namespace IO {
class ISpriteSource;
} // namespace IO

namespace Services::Selection {
class SelectionService;
} // namespace Services::Selection

namespace Controllers {

using SessionID = uint64_t;

/**
 * Lightweight, non-owning snapshot of a session's replace-relevant state,
 * supplied by ReplaceSessionResolver so ReplaceController remains decoupled
 * from Application / Presentation / ImGui and 100% headless-testable.
 */
struct ReplaceSessionBinding {
  Domain::ChunkedMap *map = nullptr;
  const Domain::ItemDefinitionStore *item_store = nullptr;
  std::shared_ptr<IO::ISpriteSource> sprite_source;
  Domain::History::HistoryManager *history = nullptr;
  Services::Selection::SelectionService *selection = nullptr;
  Brushes::BrushRegistry *brush_registry = nullptr;
  uint64_t catalog_epoch = 0;
  uint64_t brush_epoch = 0;
  uint64_t map_mutation_epoch = 0;
  std::function<Domain::Replace::ViewportRegion()> build_viewport_region;
  std::function<void(std::span<const Domain::Position>)> notify_tiles_mutated;

  [[nodiscard]] bool isValid() const noexcept {
    return map != nullptr && item_store != nullptr;
  }
};

using ReplaceSessionResolver = std::function<ReplaceSessionBinding(SessionID)>;

struct SmartSuggestionsCache {
  uint16_t source_item_id = 0u;
  std::vector<Domain::Replace::SimilarItemMatch> classic_none;
  std::vector<Domain::Replace::SimilarItemMatch> classic_similar;
  std::vector<Domain::Replace::SimilarItemMatch> classic_exact;
  std::vector<Domain::Replace::SimilarItemMatch> oklab_hybrid;
  bool populated = false;

  void clear() noexcept {
    source_item_id = 0u;
    classic_none.clear();
    classic_similar.clear();
    classic_exact.clear();
    oklab_hybrid.clear();
    populated = false;
  }
};

/**
 * Headless session coordinator for Advanced Replace Tool, Smart Suggestions
 * (Classic Redux + P08 OKLab Hybrid), P01 Live Telemetry, P04 Non-Destructive
 * Live Preview, P09 Background Indexing/Cancellation, and P10 Auto-Match /
 * Post-Borderize.
 */
class ReplaceController {
public:
  using SessionID = MapEditor::Controllers::SessionID;
  using SessionResolver = ReplaceSessionResolver;
  using ConfirmExecuteCallback =
      std::function<void(std::string title, std::string message)>;
  using AutoMatchFeedbackCallback =
      std::function<void(std::string title, std::string message,
                         bool has_warnings)>;

  static constexpr std::chrono::milliseconds kFirstFrameBudget{28};
  static constexpr std::chrono::milliseconds kContinuationBudget{12};
  static constexpr std::chrono::milliseconds kDefaultDryRunDebounce{250};

  struct TelemetryCacheKey {
    uint64_t rules_revision = 0;
    uint64_t map_revision = 0;
    uint64_t map_mutation_epoch = 0;
    Domain::Replace::ReplaceScope scope =
        Domain::Replace::ReplaceScope::Viewport;
    uint64_t selection_epoch = 0;
    Domain::Replace::ViewportRegion viewport{};
    bool valid = false;

    [[nodiscard]] bool operator==(const TelemetryCacheKey &) const = default;
  };

  struct PreviewCacheKey {
    uint64_t rules_revision = 0;
    uint64_t map_revision = 0;
    uint64_t map_mutation_epoch = 0;
    Domain::Replace::ReplaceScope scope =
        Domain::Replace::ReplaceScope::Viewport;
    uint64_t preview_seed = 0;
    uint64_t selection_epoch = 0;
    Domain::Replace::ViewportRegion viewport{};
    bool highlight_only = false;
    bool valid = false;

    [[nodiscard]] bool operator==(const PreviewCacheKey &) const = default;
  };

  struct SessionState {
    Services::Replace::RuleModel rule_model;
    Domain::Replace::ReplaceScope scope =
        Domain::Replace::ReplaceScope::Viewport;
    bool scope_initialized = false;
    std::string active_rule_set_name;
    bool rules_dirty = false;
    bool rules_just_saved = false;
    bool window_open = false;
    uint16_t selected_suggestion_item_id = 0u;
    std::vector<uint16_t> viewport_items;
    std::vector<uint16_t> selection_items;
    bool viewport_items_loaded = false;
    bool selection_items_dirty = true;

    SmartSuggestionsCache suggestions;
    Domain::Replace::SimilarityProfile oklab_profile =
        Domain::Replace::SimilarityProfile::Balanced;
    Domain::Replace::SuggestionFilterMode oklab_filter_mode =
        Domain::Replace::SuggestionFilterMode::None;
    Domain::Replace::OklabTuningParams oklab_tuning{};

    // P01 Dry-Run Telemetry
    std::vector<Domain::Replace::RuleRowTelemetry> row_telemetry;

    // P04 Non-Destructive Live Preview (read-only snapshot; never mutates map)
    bool live_preview_enabled = false;
    bool preview_hold_before = false;
    bool preview_highlight_only_hint = false;
    uint64_t preview_seed = 0ULL;
    Domain::Replace::ReplacePreviewSnapshot preview_snapshot;

    // P10 Auto-Match & Post-Borderize
    bool post_borderize = false;
    Domain::Replace::AutoMatchOptions auto_match_options{};

    // Internal cache/invalidation bookkeeping
    uint64_t selection_epoch = 0ULL;
    uint64_t observed_rules_revision = 0ULL;
    const Domain::ItemDefinitionStore *diag_item_store = nullptr;
    uint64_t diag_catalog_epoch = 0ULL;
    bool dry_run_dirty = true;
    std::chrono::steady_clock::time_point dry_run_dirty_since{};
    TelemetryCacheKey telemetry_cache_key{};
    TelemetryCacheKey pending_telemetry_key{};
    PreviewCacheKey preview_cache_key{};
  };

  explicit ReplaceController(
      SessionResolver session_resolver,
      Core::INotificationSink *notification_sink = nullptr,
      std::optional<std::filesystem::path> rules_toml_path = std::nullopt,
      std::optional<std::filesystem::path> visual_cache_dir = std::nullopt,
      bool enable_visual_disk_cache = true);

  ~ReplaceController();

  ReplaceController(const ReplaceController &) = delete;
  ReplaceController &operator=(const ReplaceController &) = delete;

  // === Wiring & Configuration ===

  void setSessionResolver(SessionResolver resolver) {
    session_resolver_ = std::move(resolver);
  }
  void setNotificationSink(Core::INotificationSink *sink) noexcept {
    notification_sink_ = sink;
  }
  void setOnConfirmExecuteRequested(ConfirmExecuteCallback cb) {
    on_confirm_execute_requested_ = std::move(cb);
  }
  void setOnAutoMatchFeedback(AutoMatchFeedbackCallback cb) {
    on_auto_match_feedback_ = std::move(cb);
  }
  void setDryRunDebounce(std::chrono::milliseconds debounce) noexcept {
    dry_run_debounce_ = debounce;
  }
  void setDefaultPreferences(
      Domain::Replace::SimilarityProfile oklab_profile,
      Domain::Replace::SuggestionFilterMode oklab_filter_mode,
      bool strict_door_matching) noexcept {
    default_oklab_profile_ = oklab_profile;
    default_oklab_filter_mode_ = oklab_filter_mode;
    default_strict_door_matching_ = strict_door_matching;
  }

  // === Entry Points & Window State ===

  void open(SessionID session_id, bool selection_only = false);
  void openForSelectedItems(SessionID session_id);
  void close(SessionID session_id);

  // === Frame Processing ===

  void processFrame();
  void processFrame(std::chrono::microseconds plan_budget);

  // === Plan / Execute / Cancel ===

  bool requestExecute(SessionID session_id);
  void cancelActivePlan();
  Domain::Replace::ReplaceApplyResult confirmPendingExecute();
  void dismissPendingExecute() noexcept { pending_plan_.reset(); }

  // === Rule Model & Session Mutations ===

  Services::Replace::RuleModel &getRuleModelMut(SessionID session_id) {
    return getOrCreateSession(session_id).rule_model;
  }
  void notifyRulesMutated(SessionID session_id);

  void setScope(SessionID session_id, Domain::Replace::ReplaceScope scope);
  void refreshViewportItems(SessionID session_id);
  void refreshSelectionItems(SessionID session_id);
  void selectSuggestionSourceItem(SessionID session_id, uint16_t item_id);
  void setOklabProfile(SessionID session_id,
                       Domain::Replace::SimilarityProfile profile);
  void setOklabFilterMode(SessionID session_id,
                          Domain::Replace::SuggestionFilterMode mode);
  void setOklabTuningParams(SessionID session_id,
                            const Domain::Replace::OklabTuningParams &params);
  void triggerManualDryRunCount(SessionID session_id);

  // P04 Non-Destructive Live Preview Controls
  void setLivePreviewEnabled(SessionID session_id, bool enabled);
  void setPreviewHoldBefore(SessionID session_id, bool hold_before) {
    getOrCreateSession(session_id).preview_hold_before = hold_before;
  }
  void setPreviewHighlightOnlyHint(SessionID session_id, bool highlight_only);
  uint64_t rerollPreviewSeed(SessionID session_id);

  // P10 Auto-Match & Post-Borderize Controls
  void setPostBorderize(SessionID session_id, bool enabled) {
    getOrCreateSession(session_id).post_borderize = enabled;
  }
  void setAutoMatchOptions(SessionID session_id,
                           const Domain::Replace::AutoMatchOptions &options) {
    getOrCreateSession(session_id).auto_match_options = options;
  }
  void setStrictDoorMatching(SessionID session_id, bool strict) {
    getOrCreateSession(session_id).auto_match_options.strict_door_matching =
        strict;
  }
  Domain::Replace::AutoMatchReport runAutoMatch(
      SessionID session_id, const Brushes::IBrush &target_brush,
      std::optional<Domain::Replace::AutoMatchOptions> options_override =
          std::nullopt);

  // === Persisted Rule Set CRUD ===

  bool saveActiveRuleSet(SessionID session_id);
  IO::AtomicWriteResult saveRuleSetAs(SessionID session_id,
                                      std::string_view name);
  bool loadRuleSet(SessionID session_id, std::string_view name);
  IO::AtomicWriteResult renameRuleSet(std::string_view old_name,
                                      std::string_view new_name);
  IO::AtomicWriteResult deleteRuleSet(std::string_view name);
  [[nodiscard]] Services::Replace::RuleSetNameValidation validateRuleSetName(
      std::string_view name,
      std::optional<std::string_view> ignore_existing = std::nullopt) const {
    return rules_store_.validateRuleSetName(name, ignore_existing);
  }
  [[nodiscard]] std::vector<std::string> listRuleSetNames() const {
    return rules_store_.listRuleSetNames();
  }
  [[nodiscard]] const Domain::Replace::RuleSet *
  findRuleSet(std::string_view name) const noexcept {
    return rules_store_.findRuleSet(name);
  }

  // === Lifecycle Hooks (All 6 Boundaries) ===

  void onTabChanged(SessionID session_id);
  void onSessionDestroyed(SessionID session_id);
  void onAllSessionsClosed();
  void onClientUnloaded();
  void onClientLoaded();
  void onSelectionChanged(SessionID session_id);

  // === Read-Only Queries for ReplaceMediator & Overlays ===

  [[nodiscard]] std::optional<SessionID> getActiveSessionId() const noexcept {
    return active_session_id_;
  }
  [[nodiscard]] const SessionState *
  findSessionState(SessionID session_id) const noexcept {
    const auto it = sessions_.find(session_id);
    return it != sessions_.end() ? &it->second : nullptr;
  }
  [[nodiscard]] const SessionState *getActiveSessionState() const noexcept {
    return active_session_id_ ? findSessionState(*active_session_id_) : nullptr;
  }
  [[nodiscard]] bool isWindowOpen(SessionID session_id) const noexcept {
    const SessionState *state = findSessionState(session_id);
    return state != nullptr && state->window_open;
  }
  [[nodiscard]] bool isActiveWindowOpen() const noexcept {
    const SessionState *state = getActiveSessionState();
    return state != nullptr && state->window_open;
  }
  [[nodiscard]] uint64_t getFocusRequestEpoch() const noexcept {
    return focus_request_epoch_;
  }
  [[nodiscard]] bool isPlanRunning() const noexcept {
    return plan_service_.isActive();
  }
  [[nodiscard]] Services::Replace::ReplacePlanProgress
  getPlanProgress() const noexcept {
    return plan_service_.getProgress();
  }
  [[nodiscard]] Services::Replace::ReplacePlanState
  getPlanState() const noexcept {
    return plan_service_.getState();
  }
  [[nodiscard]] bool hasPendingConfirmation() const noexcept {
    return pending_plan_.has_value();
  }
  [[nodiscard]] bool
  hasPendingConfirmationFor(SessionID session_id) const noexcept {
    return pending_plan_.has_value() && pending_plan_->session_id == session_id;
  }
  [[nodiscard]] Domain::Replace::VisualIndexingProgress
  getVisualIndexingProgress() const noexcept {
    return visual_similarity_.getIndexingProgress();
  }
  [[nodiscard]] bool isVisualBackgroundIndexing() const noexcept {
    return visual_similarity_.isBackgroundIndexing();
  }
  [[nodiscard]] bool isVisualIndexReady(SessionID session_id) const;
  [[nodiscard]] const Domain::Replace::ReplacePreviewSnapshot *
  getActivePreviewSnapshot() const noexcept {
    const SessionState *s = getActiveSessionState();
    return (s && s->window_open && s->live_preview_enabled &&
            s->preview_snapshot.enabled)
               ? &s->preview_snapshot
               : nullptr;
  }
  [[nodiscard]] bool isActivePreviewHoldBefore() const noexcept {
    const SessionState *s = getActiveSessionState();
    return s != nullptr && s->preview_hold_before;
  }
  [[nodiscard]] const Services::Replace::ReplaceRulesStore &
  getRulesStore() const noexcept {
    return rules_store_;
  }
  [[nodiscard]] Services::Replace::VisualSimilarityService &
  getVisualSimilarityService() noexcept {
    return visual_similarity_;
  }
  [[nodiscard]] const Services::Replace::VisualSimilarityService &
  getVisualSimilarityService() const noexcept {
    return visual_similarity_;
  }

private:
  struct PendingPlan {
    SessionID session_id = 0;
    Domain::Replace::ReplacePlan plan{};
  };

  SessionState &getOrCreateSession(SessionID session_id);
  [[nodiscard]] ReplaceSessionBinding
  resolveBinding(SessionID session_id) const {
    return session_resolver_ ? session_resolver_(session_id)
                             : ReplaceSessionBinding{};
  }
  [[nodiscard]] Services::Replace::VisualSimilarityContext
  buildVisualContext(const ReplaceSessionBinding &binding) const;

  void syncStaticDiagnostics(SessionState &state,
                             const ReplaceSessionBinding &binding,
                             bool force = false);
  void markRulesChangedInternal(SessionID session_id, SessionState &state,
                                const ReplaceSessionBinding &binding,
                                bool mark_dirty);
  void refreshSuggestionsInternal(SessionState &state,
                                  const ReplaceSessionBinding &binding,
                                  bool oklab_only);
  void refreshDryRunTelemetryInternal(
      SessionState &state, const ReplaceSessionBinding &binding,
      const Domain::Replace::ViewportRegion &viewport);
  void updatePreviewSnapshotInternal(
      SessionState &state, const ReplaceSessionBinding &binding,
      const Domain::Replace::ViewportRegion &viewport);
  void stepActivePlan(std::chrono::microseconds budget);
  void processActiveSessionFrame(SessionID session_id, SessionState &state);

  SessionResolver session_resolver_;
  Core::INotificationSink *notification_sink_ = nullptr;
  ConfirmExecuteCallback on_confirm_execute_requested_;
  AutoMatchFeedbackCallback on_auto_match_feedback_;

  Services::Replace::ReplaceRulesStore rules_store_;
  Services::Replace::VisualSimilarityService visual_similarity_;
  Services::Replace::ReplacePlanService plan_service_;
  std::filesystem::path visual_cache_dir_;
  bool enable_visual_disk_cache_ = true;

  std::chrono::milliseconds dry_run_debounce_ = kDefaultDryRunDebounce;
  Domain::Replace::SimilarityProfile default_oklab_profile_ =
      Domain::Replace::SimilarityProfile::Balanced;
  Domain::Replace::SuggestionFilterMode default_oklab_filter_mode_ =
      Domain::Replace::SuggestionFilterMode::None;
  bool default_strict_door_matching_ = false;

  std::unordered_map<SessionID, SessionState> sessions_;
  std::optional<SessionID> active_session_id_;
  std::optional<SessionID> active_plan_session_id_;
  const Domain::ChunkedMap *active_plan_map_ = nullptr;
  bool active_plan_first_frame_ = true;
  std::optional<PendingPlan> pending_plan_;
  uint64_t focus_request_epoch_ = 0ULL;
};

} // namespace Controllers
} // namespace MapEditor
