#pragma once

#include "Core/BrushId.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/RuleModel.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
class ItemDefinitionStore;
} // namespace Domain

namespace Services {

namespace Selection {
class SelectionService;
} // namespace Selection

namespace Replace {

class VisualSimilarityService;
struct VisualSimilarityContext;

struct SmartSuggestionsCache {
  uint16_t source_item_id = 0u;
  std::vector<Domain::Replace::SimilarItemMatch> oklab_hybrid;
  size_t last_rerank_gate_count = 0u;
  bool populated = false;

  void clear() noexcept {
    source_item_id = 0u;
    oklab_hybrid.clear();
    last_rerank_gate_count = 0u;
    populated = false;
  }
};

struct TelemetryCacheKey {
  uint64_t rules_revision = 0;
  uint64_t map_revision = 0;
  uint64_t map_mutation_epoch = 0;
  Domain::Replace::ReplaceScope scope = Domain::Replace::ReplaceScope::Viewport;
  uint64_t selection_epoch = 0;
  Domain::Replace::ViewportRegion viewport{};
  bool valid = false;

  [[nodiscard]] bool operator==(const TelemetryCacheKey &) const = default;
};

struct PreviewCacheKey {
  uint64_t rules_revision = 0;
  uint64_t map_revision = 0;
  uint64_t map_mutation_epoch = 0;
  Domain::Replace::ReplaceScope scope = Domain::Replace::ReplaceScope::Viewport;
  uint64_t preview_seed = 0;
  uint64_t selection_epoch = 0;
  Domain::Replace::ViewportRegion viewport{};
  bool valid = false;

  [[nodiscard]] bool operator==(const PreviewCacheKey &) const = default;
};

struct ReplaceCacheInvalidation {
  bool clear_suggestions = false;
  bool reset_diag = false;
  bool dirty_items = false;
  bool clear_scope = false;
};

/**
 * Per-tab replace state and scope/cache invalidation helpers.
 * Owned by ReplaceController keyed by SessionID.
 */
struct ReplaceSessionState {
  RuleModel rule_model;
  Domain::Replace::ReplaceScope scope = Domain::Replace::ReplaceScope::Viewport;
  bool scope_initialized = false;
  std::string active_rule_set_name;
  bool rules_dirty = false;
  bool rules_just_saved = false;
  bool window_open = false;
  uint16_t selected_suggestion_item_id = 0u;
  std::vector<uint16_t> viewport_items;
  std::vector<Core::BrushId> viewport_brushes;
  std::vector<uint16_t> selection_items;
  std::vector<Core::BrushId> selection_brushes;
  bool viewport_items_loaded = false;
  bool selection_items_dirty = true;
  uint64_t viewport_brush_epoch = 0ULL;
  uint64_t selection_brush_epoch = 0ULL;
  uint64_t viewport_items_epoch = 0ULL;
  uint64_t selection_items_epoch = 0ULL;

  SmartSuggestionsCache suggestions;
  Domain::Replace::OklabTuningParams oklab_tuning{};

  std::vector<Domain::Replace::RuleRowTelemetry> row_telemetry;

  bool live_preview_enabled = false;
  bool preview_hold_before = false;
  uint64_t preview_seed = 0ULL;
  Domain::Replace::ReplacePreviewSnapshot preview_snapshot;

  bool post_borderize = false;
  Domain::Replace::AutoMatchOptions auto_match_options{};

  // Inline dialog status/warning/error banner state
  bool banner_visible = false;
  Core::UserFeedback::Severity banner_severity =
      Core::UserFeedback::Severity::Info;
  std::string banner_message;

  void setBanner(Core::UserFeedback::Severity sev, std::string msg) {
    banner_severity = sev;
    banner_message = std::move(msg);
    banner_visible = !banner_message.empty();
  }
  void clearBanner() noexcept {
    banner_visible = false;
    banner_message.clear();
  }

  uint64_t selection_epoch = 0ULL;
  uint64_t observed_rules_revision = 0ULL;
  const Domain::ItemDefinitionStore *diag_item_store = nullptr;
  uint64_t diag_catalog_epoch = 0ULL;
  bool dry_run_dirty = true;
  std::chrono::steady_clock::time_point dry_run_dirty_since{};
  TelemetryCacheKey telemetry_cache_key{};
  TelemetryCacheKey pending_telemetry_key{};
  PreviewCacheKey preview_cache_key{};

  void invalidateCaches(const ReplaceCacheInvalidation &opts = {});
  void resetForClientChange();

  void initializeScopeForOpen(bool selection_only, bool has_selection) noexcept;
  void populateRulesFromSelection(
      const Domain::ChunkedMap *map,
      const Services::Selection::SelectionService *selection,
      const Brushes::BrushRegistry *brush_registry);

  void setLivePreview(bool enabled);
  uint64_t rerollPreviewSeed();
  [[nodiscard]] bool syncBackgroundSuggestions(
      VisualSimilarityService &visual_similarity,
      const VisualSimilarityContext &vctx);
  void refreshSuggestions(VisualSimilarityService &visual_similarity,
                          const VisualSimilarityContext &vctx);

  void markSavedRuleSet(std::string_view name);
  void applyLoadedRuleSet(std::string_view name,
                          std::vector<Domain::Replace::RuleGroup> rules);
  void onRuleSetRenamed(std::string_view old_name, std::string_view new_name);
  void onRuleSetDeleted(std::string_view name);

  void collectSelection(const Domain::ChunkedMap *map,
                        const Services::Selection::SelectionService *selection,
                        const Brushes::BrushRegistry *brush_registry);
  void collectViewport(
      const Domain::ChunkedMap *map,
      const std::function<Domain::Replace::ViewportRegion()>
          &build_viewport_region,
      const Brushes::BrushRegistry *brush_registry);
  void syncScopeCachesIfStale(
      const Domain::ChunkedMap *map,
      const Services::Selection::SelectionService *selection,
      const Brushes::BrushRegistry *brush_registry,
      const std::function<Domain::Replace::ViewportRegion()>
          &build_viewport_region,
      bool load_viewport_if_unloaded);

  [[nodiscard]] bool hasCompleteRule() const noexcept;
  [[nodiscard]] std::optional<std::vector<int32_t>> extractBrushWeightsForRow(
      size_t row, const Domain::ItemDefinitionStore *item_store,
      const Brushes::BrushRegistry *brush_registry) const;
  void onSelectionChanged() noexcept;
  [[nodiscard]] TelemetryCacheKey
  makeTelemetryKey(uint64_t map_revision, uint64_t map_mutation_epoch,
                   const Domain::Replace::ViewportRegion &vp) const;
  [[nodiscard]] PreviewCacheKey
  makePreviewKey(uint64_t map_revision, uint64_t map_mutation_epoch,
                 const Domain::Replace::ViewportRegion &vp) const;
};

} // namespace Replace
} // namespace Services
} // namespace MapEditor
