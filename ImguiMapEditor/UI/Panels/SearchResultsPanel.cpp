#include "UI/Panels/SearchResultsPanel.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <format>
#include <optional>
#include <span>
#include <string_view>

#include <imgui.h>

#include "Services/ClientDataService.h"
#include "Services/Search/SearchSelectionOps.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/Search/SearchResultCardRenderer.h"
#include "UI/Widgets/Search/SearchResultsContextMenus.h"
#include "UI/Widgets/Search/SearchSlotBadges.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI::Panels {
namespace {

using Domain::Search::FindItemSortDir;
using Domain::Search::FindItemSortKey;
using Domain::Search::SearchResultEntry;
using Domain::Search::SearchResultGroup;
using Domain::Search::SearchSessionState;
using Services::Search::ProjectedResultRow;
using Services::Search::ProjectedRowKind;
using Services::Search::RowHeights;
using Services::Search::SearchResultProjector;

constexpr const char *kPanelWindowTitle = "Search Results###SearchResults";
constexpr const char *kScrollChildId = "##SearchResultsScroll";
constexpr const char *kChildContextMenuId = "##SearchResultContextMenu";
constexpr const char *kGroupContextMenuId = "##SearchGroupContextMenu";
constexpr const char *kStatusBarChildId = "##SearchResultsStatus";
constexpr float kToolbarGap = 2.0f;

void copyToBuffer(std::string_view src, char *dst, size_t capacity) noexcept {
  if (!dst || capacity == 0) return;
  const size_t n = std::min(src.size(), capacity - 1);
  if (n > 0) std::memcpy(dst, src.data(), n);
  dst[n] = '\0';
}

[[nodiscard]] JumpToEntryAction makeJumpAction(const SearchResultEntry &e) noexcept {
  return {.position = e.position, .item_id = e.item_id,
          .entity_instance_id = e.entity_instance_id, .kind = e.kind,
          .is_removed = e.is_removed};
}

void drawVerticalToolbarSeparator(float height) {
  constexpr float kSepWidth = 7.0f;
  const ImVec2 cursor = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(kSepWidth, height));
  const float x = std::floor(cursor.x + kSepWidth * 0.5f);
  const float pad = std::max(2.0f, std::floor(height * 0.14f));
  ImGui::GetWindowDrawList()->AddLine(
      ImVec2(x, cursor.y + pad), ImVec2(x, cursor.y + height - pad),
      ImGui::GetColorU32(ImGuiCol_Separator), 1.0f);
}

void renderSortMenuItems(SearchSessionState &state, FindItemSortDir dir) {
  const bool def_on = (state.sort_key == FindItemSortKey::Default);
  const bool name_on = (state.sort_key == FindItemSortKey::ByName && state.sort_dir == dir);
  const bool id_on = (state.sort_key == FindItemSortKey::ById && state.sort_dir == dir);
  if (ImGui::MenuItem("Default", nullptr, def_on)) {
    state.sort_key = FindItemSortKey::Default;
    state.sort_dir = FindItemSortDir::Ascending;
  }
  if (ImGui::MenuItem("By Name", nullptr, name_on)) {
    state.sort_key = FindItemSortKey::ByName;
    state.sort_dir = dir;
  }
  if (ImGui::MenuItem("By ID", nullptr, id_on)) {
    state.sort_key = FindItemSortKey::ById;
    state.sort_dir = dir;
  }
}

void selectProjectedRow(SearchSessionState &state, const ProjectedResultRow &row) {
  if (row.kind == ProjectedRowKind::GroupHeader) {
    state.selectGroupHeader(row.group_index);
  } else {
    state.selectSingleEntry(row.group_index, row.entry_index);
  }
}

[[nodiscard]] std::optional<size_t>
findAdjacentChildRow(std::span<const ProjectedResultRow> rows,
                     std::optional<size_t> current, int delta) noexcept {
  if (rows.empty() || delta == 0) return std::nullopt;
  int64_t idx = current
                    ? static_cast<int64_t>(*current) + delta
                    : (delta > 0 ? 0 : static_cast<int64_t>(rows.size()) - 1);
  const int64_t limit = static_cast<int64_t>(rows.size());
  while (idx >= 0 && idx < limit) {
    if (rows[static_cast<size_t>(idx)].kind != ProjectedRowKind::GroupHeader) {
      return static_cast<size_t>(idx);
    }
    idx += delta;
  }
  return std::nullopt;
}

