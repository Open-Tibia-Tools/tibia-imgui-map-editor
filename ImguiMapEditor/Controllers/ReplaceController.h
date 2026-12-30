#pragma once

#include "Core/BrushId.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/ScopedOwnerToken.h"
#include "Domain/Position.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "IO/AtomicFile.h"
#include "Services/Replace/ReplacePlanCoordinator.h"
#include "Services/Replace/ReplacePlanService.h"
#include "Services/Replace/ReplaceRulesStore.h"
#include "Services/Replace/ReplaceSessionState.h"
#include "Services/Replace/RuleModel.h"
#include "Services/Replace/VisualSimilarityService.h"
#include "Services/StoragePaths.h"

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
#include <type_traits>
#include <unordered_map>
#include <utility>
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
using SmartSuggestionsCache = Services::Replace::SmartSuggestionsCache;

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
  bool has_otb = false;
  uint64_t catalog_epoch = 0;
  uint64_t brush_epoch = 0;
  uint64_t map_mutation_epoch = 0;
  std::function<Domain::Replace::ViewportRegion()> build_viewport_region;
  std::function<void(std::span<const Domain::Position>)> notify_tiles_mutated;
  std::function<void(std::span<const Domain::Position>)>
      notify_tiles_visual_rollback;

  [[nodiscard]] bool isValid() const noexcept {
    return map != nullptr && item_store != nullptr;
  }
};

using ReplaceSessionResolver = std::function<ReplaceSessionBinding(SessionID)>;

/**
 * Headless session coordinator for the Advanced Replace Tool: rule state,
 * unified OKLab Smart Suggestions, live dry-run telemetry, non-destructive
 * live preview, background visual indexing, and brush auto-matching.
 */
class ReplaceController {
public:
  using SessionID = MapEditor::Controllers::SessionID;
  using SessionResolver = ReplaceSessionResolver;
  using TelemetryCacheKey = Services::Replace::TelemetryCacheKey;
  using PreviewCacheKey = Services::Replace::PreviewCacheKey;
  using SessionState = Services::Replace::ReplaceSessionState;
  using ConfirmExecuteCallback =
      std::function<void(SessionID, std::string title, std::string message)>;
  using AutoMatchFeedbackCallback =
      std::function<void(std::string title, std::string message,
                         bool has_warnings)>;

  static constexpr std::chrono::milliseconds kFirstFrameBudget{28};
  static constexpr std::chrono::milliseconds kContinuationBudget{12};
  static constexpr std::chrono::milliseconds kDefaultDryRunDebounce{250};

  explicit ReplaceController(
      SessionResolver session_resolver,
      std::optional<std::filesystem::path> rules_toml_path = std::nullopt,
      std::optional<std::filesystem::path> visual_cache_dir = std::nullopt,
      bool enable_visual_disk_cache = true,
      Services::StoragePaths storage_paths = Services::StoragePaths{});

  ~ReplaceController();

  ReplaceController(const ReplaceController &) = delete;
  ReplaceController &operator=(const ReplaceController &) = delete;

  // === Wiring & Configuration ===

