#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "Core/FlatHashMap.h"
#include "Domain/Position.h"
#include "Domain/Search/SearchSessionState.h"
#include "Services/Search/SearchResultProjector.h"

namespace MapEditor::Services::Search {

/**
 * Packs a (group_idx, entry_idx) child identity into a 64-bit hash key
 * matching Domain::Search::SearchSessionState::selected_entries.
 */
[[nodiscard]] inline constexpr uint64_t
packEntryKey(size_t group_idx, size_t entry_idx) noexcept {
  return Domain::Search::SearchSessionState::packEntryKey(group_idx, entry_idx);
}

/**
 * Returns true if a search entry refers to a live map item instance whose
 * custom properties can be cleared by ItemPropertyClearService.
 */
[[nodiscard]] inline bool
canClearEntryProperties(const Domain::Search::SearchResultEntry &entry) noexcept {
  return !entry.is_removed && entry.item_id != 0 &&
         entry.entity_instance_id != 0 &&
         entry.kind != Domain::Search::SearchResultKind::Creature &&
         entry.kind != Domain::Search::SearchResultKind::MissingGround;
}

/**
 * Locates a child row matching (group_idx, entry_idx) inside a projected row
 * list. Returns std::nullopt if either index is negative or not visible.
 */
[[nodiscard]] inline std::optional<size_t>
findVisibleChildRow(std::span<const ProjectedResultRow> rows, int32_t group_idx,
                    int32_t entry_idx) noexcept {
  if (group_idx < 0 || entry_idx < 0) {
    return std::nullopt;
  }
  const size_t gi = static_cast<size_t>(group_idx);
  const size_t ei = static_cast<size_t>(entry_idx);
  for (size_t i = 0; i < rows.size(); ++i) {
    const ProjectedResultRow &row = rows[i];
    if (row.kind != ProjectedRowKind::GroupHeader && row.group_index == gi &&
        row.entry_index == ei) {
      return i;
    }
  }
  return std::nullopt;
}

/**
 * Selects (or unions, when additive == true) all visible child rows between
 * the current anchor row and target_row_idx inclusive, skipping group headers.
 * Preserves an existing visible anchor; initializes anchor if absent/hidden.
 */
inline void selectVisibleRange(Domain::Search::SearchSessionState &state,
                               std::span<const ProjectedResultRow> rows,
                               size_t target_row_idx, bool additive) {
  if (target_row_idx >= rows.size() ||
      rows[target_row_idx].kind == ProjectedRowKind::GroupHeader) {
    return;
  }

  std::optional<size_t> anchor_row =
      findVisibleChildRow(rows, state.anchor_group_idx, state.anchor_child_idx);
  if (!anchor_row.has_value()) {
    anchor_row = findVisibleChildRow(rows, state.selected_group_idx,
                                     state.selected_child_idx);
    if (anchor_row.has_value()) {
      const ProjectedResultRow &fallback = rows[*anchor_row];
      state.anchor_group_idx = static_cast<int32_t>(fallback.group_index);
      state.anchor_child_idx = static_cast<int32_t>(fallback.entry_index);
    } else {
      anchor_row = target_row_idx;
      const ProjectedResultRow &target = rows[target_row_idx];
      state.anchor_group_idx = static_cast<int32_t>(target.group_index);
      state.anchor_child_idx = static_cast<int32_t>(target.entry_index);
    }
  }

  const auto [lo, hi] = std::minmax(*anchor_row, target_row_idx);
  if (!additive) {
    state.selected_entries.clear();
  }
  for (size_t i = lo; i <= hi; ++i) {
    if (rows[i].kind != ProjectedRowKind::GroupHeader) {
      state.selected_entries.insert(
          packEntryKey(rows[i].group_index, rows[i].entry_index));
    }
  }

  const ProjectedResultRow &target = rows[target_row_idx];
  state.selected_group_idx = static_cast<int32_t>(target.group_index);
  state.selected_child_idx = static_cast<int32_t>(target.entry_index);
}

/**
 * Applies standard file-explorer / IDE multi-select semantics to a left-click
 * on a visible child row:
 * - Plain click: replace selection with clicked row + set anchor.
 * - Ctrl+Click: toggle clicked row membership + update anchor without clearing
 *   other selected rows.
 * - Shift+Click: replace selection with contiguous visible child range between
 *   anchor and clicked row (skipping group headers), preserving anchor.
 * - Ctrl+Shift+Click: union that contiguous visible child range into existing
 *   selection, preserving anchor.
 */
inline void applyChildClick(Domain::Search::SearchSessionState &state,
                            std::span<const ProjectedResultRow> rows,
                            size_t clicked_row_idx, bool ctrl_held,
                            bool shift_held) {
  if (clicked_row_idx >= rows.size() ||
      rows[clicked_row_idx].kind == ProjectedRowKind::GroupHeader) {
    return;
  }

  const ProjectedResultRow &row = rows[clicked_row_idx];
  if (!ctrl_held && !shift_held) {
    state.selectSingleEntry(row.group_index, row.entry_index);
    return;
  }

  if (ctrl_held && !shift_held) {
    const uint64_t key = packEntryKey(row.group_index, row.entry_index);
    if (!state.selected_entries.erase(key)) {
      state.selected_entries.insert(key);
    }
    state.selected_group_idx = static_cast<int32_t>(row.group_index);
    state.selected_child_idx = static_cast<int32_t>(row.entry_index);
    state.anchor_group_idx = state.selected_group_idx;
    state.anchor_child_idx = state.selected_child_idx;
    return;
  }

  selectVisibleRange(state, rows, clicked_row_idx, ctrl_held);
}

/**
 * Selects every visible child row in rows (Ctrl+A), skipping group headers.
 * Replaces any hidden/filtered-out entries so selection matches visible rows.
 * Returns the number of visible child rows selected.
 */
inline size_t selectAllVisibleChildren(
    Domain::Search::SearchSessionState &state,
    std::span<const ProjectedResultRow> rows) {
  state.selected_entries.clear();
  size_t count = 0;
  std::optional<size_t> first_child_row;
  bool focus_is_visible_child = false;
  bool anchor_is_visible_child = false;

  for (size_t i = 0; i < rows.size(); ++i) {
    const ProjectedResultRow &row = rows[i];
    if (row.kind == ProjectedRowKind::GroupHeader) {
      continue;
    }
    if (!first_child_row.has_value()) {
      first_child_row = i;
    }
    state.selected_entries.insert(packEntryKey(row.group_index, row.entry_index));
    ++count;

    const int32_t gi = static_cast<int32_t>(row.group_index);
    const int32_t ei = static_cast<int32_t>(row.entry_index);
    if (state.selected_group_idx == gi && state.selected_child_idx == ei) {
      focus_is_visible_child = true;
    }
    if (state.anchor_group_idx == gi && state.anchor_child_idx == ei) {
      anchor_is_visible_child = true;
    }
  }

  if (first_child_row.has_value()) {
    const ProjectedResultRow &first = rows[*first_child_row];
    if (!focus_is_visible_child) {
      state.selected_group_idx = static_cast<int32_t>(first.group_index);
      state.selected_child_idx = static_cast<int32_t>(first.entry_index);
    }
    if (!anchor_is_visible_child) {
      state.anchor_group_idx = static_cast<int32_t>(first.group_index);
      state.anchor_child_idx = static_cast<int32_t>(first.entry_index);
    }
  } else {
    state.selected_group_idx = -1;
    state.selected_child_idx = -1;
    state.anchor_group_idx = -1;
    state.anchor_child_idx = -1;
  }

  return count;
}

/**
 * Applies right-click selection behavior on a child entry:
 * - If the clicked entry is already part of a multi-selection (> 1 entry),
 *   preserves the multi-selection.
 * - Otherwise collapses selection to that single entry.
 */
inline void applyRightClickSelection(Domain::Search::SearchSessionState &state,
                                     size_t group_idx, size_t entry_idx) {
  if (state.selected_entries.size() > 1u &&
      state.isEntrySelected(group_idx, entry_idx)) {
    return;
  }
  state.selectSingleEntry(group_idx, entry_idx);
}

/**
 * Counts how many currently visible child rows in rows are selected.
 * O(1) when state.selected_entries is empty.
 */
[[nodiscard]] inline size_t
countVisibleSelectedEntries(const Domain::Search::SearchSessionState &state,
                            std::span<const ProjectedResultRow> rows) noexcept {
  if (state.selected_entries.empty()) {
    return 0u;
  }
  size_t count = 0;
  for (const ProjectedResultRow &row : rows) {
    if (row.kind != ProjectedRowKind::GroupHeader &&
        state.isEntrySelected(row.group_index, row.entry_index)) {
      ++count;
    }
  }
  return count;
}

/**
 * Collects deduplicated tile positions for all currently visible selected
 * child rows in visual display order.
 */
inline void collectSelectedPositions(
    const Domain::Search::SearchSessionState &state,
    std::span<const ProjectedResultRow> rows,
    std::vector<Domain::Position> &out_positions) {
  out_positions.clear();
  if (state.selected_entries.empty() || rows.empty() || state.groups.empty()) {
    return;
  }

  Core::FlatHashSet<uint64_t> seen;
  seen.reserve(state.selected_entries.size());
  out_positions.reserve(state.selected_entries.size());

  for (const ProjectedResultRow &row : rows) {
    if (row.kind == ProjectedRowKind::GroupHeader ||
        !state.isEntrySelected(row.group_index, row.entry_index)) {
      continue;
    }
    if (row.group_index >= state.groups.size()) {
      continue;
    }
    const auto &entries = state.groups[row.group_index].entries;
    if (row.entry_index >= entries.size()) {
      continue;
    }
    const Domain::Position &pos = entries[row.entry_index].position;
    if (seen.insert(pos.pack())) {
      out_positions.push_back(pos);
    }
  }
}

/**
 * Collects deduplicated clearable (position, entity_instance_id) item targets
 * for all currently visible selected child rows in visual display order,
 * excluding creatures, synthetic MissingGround entries, and zero-ID entries.
 */
inline void collectSelectedClearTargets(
    const Domain::Search::SearchSessionState &state,
    std::span<const ProjectedResultRow> rows,
    std::vector<std::pair<Domain::Position, uint64_t>> &out_targets) {
  out_targets.clear();
  if (state.selected_entries.empty() || rows.empty() || state.groups.empty()) {
    return;
  }

  Core::FlatHashSet<uint64_t> seen_ids;
  seen_ids.reserve(state.selected_entries.size());
  out_targets.reserve(state.selected_entries.size());

  for (const ProjectedResultRow &row : rows) {
    if (row.kind == ProjectedRowKind::GroupHeader ||
        !state.isEntrySelected(row.group_index, row.entry_index)) {
      continue;
    }
    if (row.group_index >= state.groups.size()) {
      continue;
    }
    const auto &entries = state.groups[row.group_index].entries;
    if (row.entry_index >= entries.size()) {
      continue;
    }
    const Domain::Search::SearchResultEntry &entry = entries[row.entry_index];
    if (canClearEntryProperties(entry) &&
        seen_ids.insert(entry.entity_instance_id)) {
      out_targets.emplace_back(entry.position, entry.entity_instance_id);
    }
  }
}

} // namespace MapEditor::Services::Search