void scrollRowIntoView(const ProjectedResultRow &row, const RowHeights &heights) {
  const float scroll_y = ImGui::GetScrollY();
  const float view_h = ImGui::GetWindowHeight();
  const float row_top = std::max(0.0f, row.y_offset - heights.padding);
  const float row_bottom = row.y_offset + row.height + heights.padding;
  if (row_top < scroll_y) {
    ImGui::SetScrollY(row_top);
  } else if (row_bottom > scroll_y + view_h) {
    ImGui::SetScrollY(std::max(0.0f, row_bottom - view_h));
  }
}

void renderEmptyListMessage(const SearchSessionState *state) {
  const char *msg = "No search results. Press Ctrl+F to search.";
  if (state != nullptr) {
    if (state->progress.active && state->groups.empty()) {
      msg = "Scanning...";
    } else if (state->has_completed_query && state->groups.empty()) {
      msg = "No matches found.";
    } else if (!state->groups.empty() && !state->live_filter.empty()) {
      msg = "No results match the current filter.";
    }
  }
  ImGui::SetCursorPos(ImVec2(8.0f, 8.0f));
  ImGui::TextColored(SemanticColors::MutedText(), "%s", msg);
}

void renderVisibleCardRow(ImDrawList *draw_list, SearchSessionState &state,
                          SearchResultProjector &projector, size_t row_idx,
                          const ProjectedResultRow &row, ImVec2 rmin, ImVec2 rmax,
                          const Widgets::Search::SearchVisualContext &visual_ctx,
                          int32_t &context_group_idx, int32_t &context_entry_idx,
                          bool &open_child_context_menu,
                          bool &open_group_context_menu,
                          SearchResultsPanelAction &action) {
  if (row.group_index >= state.groups.size()) return;
  const SearchResultGroup &group = state.groups[row.group_index];
  const int local_id = (row.kind == ProjectedRowKind::GroupHeader)
                           ? -1 : static_cast<int>(row.entry_index);

  ImGui::PushID(static_cast<int>(row.group_index));
  ImGui::PushID(local_id);

  if (row.kind == ProjectedRowKind::GroupHeader) {
    const bool selected =
        state.selected_entries.empty() &&
        state.selected_group_idx == static_cast<int32_t>(row.group_index) &&
        state.selected_child_idx < 0;
    const Widgets::Search::GroupHeaderSpec spec{
        .row_min = rmin, .row_max = rmax, .group = &group,
        .display_index = row.display_number,
        .match_count = projector.filteredMatchCountForGroup(row.group_index),
        .expanded = projector.isGroupExpanded(state, row.group_index),
        .selected = selected, .id = 0};
    const auto hit =
        Widgets::Search::renderGroupHeader(draw_list, spec, visual_ctx);
    if (hit.clicked) {
      if (!ImGui::GetIO().KeyCtrl) {
        state.selectGroupHeader(row.group_index);
      }
      projector.toggleGroupExpanded(state, row.group_index);
    } else if (hit.right_clicked) {
      state.selectGroupHeader(row.group_index);
      context_group_idx = static_cast<int32_t>(row.group_index);
      context_entry_idx = -1;
      open_group_context_menu = true;
    }
  } else if (row.entry_index < group.entries.size()) {
    const SearchResultEntry &entry = group.entries[row.entry_index];
    const bool selected = state.isEntrySelected(row.group_index, row.entry_index);
    const Widgets::Search::ChildCardSpec spec{
        .row_min = rmin, .row_max = rmax, .group = &group, .entry = &entry,
        .display_index = row.display_number, .total_entries = group.entries.size(),
        .indent = Widgets::Search::kChildIndent, .selected = selected, .id = 0};
    const auto hit =
        (row.kind == ProjectedRowKind::ContainerChild)
            ? Widgets::Search::renderContainerChild(draw_list, spec, visual_ctx)
            : Widgets::Search::renderNormalChild(draw_list, spec, visual_ctx);
    const ImGuiIO &io = ImGui::GetIO();
    if (hit.clicked) {
      Services::Search::applyChildClick(state, projector.rows(), row_idx,
                                        io.KeyCtrl, io.KeyShift);
      if (!io.KeyCtrl && !io.KeyShift) {
        action = makeJumpAction(entry);
      }
    } else if (hit.double_clicked && !io.KeyCtrl && !io.KeyShift) {
      state.selectSingleEntry(row.group_index, row.entry_index);
      action = makeJumpAction(entry);
    } else if (hit.right_clicked) {
      Services::Search::applyRightClickSelection(state, row.group_index,
                                                 row.entry_index);
      context_group_idx = static_cast<int32_t>(row.group_index);
      context_entry_idx = static_cast<int32_t>(row.entry_index);
      open_child_context_menu = true;
    }
  }

  ImGui::PopID();
  ImGui::PopID();
}

} // namespace