  void setSessionResolver(SessionResolver resolver) {
    session_resolver_ = std::move(resolver);
  }
  void setOnConfirmExecuteRequested(ConfirmExecuteCallback cb) {
    on_confirm_execute_requested_ = std::move(cb);
  }
  void setOnAutoMatchFeedback(AutoMatchFeedbackCallback cb) {
    on_auto_match_feedback_ = std::move(cb);
  }
  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *sink) noexcept {
    feedback_sink_ = sink;
  }
  void
  setOperationRunner(Core::UserFeedback::IOperationRunner *runner) noexcept {
    operation_runner_ = runner;
  }
  void setSessionBanner(SessionID session_id,
                        Core::UserFeedback::Severity severity,
                        std::string message) {
    getOrCreateSession(session_id).setBanner(severity, std::move(message));
  }
  void dismissSessionBanner(SessionID session_id) noexcept {
    if (auto it = sessions_.find(session_id); it != sessions_.end()) {
      it->second.clearBanner();
    }
  }
  void setDefaultPreferences(
      Domain::Replace::OklabSortMode oklab_sort_mode,
      Domain::Replace::SuggestionFilterMode oklab_hard_filter,
      Domain::Replace::OklabBadgeMetric oklab_badge_metric,
      bool strict_door_matching) noexcept {
    default_oklab_tuning_ = {};
    default_oklab_tuning_.sort_mode = oklab_sort_mode;
    default_oklab_tuning_.hard_filter = oklab_hard_filter;
    default_oklab_tuning_.badge_metric = oklab_badge_metric;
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
  void cancelActivePlanForSession(SessionID session_id) {
    plan_coordinator_.cancelForSession(session_id);
  }
  Domain::Replace::ReplaceApplyResult confirmPendingExecute();
  void dismissPendingExecute() noexcept {
    plan_coordinator_.dismissPendingExecute();
  }

  // === Rule Mutations & Queries ===

  size_t addRulesWithSources(SessionID session_id,
                             std::span<const uint16_t> item_ids) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.addRulesWithSources(item_ids);
    });
  }
  Services::Replace::ExternalDropResult
  applyExternalDrop(SessionID session_id,
                    const Services::Replace::ExternalDropRequest &request) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.applyExternalDrop(request);
    });
  }
  bool moveRuleCell(SessionID session_id,
                    const Services::Replace::CellMoveRequest &request) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.moveCell(request);
    });
  }
  bool removeRuleCell(SessionID session_id, size_t row,
                      Services::Replace::CellColumn column, size_t index) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return column == Services::Replace::CellColumn::Source
                 ? rm.removeSource(row, index)
                 : rm.removeTarget(row, index);
    });
  }
  bool removeRule(SessionID session_id, size_t row) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.removeRule(row);
    });
  }
  std::optional<size_t> duplicateRuleRow(SessionID session_id, size_t row) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.duplicateRow(row);
    });
  }
  bool cycleRuleAction(SessionID session_id, size_t row) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.cycleRuleAction(row);
    });
  }
  bool setRuleAction(SessionID session_id, size_t row,
                     Domain::Replace::RuleAction action, bool remove = false) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.setRuleAction(row, action, remove);
    });
  }
  bool toggleRuleRemoval(SessionID session_id, size_t row) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.toggleRuleRemoval(row);
    });
  }
  bool addTargetsToRule(SessionID session_id, size_t row,
                        std::span<const uint16_t> item_ids) {
    return applyExternalDrop(
               session_id,
               Services::Replace::ExternalDropRequest{
                   .zone = Services::Replace::DropZone::Target,
                   .row = row,
                   .replace_target_index = std::nullopt,
                   .item_ids = item_ids,
               })
        .mutated;
  }
  void pushRuleUndoSnapshot(SessionID session_id) {
    getOrCreateSession(session_id).rule_model.pushUndoSnapshot();
  }
  bool setTargetProbabilities(SessionID session_id, size_t row,
                              std::span<const int32_t> probabilities) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.setTargetProbabilities(row, probabilities);
    });
  }
  bool setTargetProbabilitiesWithoutUndo(
      SessionID session_id, size_t row,
      std::span<const int32_t> probabilities) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.setTargetProbabilitiesWithoutUndo(row, probabilities);
    });
  }
  bool distributeEvenly(SessionID session_id, size_t row,
                        std::span<const uint8_t> locked_flags = {}) {
    return mutateRules(session_id, [&](Services::Replace::RuleModel &rm) {
      return rm.distributeEvenly(row, locked_flags);
    });
  }
  bool applyBrushWeights(SessionID session_id, size_t row);
  bool undoRules(SessionID session_id) {
    return mutateRules(
        session_id, [](Services::Replace::RuleModel &rm) { return rm.undo(); });
  }
  bool redoRules(SessionID session_id) {
    return mutateRules(
        session_id, [](Services::Replace::RuleModel &rm) { return rm.redo(); });
  }
  bool clearAllRules(SessionID session_id) {
    return mutateRules(session_id, [](Services::Replace::RuleModel &rm) {
      if (rm.getRuleCount() == 0u) {
        return false;
      }
      rm.clear();
      return true;
    });
  }
  void resetRulesToEmpty(SessionID session_id);
  [[nodiscard]] bool hasCompleteRule(SessionID session_id) const noexcept {
    const SessionState *s = findSessionState(session_id);
    return s != nullptr && s->hasCompleteRule();
  }

  // === Session Controls ===

  void setScope(SessionID session_id, Domain::Replace::ReplaceScope scope);
  void refreshViewportItems(SessionID session_id);
  void selectSuggestionSourceItem(SessionID session_id, uint16_t item_id);
  void setOklabTuningParams(SessionID session_id,
                            const Domain::Replace::OklabTuningParams &params);
  void triggerManualDryRunCount(
      SessionID session_id,
      std::chrono::microseconds initial_budget = kContinuationBudget);

  void setLivePreviewEnabled(SessionID session_id, bool enabled) {
    getOrCreateSession(session_id).setLivePreview(enabled);
  }
  void setPreviewHoldBefore(SessionID session_id, bool hold_before) {
    getOrCreateSession(session_id).preview_hold_before = hold_before;
  }
  uint64_t rerollPreviewSeed(SessionID session_id) {
    return getOrCreateSession(session_id).rerollPreviewSeed();
  }

  void setPostBorderize(SessionID session_id, bool enabled) {
    getOrCreateSession(session_id).post_borderize = enabled;
  }
  void setAutoMatchOptions(SessionID session_id,
                           const Domain::Replace::AutoMatchOptions &options) {
    getOrCreateSession(session_id).auto_match_options = options;
  }
  Domain::Replace::AutoMatchReport runAutoMatch(
      SessionID session_id, const Brushes::IBrush &target_brush,
      std::optional<Domain::Replace::AutoMatchOptions> options_override =
          std::nullopt);
  Domain::Replace::AutoMatchReport runAutoMatch(
      SessionID session_id, Core::BrushId target_brush_id,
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
  [[nodiscard]] const Domain::Replace::PersistedRuleSet *
  findRuleSet(std::string_view name) const noexcept {
    return rules_store_.findRuleSet(name);
  }

  // === Lifecycle Hooks ===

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
  [[nodiscard]] uint64_t getFocusRequestEpoch() const noexcept {
    return focus_request_epoch_;
  }
  [[nodiscard]] bool isPlanRunning() const noexcept {
    return plan_coordinator_.isPlanRunning();
  }
  [[nodiscard]] bool isTelemetryRunning() const noexcept {
    return plan_coordinator_.isTelemetryRunning();
  }
  [[nodiscard]] Services::Replace::ReplacePlanProgress
  getTelemetryProgress() const noexcept {
    return plan_coordinator_.getTelemetryProgress();
  }
  [[nodiscard]] Services::Replace::ReplacePlanProgress
  getPlanProgress() const noexcept {
    return plan_coordinator_.getPlanProgress();
  }
  [[nodiscard]] Services::Replace::ReplacePlanState
  getPlanState() const noexcept {
    return plan_coordinator_.getPlanState();
  }
  [[nodiscard]] bool hasPendingConfirmation() const noexcept {
    return plan_coordinator_.hasPendingConfirmation();
  }
  [[nodiscard]] bool
  hasPendingConfirmationFor(SessionID session_id) const noexcept {
    return plan_coordinator_.hasPendingConfirmationFor(session_id);
  }
  [[nodiscard]] Domain::Replace::VisualIndexingProgress
  getVisualIndexingProgress() const noexcept {
    return visual_similarity_.getIndexingProgress();
  }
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
  [[nodiscard]] const Services::Replace::VisualSimilarityService &
  getVisualSimilarityService() const noexcept {
    return visual_similarity_;
  }

private:
  template <typename Fn> auto mutateRules(SessionID session_id, Fn &&fn) {
    SessionState &s = getOrCreateSession(session_id);
    auto result = std::forward<Fn>(fn)(s.rule_model);
    using R = std::decay_t<decltype(result)>;
    bool mutated = false;
    if constexpr (std::is_same_v<R, bool>) {
      mutated = result;
    } else if constexpr (std::is_same_v<R, size_t>) {
      mutated = result > 0u;
    } else if constexpr (std::is_same_v<
                             R, Services::Replace::ExternalDropResult>) {
      mutated = result.mutated;
    } else {
      mutated = result.has_value();
    }
    if (mutated) {
      markRulesChangedInternal(session_id, s, resolveBinding(session_id), true);
    }
    return result;
  }

  SessionState &getOrCreateSession(SessionID session_id);
  [[nodiscard]] ReplaceSessionBinding
  resolveBinding(SessionID session_id) const {
    return session_resolver_ ? session_resolver_(session_id)
                             : ReplaceSessionBinding{};
  }
  [[nodiscard]] Services::Replace::VisualSimilarityContext
  buildVisualContext(const ReplaceSessionBinding &binding) const;

  void markRulesChangedInternal(SessionID session_id, SessionState &state,
                                const ReplaceSessionBinding &binding,
                                bool mark_dirty);
  void stepActivePlan(std::chrono::microseconds budget);
  void processActiveSessionFrame(SessionID session_id, SessionState &state,
                                 std::chrono::microseconds telemetry_budget);
  void finalizeApplyResult(SessionID session_id,
                           const Domain::Replace::ReplaceApplyResult &res,
                           bool cancelled, bool alert_already_posted);

  SessionResolver session_resolver_;
  ConfirmExecuteCallback on_confirm_execute_requested_;
  AutoMatchFeedbackCallback on_auto_match_feedback_;
  Core::UserFeedback::IFeedbackSink *feedback_sink_ = nullptr;
  Core::UserFeedback::IOperationRunner *operation_runner_ = nullptr;
  Core::ScopedOwner async_owner_;
  std::string initial_rules_load_error_;

  Services::Replace::ReplaceRulesStore rules_store_;
  Services::Replace::VisualSimilarityService visual_similarity_;
  Services::Replace::ReplacePlanCoordinator plan_coordinator_;
  std::filesystem::path visual_cache_dir_;
  bool enable_visual_disk_cache_ = true;

  Domain::Replace::OklabTuningParams default_oklab_tuning_{};
  bool default_strict_door_matching_ = false;

  std::unordered_map<SessionID, SessionState> sessions_;
  std::optional<SessionID> active_session_id_;
  uint64_t focus_request_epoch_ = 0ULL;
};

} // namespace Controllers
} // namespace MapEditor
