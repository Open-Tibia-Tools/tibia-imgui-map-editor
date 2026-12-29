#include "Services/Replace/ReplaceSessionState.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Services/Replace/BrushAutoMatcher.h"
#include "Services/Replace/MapItemCollector.h"
#include "Services/Replace/ReplacePlanService.h"
#include "Services/Replace/VisualSimilarityService.h"
#include "Services/Selection/SelectionService.h"

#include <algorithm>
#include <utility>

namespace MapEditor::Services::Replace {

using namespace Domain::Replace;

namespace {

[[nodiscard]] uint64_t
namedBrushEpochOf(const Brushes::BrushRegistry *registry) noexcept {
  return registry ? registry->getNamedBrushEpoch() : 0ULL;
}

} // namespace

void ReplaceSessionState::invalidateCaches(
    const ReplaceCacheInvalidation &opts) {
  if (opts.clear_suggestions) {
    suggestions.clear();
  }
  preview_snapshot = {};
  preview_cache_key.valid = false;
  telemetry_cache_key.valid = false;
  pending_telemetry_key.valid = false;
  dry_run_dirty = true;
  dry_run_dirty_since = std::chrono::steady_clock::now();
  if (opts.reset_diag) {
    diag_item_store = nullptr;
    diag_catalog_epoch = 0ULL;
  }
  if (opts.dirty_items) {
    viewport_items_loaded = false;
    selection_items_dirty = true;
  }
  if (opts.clear_scope) {
    viewport_items.clear();
    viewport_brushes.clear();
    viewport_brush_epoch = 0ULL;
    ++viewport_items_epoch;
    selection_items.clear();
    selection_brushes.clear();
    selection_brush_epoch = 0ULL;
    ++selection_items_epoch;
  }
}

void ReplaceSessionState::resetForClientChange() {
  row_telemetry.clear();
  selected_suggestion_item_id = 0u;
  invalidateCaches({.clear_suggestions = true,
                    .reset_diag = true,
                    .dirty_items = true,
                    .clear_scope = true});
}

void ReplaceSessionState::initializeScopeForOpen(bool selection_only,
                                                 bool has_selection) noexcept {
  if (selection_only) {
    scope = ReplaceScope::Selection;
    scope_initialized = true;
  } else if (!scope_initialized) {
    scope = has_selection ? ReplaceScope::Selection : ReplaceScope::Viewport;
    scope_initialized = true;
  }
}

void ReplaceSessionState::populateRulesFromSelection(
    const Domain::ChunkedMap *map,
    const Services::Selection::SelectionService *selection,
    const Brushes::BrushRegistry *brush_registry) {
  collectSelection(map, selection, brush_registry);

  std::vector<RuleGroup> initial_rules;
  initial_rules.reserve(selection_items.size());
  for (const uint16_t id : selection_items) {
    if (id != 0u) {
      initial_rules.push_back(RuleGroup{.sources = {id}});
    }
  }
  rule_model.setRules(std::move(initial_rules));
  scope = ReplaceScope::Selection;
  scope_initialized = true;

  // Clear active rule set name before UI refresh so selection-seeded rules
  // are never attributed to a previously loaded preset.
  active_rule_set_name.clear();
  rules_dirty = !rule_model.getRules().empty();
  rules_just_saved = false;
}

void ReplaceSessionState::setLivePreview(bool enabled) {
  if (live_preview_enabled == enabled) {
    return;
  }
  live_preview_enabled = enabled;
  preview_cache_key.valid = false;
  if (enabled) {
    if (preview_seed == 0ULL) {
      preview_seed = generateNonZeroSeed();
    }
  } else {
    preview_hold_before = false;
    preview_snapshot = {};
  }
}

uint64_t ReplaceSessionState::rerollPreviewSeed() {
  preview_seed = generateNonZeroSeed(preview_seed);
  preview_cache_key.valid = false;
  return preview_seed;
}

bool ReplaceSessionState::syncBackgroundSuggestions(
    VisualSimilarityService &visual_similarity,
    const VisualSimilarityContext &vctx) {
  if (!visual_similarity.isIndexed(vctx) &&
      !visual_similarity.isBackgroundIndexing()) {
    (void)visual_similarity.startBackgroundIndexing(vctx);
  }
  if (visual_similarity.isIndexed(vctx) && selected_suggestion_item_id != 0u &&
      (!suggestions.populated ||
       suggestions.source_item_id != selected_suggestion_item_id)) {
    refreshSuggestions(visual_similarity, vctx);
    return true;
  }
  return false;
}

void ReplaceSessionState::refreshSuggestions(
    VisualSimilarityService &visual_similarity,
    const VisualSimilarityContext &vctx) {
  if (selected_suggestion_item_id == 0u || vctx.item_store == nullptr ||
      !visual_similarity.isIndexed(vctx)) {
    suggestions.clear();
    return;
  }
  suggestions.oklab_hybrid = visual_similarity.findSimilar(
      vctx,
      {
          .item_id = selected_suggestion_item_id,
          .max_results = kDefaultSimilarLimit,
          .filter_mode = oklab_tuning.hard_filter,
          .oklab_tuning = oklab_tuning,
      });
  suggestions.last_rerank_gate_count =
      visual_similarity.getLastRerankGateCount();
  suggestions.source_item_id = selected_suggestion_item_id;
  suggestions.populated = true;
}

void ReplaceSessionState::markSavedRuleSet(std::string_view name) {
  active_rule_set_name = std::string(name);
  rules_dirty = false;
  rules_just_saved = true;
}

void ReplaceSessionState::applyLoadedRuleSet(std::string_view name,
                                             std::vector<RuleGroup> rules) {
  rule_model.setRules(std::move(rules));
  active_rule_set_name = std::string(name);
  rules_dirty = false;
  rules_just_saved = false;
}

void ReplaceSessionState::onRuleSetRenamed(std::string_view old_name,
                                           std::string_view new_name) {
  if (active_rule_set_name == old_name) {
    active_rule_set_name = std::string(new_name);
  }
}

void ReplaceSessionState::onRuleSetDeleted(std::string_view name) {
  if (active_rule_set_name == name) {
    active_rule_set_name.clear();
    rules_just_saved = false;
    rules_dirty = !rule_model.getRules().empty();
  }
}

void ReplaceSessionState::collectSelection(
    const Domain::ChunkedMap *map,
    const Services::Selection::SelectionService *selection,
    const Brushes::BrushRegistry *brush_registry) {
  if (map && selection) {
    auto data = MapItemCollector::collectSelectionScope(*map, *selection,
                                                        brush_registry);
    selection_items = std::move(data.item_ids);
    selection_brushes = std::move(data.brush_ids);
  } else {
    selection_items.clear();
    selection_brushes.clear();
  }
  selection_brush_epoch = namedBrushEpochOf(brush_registry);
  selection_items_dirty = false;
  ++selection_items_epoch;
}

void ReplaceSessionState::collectViewport(
    const Domain::ChunkedMap *map,
    const std::function<ViewportRegion()> &build_viewport_region,
    const Brushes::BrushRegistry *brush_registry) {
  if (map && build_viewport_region) {
    auto data = MapItemCollector::collectViewportScope(
        *map, build_viewport_region(), brush_registry);
    viewport_items = std::move(data.item_ids);
    viewport_brushes = std::move(data.brush_ids);
  } else {
    viewport_items.clear();
    viewport_brushes.clear();
  }
  viewport_brush_epoch = namedBrushEpochOf(brush_registry);
  viewport_items_loaded = true;
  ++viewport_items_epoch;
}

void ReplaceSessionState::syncScopeCachesIfStale(
    const Domain::ChunkedMap *map,
    const Services::Selection::SelectionService *selection,
    const Brushes::BrushRegistry *brush_registry,
    const std::function<ViewportRegion()> &build_viewport_region,
    bool load_viewport_if_unloaded) {
  const uint64_t brush_epoch = namedBrushEpochOf(brush_registry);
  if (build_viewport_region &&
      ((load_viewport_if_unloaded && !viewport_items_loaded) ||
       (viewport_items_loaded && viewport_brush_epoch != brush_epoch))) {
    collectViewport(map, build_viewport_region, brush_registry);
  }
  if (selection &&
      (selection_items_dirty || selection_brush_epoch != brush_epoch)) {
    collectSelection(map, selection, brush_registry);
  }
}

bool ReplaceSessionState::hasCompleteRule() const noexcept {
  for (const RuleGroup &group : rule_model.getRules()) {
    const bool has_source =
        std::any_of(group.sources.begin(), group.sources.end(),
                    [](uint16_t id) noexcept { return id != 0u; });
    if (has_source && (group.remove || !group.targets.empty())) {
      return true;
    }
  }
  return false;
}

std::optional<std::vector<int32_t>>
ReplaceSessionState::extractBrushWeightsForRow(
    size_t row, const Domain::ItemDefinitionStore *item_store,
    const Brushes::BrushRegistry *brush_registry) const {
  const RuleGroup *rule = rule_model.getRule(row);
  if (!rule || rule->targets.empty()) {
    return std::nullopt;
  }
  std::vector<uint16_t> ids;
  ids.reserve(rule->targets.size());
  for (const auto &target : rule->targets) {
    ids.push_back(target.id);
  }
  return BrushAutoMatcher::extractBrushWeightsForTargets(
      ids, {.item_store = item_store, .brush_registry = brush_registry});
}

void ReplaceSessionState::onSelectionChanged() noexcept {
  ++selection_epoch;
  selection_items_dirty = true;
  if (scope == ReplaceScope::Selection) {
    invalidateCaches({});
  }
}

TelemetryCacheKey ReplaceSessionState::makeTelemetryKey(
    uint64_t map_revision, uint64_t map_mutation_epoch,
    const ViewportRegion &vp) const {
  return {
      .rules_revision = rule_model.getRevision(),
      .map_revision = map_revision,
      .map_mutation_epoch = map_mutation_epoch,
      .scope = scope,
      .selection_epoch = selection_epoch,
      .viewport = (scope == ReplaceScope::Viewport) ? vp : ViewportRegion{},
      .valid = true,
  };
}

PreviewCacheKey ReplaceSessionState::makePreviewKey(
    uint64_t map_revision, uint64_t map_mutation_epoch,
    const ViewportRegion &vp) const {
  return {
      .rules_revision = rule_model.getRevision(),
      .map_revision = map_revision,
      .map_mutation_epoch = map_mutation_epoch,
      .scope = scope,
      .preview_seed = preview_seed,
      .selection_epoch = selection_epoch,
      .viewport = vp,
      .valid = true,
  };
}

} // namespace MapEditor::Services::Replace