SearchResultsPanelAction
SearchResultsPanel::render(const SearchResultsPanelRenderContext &ctx) {
  if (!open_) return std::monostate{};

  SearchResultsPanelAction action{};
  ImGui::SetNextWindowSize(ImVec2(380.0f, 440.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints(ImVec2(240.0f, 200.0f), ImVec2(FLT_MAX, FLT_MAX));
  if (focus_requested_) {
    ImGui::SetNextWindowFocus();
    focus_requested_ = false;
  }

  const ImGuiWindowFlags win_flags =
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
  bool open_copy = open_;
  if (ImGui::Begin(kPanelWindowTitle, &open_copy, win_flags)) {
    syncSessionTracking(ctx.state);
    const bool panel_focused =
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

    const RowHeights row_heights = Widgets::Search::computeSearchRowHeights();
    const Domain::ItemDefinitionStore *item_store =
        ctx.client_data ? &ctx.client_data->getItemDefinitionStore() : nullptr;
    auto syncProjection = [&]() {
      if (ctx.state != nullptr) {
        projector_.project(*ctx.state, item_store, row_heights);
      } else {
        projector_.invalidate();
      }
    };

    renderToolbar(ctx, action);
    if (ctx.state != nullptr && ctx.state->progress.active) {
      renderProgressBar(ctx.state->progress, action);
    }
    ImGui::Separator();

    syncProjection();

    const ImGuiStyle &style = ImGui::GetStyle();
    float status_line_h = 0.0f;
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      status_line_h = ImGui::GetTextLineHeight();
    }
    const float sep_h = std::max(1.0f, style.SeparatorSize);
    const float pad_y = std::max(2.0f, style.FramePadding.y);
    const float status_bar_h = std::ceil(status_line_h + pad_y * 2.0f);
    const float footer_reserve =
        std::ceil(style.ItemSpacing.y + sep_h + status_bar_h + 1.0f);

    renderResultList(ctx, row_heights, footer_reserve, panel_focused, action);

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                        ImVec2(style.ItemSpacing.x, 0.0f));
    ImGui::Separator();
    ImGui::PopStyleVar();
    renderStatusBar(ctx.state, status_bar_h, status_line_h);
  }
  ImGui::End();

  open_ = open_copy;
  return action;
}

void SearchResultsPanel::syncSessionTracking(SearchSessionState *state) {
  if (state != last_state_ptr_) {
    last_state_ptr_ = state;
    last_results_version_ = state ? state->results_version : 0;
    context_group_idx_ = -1;
    context_entry_idx_ = -1;
    filter_input_active_ = false;
    if (state != nullptr) {
      copyToBuffer(state->live_filter, filter_buf_.data(), filter_buf_.size());
      pending_scroll_to_selection_ = (state->selected_group_idx >= 0);
      reset_scroll_to_top_ = !pending_scroll_to_selection_;
    } else {
      filter_buf_[0] = '\0';
      pending_scroll_to_selection_ = false;
      reset_scroll_to_top_ = true;
    }
    return;
  }

  if (state == nullptr) {
    filter_buf_[0] = '\0';
    return;
  }

  if (state->results_version != last_results_version_) {
    last_results_version_ = state->results_version;
    context_group_idx_ = -1;
    context_entry_idx_ = -1;
    reset_scroll_to_top_ = true;
    pending_scroll_to_selection_ = false;
  }

  const std::string_view buf_view(filter_buf_.data());
  const std::string_view state_prefix =
      std::string_view(state->live_filter).substr(0, filter_buf_.size() - 1);
  if (!filter_input_active_ && buf_view != state_prefix) {
    copyToBuffer(state->live_filter, filter_buf_.data(), filter_buf_.size());
  }
}

