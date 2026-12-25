#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Domain/Search/SearchSessionState.h"

namespace MapEditor::Domain {
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Search {

/**
 * Visual row kind emitted by SearchResultProjector for SearchResultsPanel.
 */
enum class ProjectedRowKind : uint8_t {
  GroupHeader = 0,
  NormalChild,
  ContainerChild,
};

/**
 * One virtualized row with precomputed cumulative vertical offset and height.
 */
struct ProjectedResultRow {
  ProjectedRowKind kind = ProjectedRowKind::GroupHeader;
  size_t group_index = 0;
  size_t entry_index = 0;
  size_t display_number = 0;
  float y_offset = 0.0f;
  float height = 0.0f;
};

/**
 * Lightweight (group_index, entry_index) reference for every entry matching
 * the active live filter (independent of group expand/collapse state).
 */
struct FilteredEntryRef {
  size_t group_index = 0;
  size_t entry_index = 0;
};

/**
 * Pre-analyzed lowercase live filter for SearchResultProjector that skips
 * expensive numeric/position formatting when no digits or keywords apply.
 */
struct CompiledLiveFilter {
  std::string lower_text;
  std::optional<uint32_t> exact_number;
  bool has_digit = false;
  bool all_digits = false;
  bool can_match_position = false;
  bool can_match_dest = false;

  [[nodiscard]] bool empty() const noexcept { return lower_text.empty(); }
};

/**
 * Configurable row heights (defaulting to exact RME Redux search_card_metrics.h
 * values) so UI layers can pass DPI/font-scaled metrics if desired.
 */
struct RowHeights {
  float group_header = 38.0f;
  float normal_child = 44.0f;
  float container_child = 74.0f;
  float card_spacing = 4.0f;
  float padding = 4.0f;

  [[nodiscard]] constexpr bool
  operator==(const RowHeights &) const noexcept = default;
};

/**
 * Aggregated group/match totals and content height for the current projection.
 */
struct ProjectionMetrics {
  size_t filtered_groups = 0;
  size_t filtered_matches = 0;
  size_t total_groups = 0;
  size_t total_matches = 0;
  float total_height = 0.0f;
};

/**
 * Pure, cached projection of Domain::Search::SearchSessionState into a flat,
 * virtualizable list of variable-height rows for SearchResultsPanel.
 *
 * Reuses internal buffers across frames so unchanged inputs incur zero heap
 * allocations. Preserves manual SearchResultGroup::expanded state when a live
 * filter is applied and later cleared.
 */
class SearchResultProjector {
public:
  static constexpr size_t kAutoExpandHeaderLimit = 100;

  SearchResultProjector() = default;
  ~SearchResultProjector() = default;

  /**
   * Pre-compiles a raw live_filter string for repeated group/entry evaluation.
   */
  [[nodiscard]] static CompiledLiveFilter
  compileLiveFilter(std::string_view raw_filter);

  [[nodiscard]] static bool
  matchesGroupHeader(const Domain::Search::SearchResultGroup &group,
                     const CompiledLiveFilter &filter) noexcept;

  [[nodiscard]] static bool
  matchesEntry(const Domain::Search::SearchResultEntry &entry,
               const Domain::ItemDefinitionStore *item_store,
               const CompiledLiveFilter &filter);

  /**
   * Updates the projected row list and metrics if any input (session pointer,
   * results version, manual expanded flags, filter, sort, item store, or row
   * heights) changed since the last call.
   */
  void project(const Domain::Search::SearchSessionState &state,
               const Domain::ItemDefinitionStore *item_store,
               const RowHeights &heights = {});

  /**
   * Forces a rebuild on the next project() call and clears cached filter
   * expansion overrides.
   */
  void invalidate() noexcept;

  /**
   * Returns the first row index whose bottom edge (y_offset + height) exceeds
   * scroll_y in O(log N) via std::lower_bound, or rows().size() if scrolled
   * past all rows.
   */
  [[nodiscard]] size_t findFirstVisibleRow(float scroll_y) const noexcept;

  /**
   * Hit-tests content_y against the projected rows in O(log N).
   */
  [[nodiscard]] std::optional<size_t>
  findRowAtY(float content_y) const noexcept;

  /**
   * Locates the projected row matching (group_index, entry_index), where
   * entry_index < 0 identifies the GroupHeader row.
   */
  [[nodiscard]] std::optional<size_t>
  findRowForSelection(int32_t group_index, int32_t entry_index) const noexcept;

  /**
   * Returns the effective expanded state of group_index for the current state
   * (honoring auto-expand & filter-local overrides while a filter is active,
   * and SearchResultGroup::expanded when unfiltered).
   */
  [[nodiscard]] bool
  isGroupExpanded(const Domain::Search::SearchSessionState &state,
                  size_t group_index) const noexcept;

  /**
   * Returns how many entries in group_index pass the current live filter
   * (equals group.entries.size() when unfiltered or matched by header).
   */
  [[nodiscard]] size_t
  filteredMatchCountForGroup(size_t group_index) const noexcept;

  /**
   * Toggles expansion for group_index. Mutates state.groups[group_index] only
   * when live_filter is empty; while filtered, stores a filter-local override
   * so clearing the filter restores manual expanded state.
   */
  void toggleGroupExpanded(Domain::Search::SearchSessionState &state,
                           size_t group_index);

  void setGroupExpanded(Domain::Search::SearchSessionState &state,
                        size_t group_index, bool expanded);

  void expandAll(Domain::Search::SearchSessionState &state);
  void collapseAll(Domain::Search::SearchSessionState &state);

  [[nodiscard]] const std::vector<ProjectedResultRow> &rows() const noexcept {
    return rows_;
  }

  [[nodiscard]] std::span<const FilteredEntryRef>
  filteredEntries() const noexcept {
    return filtered_entries_;
  }

  [[nodiscard]] const ProjectionMetrics &metrics() const noexcept {
    return metrics_;
  }

  [[nodiscard]] size_t filteredGroups() const noexcept {
    return metrics_.filtered_groups;
  }
  [[nodiscard]] size_t filteredMatches() const noexcept {
    return metrics_.filtered_matches;
  }
  [[nodiscard]] size_t totalGroups() const noexcept {
    return metrics_.total_groups;
  }
  [[nodiscard]] size_t totalMatches() const noexcept {
    return metrics_.total_matches;
  }
  [[nodiscard]] float totalHeight() const noexcept {
    return metrics_.total_height;
  }
  [[nodiscard]] bool isFilterActive() const noexcept {
    return !compiled_filter_.empty();
  }

private:
  enum class FilterExpandOverride : uint8_t {
    Auto = 0,
    Collapsed,
    Expanded,
  };

  void syncFilterOverrides(const Domain::Search::SearchSessionState &state);
  [[nodiscard]] bool
  resolveGroupExpanded(const Domain::Search::SearchSessionState &state,
                       size_t group_index, bool filter_active,
                       bool auto_expanded) const noexcept;
  void rebuildProjection(const Domain::Search::SearchSessionState &state,
                         const Domain::ItemDefinitionStore *item_store,
                         const RowHeights &heights);

  // Cache identity keys (never dereferenced outside project())
  const Domain::Search::SearchSessionState *cached_state_ptr_ = nullptr;
  const Domain::ItemDefinitionStore *cached_item_store_ = nullptr;
  uint64_t cached_results_version_ = 0;
  uint64_t cached_live_revision_ = 0;
  size_t cached_group_count_ = 0;
  size_t cached_total_matches_ = 0;
  std::string cached_live_filter_;
  Domain::Search::FindItemSortKey cached_sort_key_ =
      Domain::Search::FindItemSortKey::Default;
  Domain::Search::FindItemSortDir cached_sort_dir_ =
      Domain::Search::FindItemSortDir::Ascending;
  RowHeights cached_heights_{};
  bool cache_valid_ = false;
  bool dirty_ = true;

  // Filter-local expand overrides (cleared when filter or results change)
  const Domain::Search::SearchSessionState *override_state_ptr_ = nullptr;
  uint64_t override_results_version_ = 0;
  std::string override_filter_text_;
  std::vector<FilterExpandOverride> filter_expand_overrides_;

  // Reusable projection buffers
  CompiledLiveFilter compiled_filter_{};
  std::vector<uint8_t> cached_manual_expanded_;
  std::vector<uint8_t> group_effective_expanded_;
  std::vector<size_t> group_filtered_counts_;
  std::vector<size_t> sorted_group_indices_;
  std::vector<size_t> matching_entries_scratch_;
  std::vector<FilteredEntryRef> filtered_entries_;
  std::vector<ProjectedResultRow> rows_;
  ProjectionMetrics metrics_{};
};

} // namespace MapEditor::Services::Search
