#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "Core/FlatHashMap.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Search/SearchTypes.h"

namespace MapEditor::Domain::Search {

/**
 * Active single-target canvas highlight pulse armed when the user clicks or
 * jumps to a search match. Transitions from an active pulse into a steady
 * golden contour while Search Results remains open, follows moved entities
 * via SearchResultLiveTracker, and dismisses on panel close, Esc, entity
 * removal, Search-triggered tile selection, jump-to-position, client unload,
 * or a new search.
 */
struct SearchCanvasPulseTarget {
  Position position{};
  uint64_t entity_instance_id = 0;
  uint32_t item_id = 0;
  SearchResultKind kind = SearchResultKind::GenericItem;
  uint64_t epoch = 0;
  bool active = false;
};

/**
 * Value-owned per-tab search state stored inside EditorSession.
 *
 * Isolates results, progress, live filter, sorting, selection, canvas pulse,
 * and map-edit staleness per open map tab without holding any raw pointers to
 * map entities or item definitions.
 */
struct SearchSessionState {
  SearchQuery last_query{};
  bool has_completed_query = false;
  std::vector<SearchResultGroup> groups;
  size_t total_matches = 0;
  uint64_t snapshot_mutation_epoch = 0;
  uint64_t results_version = 0;
  uint64_t live_revision = 0;
  std::string live_filter;
  FindItemSortKey sort_key = FindItemSortKey::Default;
  FindItemSortDir sort_dir = FindItemSortDir::Ascending;
  int32_t selected_group_idx = -1;
  int32_t selected_child_idx = -1;
  int32_t anchor_group_idx = -1;
  int32_t anchor_child_idx = -1;
  Core::FlatHashSet<uint64_t> selected_entries;
  SearchCanvasPulseTarget canvas_pulse_{};
  SearchProgress progress{};

  [[nodiscard]] static constexpr uint64_t
  packEntryKey(size_t group_idx, size_t entry_idx) noexcept {
    return (static_cast<uint64_t>(static_cast<uint32_t>(group_idx)) << 32) |
           static_cast<uint64_t>(static_cast<uint32_t>(entry_idx));
  }

  [[nodiscard]] bool isEntrySelected(size_t group_idx,
                                     size_t entry_idx) const noexcept {
    return selected_entries.contains(packEntryKey(group_idx, entry_idx));
  }

  [[nodiscard]] size_t selectedEntryCount() const noexcept {
    return selected_entries.size();
  }

  void clearEntrySelection() noexcept {
    selected_entries.clear();
    selected_group_idx = -1;
    selected_child_idx = -1;
    anchor_group_idx = -1;
    anchor_child_idx = -1;
  }

  void selectSingleEntry(size_t group_idx, size_t entry_idx) {
    selected_entries.clear();
    selected_entries.insert(packEntryKey(group_idx, entry_idx));
    selected_group_idx = static_cast<int32_t>(group_idx);
    selected_child_idx = static_cast<int32_t>(entry_idx);
    anchor_group_idx = selected_group_idx;
    anchor_child_idx = selected_child_idx;
  }

  void selectGroupHeader(size_t group_idx) noexcept {
    selected_entries.clear();
    selected_group_idx = static_cast<int32_t>(group_idx);
    selected_child_idx = -1;
    anchor_group_idx = selected_group_idx;
    anchor_child_idx = -1;
  }

  void armCanvasPulse(Position pos, uint64_t entity_instance_id,
                      uint32_t item_id,
                      SearchResultKind kind = SearchResultKind::GenericItem) noexcept {
    canvas_pulse_.position = pos;
    canvas_pulse_.entity_instance_id = entity_instance_id;
    canvas_pulse_.item_id = item_id;
    canvas_pulse_.kind = kind;
    ++canvas_pulse_.epoch;
    canvas_pulse_.active = true;
  }

  void dismissCanvasPulse() noexcept { canvas_pulse_.active = false; }

  [[nodiscard]] const SearchCanvasPulseTarget &canvasPulse() const noexcept {
    return canvas_pulse_;
  }

  /**
   * Clears stored result groups, selection, and active canvas pulse,
   * incrementing results_version so any cached projection invalidates
   * automatically. Preserves last_query and view preferences (live_filter,
   * sort_key, sort_dir).
   */
  void clearResults() noexcept {
    groups.clear();
    total_matches = 0;
    has_completed_query = false;
    snapshot_mutation_epoch = 0;
    clearEntrySelection();
    dismissCanvasPulse();
    live_revision = 0;
    ++results_version;
  }

  /**
   * Replaces stored results atomically from a completed scan snapshot.
   */
  void applyResults(std::vector<SearchResultGroup> new_groups,
                    uint64_t mutation_epoch) noexcept {
    groups = std::move(new_groups);
    total_matches = 0;
    for (const auto &group : groups) {
      total_matches += group.entries.size();
    }
    has_completed_query = true;
    snapshot_mutation_epoch = mutation_epoch;
    clearEntrySelection();
    dismissCanvasPulse();
    progress.active = false;
    live_revision = 0;
    ++results_version;
  }

  /**
   * Resets all per-tab search state (results, query, filter, sort, progress).
   */
  void reset() noexcept {
    last_query = SearchQuery{};
    live_filter.clear();
    sort_key = FindItemSortKey::Default;
    sort_dir = FindItemSortDir::Ascending;
    progress.reset();
    clearResults();
  }

  /**
   * Returns true when a completed result set predates the map's current
   * mutation epoch, indicating that Refresh should be highlighted.
   */
  [[nodiscard]] bool isStale(uint64_t current_epoch) const noexcept {
    return has_completed_query && current_epoch != snapshot_mutation_epoch;
  }

  [[nodiscard]] bool hasResults() const noexcept { return !groups.empty(); }

  [[nodiscard]] bool canRefresh() const noexcept {
    return !progress.active && !last_query.isEmpty();
  }
};

} // namespace MapEditor::Domain::Search