void SearchResultsPanel::renderToolbar(const SearchResultsPanelRenderContext &ctx,
                                       SearchResultsPanelAction &action) {
  SearchSessionState *state = ctx.state;
  const bool has_state = (state != nullptr);
  const bool has_groups = has_state && !state->groups.empty();
  const float frame_h = ImGui::GetFrameHeight();

  ImGui::PushID("SearchResultsToolbar");

  auto renderSortBtn = [&](const char *id, const char *icon, const char *tip,
                           const char *popup, FindItemSortDir dir) {
    const bool active = has_state && state->sort_key != FindItemSortKey::Default &&
                        state->sort_dir == dir;
    Utils::RenderSquareMenuButton(
        id, icon, tip, popup,
        [&]() { if (state) renderSortMenuItems(*state, dir); },
        active, !has_state, SemanticColors::INFO, frame_h);
  };

  // Row 1: compact square icon-only buttons
  renderSortBtn("sort_asc", ICON_FA_ARROW_DOWN_A_Z, "Sort ascending (A-Z)",
                "##SearchSortAscPopup", FindItemSortDir::Ascending);
  ImGui::SameLine(0.0f, kToolbarGap);
  renderSortBtn("sort_desc", ICON_FA_ARROW_DOWN_Z_A, "Sort descending (Z-A)",
                "##SearchSortDescPopup", FindItemSortDir::Descending);

  ImGui::SameLine(0.0f, kToolbarGap);
  if (Utils::RenderSquareIconButton("expand_all", ICON_FA_ANGLES_DOWN,
                                    "Expand all groups", false, !has_groups,
                                    SemanticColors::INFO, frame_h) && has_groups) {
    projector_.expandAll(*state);
  }
  ImGui::SameLine(0.0f, kToolbarGap);
  if (Utils::RenderSquareIconButton("collapse_all", ICON_FA_ANGLES_RIGHT,
                                    "Collapse all groups", false, !has_groups,
                                    SemanticColors::INFO, frame_h) && has_groups) {
    projector_.collapseAll(*state);
  }

  ImGui::SameLine(0.0f, kToolbarGap);
  drawVerticalToolbarSeparator(frame_h);

  ImGui::SameLine(0.0f, kToolbarGap);
  const bool can_refresh = has_state && state->canRefresh();
  const bool is_stale = can_refresh && state->isStale(ctx.current_mutation_epoch);
  const char *refresh_tip =
      is_stale ? "Map modified since last search - click to refresh"
               : ((has_state && state->progress.active)
                      ? "Search in progress..."
                      : (can_refresh ? "Refresh search"
                                     : "Refresh search (no previous query)"));
  if (Utils::RenderSquareIconButton("refresh", ICON_FA_ARROWS_ROTATE, refresh_tip,
                                    is_stale, !can_refresh,
                                    SemanticColors::WARNING, frame_h) && can_refresh) {
    action = RefreshSearchAction{};
  }

  ImGui::SameLine(0.0f, kToolbarGap);
  if (Utils::RenderSquareIconButton("find_item", ICON_FA_MAGNIFYING_GLASS,
                                    "Open Search for Item (Ctrl+F)", false, false,
                                    SemanticColors::INFO, frame_h)) {
    action = OpenFindItemAction{};
  }

  // Row 2: live filter input + inline square clear button
  const float input_w =
      std::max(40.0f, ImGui::GetContentRegionAvail().x - frame_h - kToolbarGap);
  const bool had_filter_before = (filter_buf_[0] != '\0');

  if (!has_state) ImGui::BeginDisabled(true);
  ImGui::SetNextItemWidth(input_w);
  const bool edited = ImGui::InputTextWithHint(
      "##SearchResultsFilter", "Search...", filter_buf_.data(), filter_buf_.size());
  const bool item_active = ImGui::IsItemActive();
  const bool item_focused = ImGui::IsItemFocused();
  const bool item_deactivated = ImGui::IsItemDeactivated();
  filter_input_active_ = item_active;

  if (edited && state != nullptr) state->live_filter.assign(filter_buf_.data());
  if ((item_active || item_focused || item_deactivated) &&
      ImGui::IsKeyPressed(ImGuiKey_Escape) &&
      (had_filter_before || filter_buf_[0] != '\0')) {
    filter_buf_[0] = '\0';
    if (state != nullptr) state->live_filter.clear();
  }
  Utils::SetTooltipOnHover(
      "Filter results by name, ID, attributes, position, or container contents (Esc to clear)",
      ImGuiHoveredFlags_AllowWhenDisabled);
  if (!has_state) ImGui::EndDisabled();

  ImGui::SameLine(0.0f, kToolbarGap);
  const bool clear_disabled = !has_state || (filter_buf_[0] == '\0');
  if (Utils::RenderSquareIconButton("clear_filter", ICON_FA_XMARK, "Clear filter",
                                    false, clear_disabled, SemanticColors::INFO,
                                    frame_h) && !clear_disabled) {
    filter_buf_[0] = '\0';
    state->live_filter.clear();
  }

  ImGui::PopID();
}

