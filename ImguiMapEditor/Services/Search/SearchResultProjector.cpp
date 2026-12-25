#include "Services/Search/SearchResultProjector.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <string_view>

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Utils/AsciiStringUtils.h"

namespace MapEditor::Services::Search {

namespace {

using Domain::Search::FindItemSortDir;
using Domain::Search::FindItemSortKey;
using Domain::Search::SearchResultEntry;
using Domain::Search::SearchResultGroup;
using Domain::Search::SearchResultKind;
using Domain::Search::SearchSessionState;

[[nodiscard]] constexpr bool isAsciiDigit(char ch) noexcept {
  return ch >= '0' && ch <= '9';
}

[[nodiscard]] std::optional<uint32_t>
parseUnsigned32(std::string_view text) noexcept {
  if (text.empty()) {
    return std::nullopt;
  }
  uint32_t value = 0;
  const char *begin = text.data();
  const char *end = begin + text.size();
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  return (ec == std::errc{} && ptr == end) ? std::optional<uint32_t>{value}
                                           : std::nullopt;
}

[[nodiscard]] bool uintContainsNeedle(uint32_t value,
                                      std::string_view needle) noexcept {
  std::array<char, 16> buf{};
  const auto [ptr, ec] =
      std::to_chars(buf.data(), buf.data() + buf.size(), value);
  if (ec != std::errc{}) {
    return false;
  }
  const std::string_view sv(buf.data(), static_cast<size_t>(ptr - buf.data()));
  return sv.find(needle) != std::string_view::npos;
}

[[nodiscard]] bool matchesPosition(const Domain::Position &pos,
                                   const CompiledLiveFilter &filter) {
  if (!filter.can_match_position) {
    return false;
  }
  const std::string_view needle = filter.lower_text;
  if (!filter.has_digit) {
    return needle != "-" || pos.x < 0 || pos.y < 0 || pos.z < 0;
  }
  std::array<char, 64> buf{};
  const auto check = [&](const char *out_end) noexcept {
    const std::string_view sv(buf.data(),
                              static_cast<size_t>(out_end - buf.data()));
    return sv.find(needle) != std::string_view::npos;
  };
  if (check(std::format_to_n(buf.data(), buf.size(), "position: [{}, {}, {}]",
                             pos.x, pos.y, pos.z)
                .out)) {
    return true;
  }
  if (check(std::format_to_n(buf.data(), buf.size(), "{}/{}/{}", pos.x, pos.y,
                             pos.z)
                .out)) {
    return true;
  }
  return check(std::format_to_n(buf.data(), buf.size(), "{},{},{}", pos.x,
                                pos.y, pos.z)
                   .out);
}

[[nodiscard]] bool matchesTeleportDest(const Domain::Position &dest,
                                       const CompiledLiveFilter &filter) {
  if (!filter.can_match_dest) {
    return false;
  }
  const std::string_view needle = filter.lower_text;
  if (!filter.has_digit) {
    return needle != "-" || dest.x < 0 || dest.y < 0 || dest.z < 0;
  }
  std::array<char, 64> buf{};
  const auto check = [&](const char *out_end) noexcept {
    const std::string_view sv(buf.data(),
                              static_cast<size_t>(out_end - buf.data()));
    return sv.find(needle) != std::string_view::npos;
  };
  if (check(std::format_to_n(buf.data(), buf.size(), "{},{},{}", dest.x, dest.y,
                             dest.z)
                .out)) {
    return true;
  }
  return check(std::format_to_n(buf.data(), buf.size(), "dest: [{}, {}, {}]",
                                dest.x, dest.y, dest.z)
                   .out);
}

[[nodiscard]] bool matchesParentContainer(const SearchResultEntry &entry,
                                          std::string_view filter_lower) {
  if (entry.parent_container_name.empty()) {
    return false;
  }
  if (Utils::containsInsensitive(entry.parent_container_name, filter_lower)) {
    return true;
  }
  if (!entry.is_in_container) {
    return false;
  }
  std::array<char, 128> buf{};
  const auto res = std::format_to_n(buf.data(), buf.size(), "inside {}",
                                    entry.parent_container_name);
  const std::string_view inside_sv(buf.data(),
                                   static_cast<size_t>(res.out - buf.data()));
  return Utils::containsInsensitive(inside_sv, filter_lower);
}

void sortGroupIndices(std::vector<size_t> &indices,
                      const std::vector<SearchResultGroup> &groups,
                      FindItemSortKey sort_key, FindItemSortDir sort_dir) {
  const bool asc = sort_dir == FindItemSortDir::Ascending;
  std::ranges::sort(indices, [&](size_t lhs_idx, size_t rhs_idx) noexcept {
    const auto &lhs = groups[lhs_idx];
    const auto &rhs = groups[rhs_idx];
    switch (sort_key) {
    case FindItemSortKey::Default:
      if (lhs.entries.size() != rhs.entries.size()) {
        return lhs.entries.size() > rhs.entries.size();
      }
      if (const int cmp = Utils::compareIgnoreCaseAscii(lhs.title, rhs.title);
          cmp != 0) {
        return cmp < 0;
      }
      if (lhs.sortId() != rhs.sortId()) {
        return lhs.sortId() < rhs.sortId();
      }
      return lhs_idx < rhs_idx;

    case FindItemSortKey::ById: {
      const uint32_t lhs_id = lhs.sortId();
      const uint32_t rhs_id = rhs.sortId();
      if (lhs_id != rhs_id) {
        return asc ? (lhs_id < rhs_id) : (lhs_id > rhs_id);
      }
      if (const int cmp = Utils::compareIgnoreCaseAscii(lhs.title, rhs.title);
          cmp != 0) {
        return asc ? (cmp < 0) : (cmp > 0);
      }
      return lhs_idx < rhs_idx;
    }

    case FindItemSortKey::ByName: {
      if (const int cmp = Utils::compareIgnoreCaseAscii(lhs.title, rhs.title);
          cmp != 0) {
        return asc ? (cmp < 0) : (cmp > 0);
      }
      const uint32_t lhs_id = lhs.sortId();
      const uint32_t rhs_id = rhs.sortId();
      if (lhs_id != rhs_id) {
        return asc ? (lhs_id < rhs_id) : (lhs_id > rhs_id);
      }
      return lhs_idx < rhs_idx;
    }
    }
    return false;
  });
}

} // namespace

CompiledLiveFilter
SearchResultProjector::compileLiveFilter(std::string_view raw_filter) {
  CompiledLiveFilter out;
  out.lower_text = Utils::toLowerAscii(raw_filter);
  if (out.lower_text.empty()) {
    return out;
  }

  bool any_digit = false;
  bool only_digits = true;
  for (const char ch : out.lower_text) {
    const bool digit = isAsciiDigit(ch);
    any_digit = any_digit || digit;
    only_digits = only_digits && digit;
  }
  out.has_digit = any_digit;
  out.all_digits = only_digits;
  if (only_digits) {
    out.exact_number = parseUnsigned32(out.lower_text);
  }

  constexpr std::string_view kPosStatic = "position: [";
  constexpr std::string_view kDestStatic = "dest: [";
  const std::string_view sv = out.lower_text;
  const bool shared_sep =
      sv == ", " || sv == "," || sv == "]" || sv == "-";
  out.can_match_position =
      any_digit || shared_sep || sv == "/" ||
      kPosStatic.find(sv) != std::string_view::npos;
  out.can_match_dest =
      any_digit || shared_sep ||
      kDestStatic.find(sv) != std::string_view::npos;
  return out;
}

bool SearchResultProjector::matchesGroupHeader(
    const SearchResultGroup &group, const CompiledLiveFilter &filter) noexcept {
  if (filter.empty()) {
    return true;
  }
  const std::string_view needle = filter.lower_text;
  if (!group.title.empty() && Utils::containsInsensitive(group.title, needle)) {
    return true;
  }
  if (filter.all_digits) {
    if (const uint32_t id = group.sortId();
        id > 0 && uintContainsNeedle(id, needle)) {
      return true;
    }
  }
  return group.isCreatureGroup() && !group.creature_name.empty() &&
         Utils::containsInsensitive(group.creature_name, needle);
}

bool SearchResultProjector::matchesEntry(
    const SearchResultEntry &entry,
    const Domain::ItemDefinitionStore *item_store,
    const CompiledLiveFilter &filter) {
  if (filter.empty()) {
    return true;
  }
  const std::string_view needle = filter.lower_text;

  if (filter.exact_number.has_value()) {
    const uint32_t num = *filter.exact_number;
    const bool id_exact = (entry.unique_id > 0 && entry.unique_id == num) ||
                          (entry.action_id > 0 && entry.action_id == num) ||
                          (entry.item_id > 0 && entry.item_id == num);
    const bool coord_exact =
        (entry.position.x >= 0 &&
         static_cast<uint32_t>(entry.position.x) == num) ||
        (entry.position.y >= 0 &&
         static_cast<uint32_t>(entry.position.y) == num) ||
        (entry.position.z >= 0 &&
         static_cast<uint32_t>(entry.position.z) == num);
    if (id_exact || coord_exact) {
      return true;
    }
  }

  if (filter.all_digits &&
      ((entry.unique_id > 0 && uintContainsNeedle(entry.unique_id, needle)) ||
       (entry.action_id > 0 && uintContainsNeedle(entry.action_id, needle)) ||
       (entry.item_id > 0 && uintContainsNeedle(entry.item_id, needle)))) {
    return true;
  }

  if (filter.can_match_position && matchesPosition(entry.position, filter)) {
    return true;
  }

  if ((!entry.text.empty() && Utils::containsInsensitive(entry.text, needle)) ||
      (!entry.subtitle.empty() &&
       Utils::containsInsensitive(entry.subtitle, needle)) ||
      (!entry.creature_name.empty() &&
       Utils::containsInsensitive(entry.creature_name, needle)) ||
      matchesParentContainer(entry, needle)) {
    return true;
  }

  if (entry.is_removed && Utils::containsInsensitive("removed", needle)) {
    return true;
  }

  if (filter.can_match_dest && entry.teleport_destination.has_value() &&
      matchesTeleportDest(*entry.teleport_destination, filter)) {
    return true;
  }

  for (const auto &contained : entry.container_items) {
    if (contained.item_id == 0) {
      continue;
    }
    if (filter.all_digits && uintContainsNeedle(contained.item_id, needle)) {
      return true;
    }
    if (item_store != nullptr) {
      const Domain::ItemType *def =
          item_store->getItemTypeByServerId(contained.item_id);
      if (def != nullptr && !def->name.empty() &&
          Utils::containsInsensitive(def->name, needle)) {
        return true;
      }
    }
  }
  return false;
}

void SearchResultProjector::invalidate() noexcept {
  cached_state_ptr_ = nullptr;
  cached_item_store_ = nullptr;
  cached_results_version_ = 0;
  cached_live_revision_ = 0;
  cached_group_count_ = 0;
  cached_total_matches_ = 0;
  cached_live_filter_.clear();
  cache_valid_ = false;
  dirty_ = true;

  override_state_ptr_ = nullptr;
  override_results_version_ = 0;
  override_filter_text_.clear();
  filter_expand_overrides_.clear();
  filtered_entries_.clear();
}

void SearchResultProjector::syncFilterOverrides(
    const SearchSessionState &state) {
  if (state.live_filter.empty()) {
    override_state_ptr_ = nullptr;
    override_results_version_ = 0;
    override_filter_text_.clear();
    filter_expand_overrides_.clear();
    return;
  }

  const bool same_context =
      override_state_ptr_ == &state &&
      override_results_version_ == state.results_version &&
      override_filter_text_ == state.live_filter &&
      filter_expand_overrides_.size() == state.groups.size();
  if (!same_context) {
    override_state_ptr_ = &state;
    override_results_version_ = state.results_version;
    override_filter_text_ = state.live_filter;
    filter_expand_overrides_.assign(state.groups.size(),
                                    FilterExpandOverride::Auto);
  }
}

bool SearchResultProjector::resolveGroupExpanded(
    const SearchSessionState &state, size_t group_index, bool filter_active,
    bool auto_expanded) const noexcept {
  if (!filter_active) {
    return state.groups[group_index].expanded;
  }
  if (group_index < filter_expand_overrides_.size()) {
    switch (filter_expand_overrides_[group_index]) {
    case FilterExpandOverride::Expanded:
      return true;
    case FilterExpandOverride::Collapsed:
      return false;
    case FilterExpandOverride::Auto:
      break;
    }
  }
  return auto_expanded;
}

void SearchResultProjector::project(
    const SearchSessionState &state,
    const Domain::ItemDefinitionStore *item_store, const RowHeights &heights) {
  const size_t group_count = state.groups.size();
  const bool unfiltered = state.live_filter.empty();

  size_t total_matches = 0;
  bool manual_expanded_changed = false;
  for (size_t i = 0; i < group_count; ++i) {
    total_matches += state.groups[i].entries.size();
    if (unfiltered && i < cached_manual_expanded_.size() &&
        cached_manual_expanded_[i] != (state.groups[i].expanded ? 1u : 0u)) {
      manual_expanded_changed = true;
    }
  }

  if (cache_valid_ && !dirty_ && !manual_expanded_changed &&
      cached_state_ptr_ == &state && cached_item_store_ == item_store &&
      cached_results_version_ == state.results_version &&
      cached_live_revision_ == state.live_revision &&
      cached_group_count_ == group_count &&
      cached_total_matches_ == total_matches &&
      cached_live_filter_ == state.live_filter &&
      cached_sort_key_ == state.sort_key &&
      cached_sort_dir_ == state.sort_dir && cached_heights_ == heights) {
    return;
  }

  rebuildProjection(state, item_store, heights);
}

void SearchResultProjector::rebuildProjection(
    const SearchSessionState &state,
    const Domain::ItemDefinitionStore *item_store, const RowHeights &heights) {
  const size_t group_count = state.groups.size();
  syncFilterOverrides(state);

  size_t total_matches = 0;
  cached_manual_expanded_.resize(group_count);
  group_effective_expanded_.assign(group_count, 0u);
  group_filtered_counts_.assign(group_count, 0u);
  sorted_group_indices_.resize(group_count);

  for (size_t gi = 0; gi < group_count; ++gi) {
    cached_manual_expanded_[gi] = state.groups[gi].expanded ? 1u : 0u;
    sorted_group_indices_[gi] = gi;
    total_matches += state.groups[gi].entries.size();
  }

  compiled_filter_ = compileLiveFilter(state.live_filter);
  const bool filter_active = !compiled_filter_.empty();

  sortGroupIndices(sorted_group_indices_, state.groups, state.sort_key,
                   state.sort_dir);

  rows_.clear();
  filtered_entries_.clear();
  metrics_ = ProjectionMetrics{0, 0, group_count, total_matches, 0.0f};
  float current_y = heights.padding;
  size_t visible_group_ordinal = 0;

  const auto appendChild = [&](size_t gi, size_t ci,
                               const SearchResultEntry &entry) {
    const bool is_container = entry.kind == SearchResultKind::Container;
    const float child_h =
        is_container ? heights.container_child : heights.normal_child;
    rows_.push_back(ProjectedResultRow{
        is_container ? ProjectedRowKind::ContainerChild
                     : ProjectedRowKind::NormalChild,
        gi, ci, ci + 1u, current_y, child_h});
    current_y += child_h + heights.card_spacing;
  };

  for (const size_t gi : sorted_group_indices_) {
    const auto &group = state.groups[gi];
    const bool header_matches =
        !filter_active || matchesGroupHeader(group, compiled_filter_);

    size_t match_count = group.entries.size();
    bool auto_expanded = group.entries.size() <= kAutoExpandHeaderLimit;
    if (!header_matches) {
      matching_entries_scratch_.clear();
      for (size_t ci = 0; ci < group.entries.size(); ++ci) {
        if (matchesEntry(group.entries[ci], item_store, compiled_filter_)) {
          matching_entries_scratch_.push_back(ci);
        }
      }
      if (matching_entries_scratch_.empty()) {
        continue;
      }
      match_count = matching_entries_scratch_.size();
      auto_expanded = true;
    }

    if (header_matches) {
      for (size_t ci = 0; ci < group.entries.size(); ++ci) {
        filtered_entries_.push_back(
            FilteredEntryRef{.group_index = gi, .entry_index = ci});
      }
    } else {
      for (const size_t ci : matching_entries_scratch_) {
        filtered_entries_.push_back(
            FilteredEntryRef{.group_index = gi, .entry_index = ci});
      }
    }

    const bool expanded =
        resolveGroupExpanded(state, gi, filter_active, auto_expanded);
    group_effective_expanded_[gi] = expanded ? 1u : 0u;
    group_filtered_counts_[gi] = match_count;
    ++metrics_.filtered_groups;
    metrics_.filtered_matches += match_count;
    ++visible_group_ordinal;

    rows_.push_back(ProjectedResultRow{ProjectedRowKind::GroupHeader, gi, 0,
                                       visible_group_ordinal, current_y,
                                       heights.group_header});
    current_y += heights.group_header + heights.card_spacing;

    if (!expanded) {
      continue;
    }
    if (header_matches) {
      for (size_t ci = 0; ci < group.entries.size(); ++ci) {
        appendChild(gi, ci, group.entries[ci]);
      }
    } else {
      for (const size_t ci : matching_entries_scratch_) {
        appendChild(gi, ci, group.entries[ci]);
      }
    }
  }

  if (!rows_.empty()) {
    metrics_.total_height = current_y - heights.card_spacing + heights.padding;
  }

  cached_state_ptr_ = &state;
  cached_item_store_ = item_store;
  cached_results_version_ = state.results_version;
  cached_live_revision_ = state.live_revision;
  cached_group_count_ = group_count;
  cached_total_matches_ = total_matches;
  cached_live_filter_ = state.live_filter;
  cached_sort_key_ = state.sort_key;
  cached_sort_dir_ = state.sort_dir;
  cached_heights_ = heights;
  cache_valid_ = true;
  dirty_ = false;
}

size_t SearchResultProjector::findFirstVisibleRow(
    float scroll_y) const noexcept {
  if (rows_.empty()) {
    return 0;
  }
  const auto it = std::lower_bound(
      rows_.begin(), rows_.end(), scroll_y,
      [](const ProjectedResultRow &row, float target_y) noexcept {
        return (row.y_offset + row.height) <= target_y;
      });
  return static_cast<size_t>(it - rows_.begin());
}

std::optional<size_t>
SearchResultProjector::findRowAtY(float content_y) const noexcept {
  const size_t idx = findFirstVisibleRow(content_y);
  if (idx < rows_.size() && content_y >= rows_[idx].y_offset &&
      content_y < (rows_[idx].y_offset + rows_[idx].height)) {
    return idx;
  }
  return std::nullopt;
}

std::optional<size_t>
SearchResultProjector::findRowForSelection(int32_t group_index,
                                           int32_t entry_index) const noexcept {
  if (group_index < 0) {
    return std::nullopt;
  }
  const size_t target_group = static_cast<size_t>(group_index);
  for (size_t i = 0; i < rows_.size(); ++i) {
    const auto &row = rows_[i];
    if (row.group_index != target_group) {
      continue;
    }
    if (entry_index < 0) {
      if (row.kind == ProjectedRowKind::GroupHeader) {
        return i;
      }
    } else if (row.kind != ProjectedRowKind::GroupHeader &&
               row.entry_index == static_cast<size_t>(entry_index)) {
      return i;
    }
  }
  return std::nullopt;
}

bool SearchResultProjector::isGroupExpanded(
    const SearchSessionState &state, size_t group_index) const noexcept {
  if (group_index >= state.groups.size()) {
    return false;
  }
  if (state.live_filter.empty()) {
    return state.groups[group_index].expanded;
  }
  const bool override_valid =
      override_state_ptr_ == &state &&
      override_results_version_ == state.results_version &&
      override_filter_text_ == state.live_filter &&
      group_index < filter_expand_overrides_.size();
  if (override_valid) {
    if (filter_expand_overrides_[group_index] ==
        FilterExpandOverride::Expanded) {
      return true;
    }
    if (filter_expand_overrides_[group_index] ==
        FilterExpandOverride::Collapsed) {
      return false;
    }
  }
  if (cache_valid_ && cached_state_ptr_ == &state &&
      cached_results_version_ == state.results_version &&
      cached_live_filter_ == state.live_filter &&
      group_index < group_effective_expanded_.size()) {
    return group_effective_expanded_[group_index] != 0u;
  }
  return state.groups[group_index].expanded;
}

size_t SearchResultProjector::filteredMatchCountForGroup(
    size_t group_index) const noexcept {
  return group_index < group_filtered_counts_.size()
             ? group_filtered_counts_[group_index]
             : 0u;
}

void SearchResultProjector::toggleGroupExpanded(SearchSessionState &state,
                                                size_t group_index) {
  if (group_index < state.groups.size()) {
    setGroupExpanded(state, group_index, !isGroupExpanded(state, group_index));
  }
}

void SearchResultProjector::setGroupExpanded(SearchSessionState &state,
                                             size_t group_index,
                                             bool expanded) {
  if (group_index >= state.groups.size()) {
    return;
  }
  if (state.live_filter.empty()) {
    state.groups[group_index].expanded = expanded;
  } else {
    syncFilterOverrides(state);
    if (group_index < filter_expand_overrides_.size()) {
      filter_expand_overrides_[group_index] =
          expanded ? FilterExpandOverride::Expanded
                   : FilterExpandOverride::Collapsed;
    }
  }
  dirty_ = true;
}

void SearchResultProjector::expandAll(SearchSessionState &state) {
  if (state.live_filter.empty()) {
    for (auto &group : state.groups) {
      group.expanded = true;
    }
  } else {
    syncFilterOverrides(state);
    std::ranges::fill(filter_expand_overrides_, FilterExpandOverride::Expanded);
  }
  dirty_ = true;
}

void SearchResultProjector::collapseAll(SearchSessionState &state) {
  if (state.live_filter.empty()) {
    for (auto &group : state.groups) {
      group.expanded = false;
    }
  } else {
    syncFilterOverrides(state);
    std::ranges::fill(filter_expand_overrides_,
                      FilterExpandOverride::Collapsed);
  }
  dirty_ = true;
}

} // namespace MapEditor::Services::Search