void SearchResultsPanel::renderProgressBar(
    const Domain::Search::SearchProgress &progress,
    SearchResultsPanelAction &action) {
  const float frame_h = ImGui::GetFrameHeight();
  const float bar_w =
      std::max(40.0f, ImGui::GetContentRegionAvail().x - frame_h - kToolbarGap);

  std::array<char, 64> overlay{};
  const size_t found = progress.matches_found;
  const auto res = std::format_to_n(overlay.data(), overlay.size() - 1,
                                    "Scanning... {} {}", found,
                                    found == 1 ? "match" : "matches");
  *res.out = '\0';

  ImGui::ProgressBar(progress.fraction(), ImVec2(bar_w, frame_h), overlay.data());
  ImGui::SameLine(0.0f, kToolbarGap);
  if (Utils::RenderSquareIconButton("cancel_search", ICON_FA_STOP,
                                    "Cancel active search", false, false,
                                    SemanticColors::DANGER, frame_h)) {
    action = CancelSearchAction{};
  }
}

void SearchResultsPanel::renderResultList(
    const SearchResultsPanelRenderContext &ctx, const RowHeights &row_heights,
    float footer_reserve, bool panel_focused,
    SearchResultsPanelAction &action) {
  const float list_h =
      std::max(1.0f, std::floor(ImGui::GetContentRegionAvail().y - footer_reserve));

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  const bool child_open =
      ImGui::BeginChild(kScrollChildId, ImVec2(0.0f, list_h), ImGuiChildFlags_None);
  ImGui::PopStyleVar();

  if (child_open) {
    if (reset_scroll_to_top_) {
      ImGui::SetScrollY(0.0f);
      reset_scroll_to_top_ = false;
    }

    SearchSessionState *state = ctx.state;
    const auto &rows = projector_.rows();
    const bool any_popup_open = ImGui::IsPopupOpen(
        "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (state != nullptr && (panel_focused || ImGui::IsWindowFocused()) &&
        !filter_input_active_ && !any_popup_open) {
      handleKeyboardNavigation(*state, row_heights, action);
    }

    if (state == nullptr || rows.empty()) {
      renderEmptyListMessage(state);
    } else {
      if (pending_scroll_to_selection_) {
        if (const auto sel_row = projector_.findRowForSelection(
                state->selected_group_idx, state->selected_child_idx);
            sel_row.has_value()) {
          scrollRowIntoView(rows[*sel_row], row_heights);
        }
        pending_scroll_to_selection_ = false;
      }

      const ImVec2 content_origin = ImGui::GetCursorScreenPos();
      const float scroll_y = ImGui::GetScrollY();
      const float view_h = ImGui::GetWindowHeight();
      const float avail_w = std::max(0.0f, ImGui::GetContentRegionAvail().x);
      const float total_h = projector_.totalHeight();

      const size_t first_idx = projector_.findFirstVisibleRow(scroll_y);
      size_t end_idx = first_idx;
      const float visible_bottom = scroll_y + view_h;
      while (end_idx < rows.size() && rows[end_idx].y_offset <= visible_bottom) {
        ++end_idx;
      }

      const float top_spacer_h =
          (first_idx < rows.size()) ? rows[first_idx].y_offset : total_h;
      if (top_spacer_h > 0.0f) {
        ImGui::SetCursorScreenPos(content_origin);
        ImGui::Dummy(ImVec2(1.0f, top_spacer_h));
      }

      const Widgets::Search::SearchVisualContext visual_ctx{
          .client_data = ctx.client_data, .sprite_manager = ctx.sprite_manager,
          .technical_items = ctx.technical_items, .animation_mode = ctx.animation_mode,
          .elapsed_ms = ctx.elapsed_ms, .slot_colors = resolvePaletteSlotColors()};
      ImDrawList *draw_list = ImGui::GetWindowDrawList();
      const float row_min_x = content_origin.x + row_heights.padding;
      const float row_max_x =
          content_origin.x +
          std::max(row_heights.padding + 16.0f, avail_w - row_heights.padding);

      bool open_child_context_menu = false;
      bool open_group_context_menu = false;
      for (size_t row_idx = first_idx; row_idx < end_idx; ++row_idx) {
        const auto &row = rows[row_idx];
        const ImVec2 rmin(row_min_x, content_origin.y + row.y_offset);
        const ImVec2 rmax(row_max_x, content_origin.y + row.y_offset + row.height);
        renderVisibleCardRow(draw_list, *state, projector_, row_idx, row, rmin,
                             rmax, visual_ctx, context_group_idx_,
                             context_entry_idx_, open_child_context_menu,
                             open_group_context_menu, action);
      }

      const float rendered_bottom =
          (end_idx > first_idx)
              ? (rows[end_idx - 1].y_offset + rows[end_idx - 1].height)
              : top_spacer_h;
      const float bottom_spacer_h = std::max(0.0f, total_h - rendered_bottom);
      if (bottom_spacer_h > 0.0f) {
        ImGui::SetCursorScreenPos(
            ImVec2(content_origin.x, content_origin.y + rendered_bottom));
        ImGui::Dummy(ImVec2(1.0f, bottom_spacer_h));
      }

      if (open_child_context_menu) ImGui::OpenPopup(kChildContextMenuId);
      if (open_group_context_menu) ImGui::OpenPopup(kGroupContextMenuId);
      Widgets::Search::renderChildContextMenu(
          kChildContextMenuId, *state, projector_, context_group_idx_,
          context_entry_idx_, action);
      Widgets::Search::renderGroupContextMenu(
          kGroupContextMenuId, *state, projector_, context_group_idx_, action);
    }
  }
  ImGui::EndChild();
}

void SearchResultsPanel::handleKeyboardNavigation(
    SearchSessionState &state, const RowHeights &row_heights,
    SearchResultsPanelAction &action) {
  const ImGuiIO &io = ImGui::GetIO();
  if (io.KeyAlt) return;

  if (!io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    if (state.selectedEntryCount() > 1u) {
      if (state.selected_group_idx >= 0 && state.selected_child_idx >= 0) {
        state.selectSingleEntry(static_cast<size_t>(state.selected_group_idx),
                                static_cast<size_t>(state.selected_child_idx));
      } else {
        state.clearEntrySelection();
      }
      return;
    }
    if (state.canvasPulse().active) {
      state.dismissCanvasPulse();
      return;
    }
  }

  const auto &rows = projector_.rows();
  if (rows.empty()) return;

  if (io.KeyCtrl) {
    if (!io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_A)) {
      Services::Search::selectAllVisibleChildren(state, rows);
    }
    return;
  }

  const auto current_opt = projector_.findRowForSelection(
      state.selected_group_idx, state.selected_child_idx);

  if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
    if (io.KeyShift) {
      if (const auto target = findAdjacentChildRow(rows, current_opt, 1)) {
        Services::Search::selectVisibleRange(state, rows, *target, false);
        scrollRowIntoView(rows[*target], row_heights);
      }
      return;
    }
    const size_t target =
        current_opt ? std::min(*current_opt + 1u, rows.size() - 1u) : 0u;
    selectProjectedRow(state, rows[target]);
    scrollRowIntoView(rows[target], row_heights);
    return;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
    if (io.KeyShift) {
      if (const auto target = findAdjacentChildRow(rows, current_opt, -1)) {
        Services::Search::selectVisibleRange(state, rows, *target, false);
        scrollRowIntoView(rows[*target], row_heights);
      }
      return;
    }
    const size_t target = current_opt ? (*current_opt > 0u ? *current_opt - 1u : 0u)
                                      : (rows.size() - 1u);
    selectProjectedRow(state, rows[target]);
    scrollRowIntoView(rows[target], row_heights);
    return;
  }
  if (!current_opt.has_value()) return;

  const size_t current_idx = *current_opt;
  const ProjectedResultRow &current_row = rows[current_idx];

  if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) {
    if (current_row.kind == ProjectedRowKind::GroupHeader) {
      if (projector_.isGroupExpanded(state, current_row.group_index)) {
        projector_.setGroupExpanded(state, current_row.group_index, false);
        pending_scroll_to_selection_ = true;
      }
    } else {
      state.selectGroupHeader(current_row.group_index);
      if (const auto hdr = projector_.findRowForSelection(state.selected_group_idx, -1);
          hdr.has_value()) {
        scrollRowIntoView(rows[*hdr], row_heights);
      }
    }
    return;
  }

  if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
    if (current_row.kind == ProjectedRowKind::GroupHeader) {
      if (!projector_.isGroupExpanded(state, current_row.group_index)) {
        projector_.setGroupExpanded(state, current_row.group_index, true);
      } else if (current_idx + 1u < rows.size()) {
        const ProjectedResultRow &next_row = rows[current_idx + 1u];
        if (next_row.group_index == current_row.group_index &&
            next_row.kind != ProjectedRowKind::GroupHeader) {
          selectProjectedRow(state, next_row);
          scrollRowIntoView(next_row, row_heights);
        }
      }
    }
    return;
  }

  if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
    if (current_row.kind == ProjectedRowKind::GroupHeader) {
      projector_.toggleGroupExpanded(state, current_row.group_index);
    } else if (current_row.group_index < state.groups.size() &&
               current_row.entry_index < state.groups[current_row.group_index].entries.size()) {
      action = makeJumpAction(
          state.groups[current_row.group_index].entries[current_row.entry_index]);
    }
  }
}

void SearchResultsPanel::renderStatusBar(const SearchSessionState *state,
                                         float status_bar_h,
                                         float status_line_h) const {
  std::array<char, 256> buf{};
  std::string_view text{};

  if (state == nullptr || (!state->has_completed_query && !state->progress.active)) {
    text = "No search results. Press Ctrl+F to search.";
  } else if (state->progress.active) {
    const size_t found = state->progress.matches_found;
    const auto res = std::format_to_n(buf.data(), buf.size() - 1, "Scanning... {} {}",
                                      found, found == 1 ? "match" : "matches");
    *res.out = '\0';
    text = {buf.data(), static_cast<size_t>(res.out - buf.data())};
  } else {
    const std::string_view title = state->last_query.title.empty()
                                       ? std::string_view("Results")
                                       : std::string_view(state->last_query.title);
    const auto &m = projector_.metrics();
    const char *grp_word = (m.total_groups == 1) ? "group" : "groups";
    const char *mat_word = (m.total_matches == 1) ? "match" : "matches";
    const size_t visible_selected =
        Services::Search::countVisibleSelectedEntries(*state, projector_.rows());
    auto res =
        projector_.isFilterActive()
            ? std::format_to_n(buf.data(), buf.size() - 1, "{}: {}/{} {} | {}/{} {}",
                               title, m.filtered_groups, m.total_groups, grp_word,
                               m.filtered_matches, m.total_matches, mat_word)
            : std::format_to_n(buf.data(), buf.size() - 1, "{}: {} {} | {} {}",
                               title, m.total_groups, grp_word, m.total_matches,
                               mat_word);
    char *out = res.out;
    if (visible_selected > 1u) {
      const size_t used = static_cast<size_t>(out - buf.data());
      const size_t remaining = (buf.size() - 1u > used) ? (buf.size() - 1u - used) : 0u;
      if (remaining > 0u) {
        out = std::format_to_n(out, remaining, " | {} selected", visible_selected).out;
      }
    }
    *out = '\0';
    text = {buf.data(), static_cast<size_t>(out - buf.data())};
  }

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  const bool bar_open = ImGui::BeginChild(
      kStatusBarChildId, ImVec2(0.0f, status_bar_h), ImGuiChildFlags_None,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();

  if (bar_open) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float text_y =
        std::max(0.0f, std::floor((status_bar_h - status_line_h) * 0.5f));
    ImGui::SetCursorPosY(text_y);
    const float status_avail_w = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered() &&
        ImGui::CalcTextSize(text.data(), text.data() + text.size()).x > status_avail_w) {
      ImGui::BeginTooltip();
      ImGui::TextUnformatted(text.data(), text.data() + text.size());
      ImGui::EndTooltip();
    }
  }
  ImGui::EndChild();
}

} // namespace MapEditor::UI::Panels
