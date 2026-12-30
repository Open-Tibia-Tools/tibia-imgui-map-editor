#include "UI/Dialogs/Search/FindItemDialog.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstring>
#include <format>
#include <imgui.h>
#include <string_view>
#include <tuple>
#include <utility>

#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI::Dialogs {

namespace {

namespace SC = SemanticColors;
using Domain::Search::FindItemActionSet;
using Domain::Search::FindItemDefaultAction;
using Domain::Search::FindItemPropertyFilter;
using Domain::Search::FindItemSortDir;
using Domain::Search::FindItemSortKey;
using Domain::Search::FindItemTypeFilter;

constexpr std::array<int, 5> kTileSizePresets{32, 48, 64, 96, 128};
constexpr std::array<std::pair<int, const char *>, 3> kSpacingPresets{{
    {2, "Compact (2px)"}, {4, "Normal (4px)"}, {6, "Relaxed (6px)"},
}};

void copyStringToBuffer(std::string_view src, char *dst, size_t capacity) noexcept {
  if (!dst || capacity == 0) return;
  const size_t n = std::min(src.size(), capacity - 1);
  if (n > 0) std::memcpy(dst, src.data(), n);
  dst[n] = '\0';
}

void sanitizeFinderState(Services::SearchFinderSettings &s) noexcept {
  s.tile_size = Services::normalizeSearchFinderTileSize(s.tile_size);
  s.grid_spacing = Services::normalizePaletteGridSpacing(s.grid_spacing);
  s.sort_key = Services::normalizeSearchFinderSortKey(s.sort_key);
  s.sort_dir = Services::normalizeSearchFinderSortDir(s.sort_dir);
  s.window_width = std::clamp(s.window_width, Services::SearchFinderSettings::MIN_WINDOW_WIDTH, 3840.0f);
  s.window_height = std::clamp(s.window_height, Services::SearchFinderSettings::MIN_WINDOW_HEIGHT, 2160.0f);
}

template <typename DescriptorArray, typename FilterSet, typename LockPred>
bool renderFilterCheckboxGrid(const char *table_id, const char *heading, const char *hint,
                              int id_base, const DescriptorArray &descriptors, FilterSet &filter,
                              LockPred &&lock_info) {
  ImGui::TextColored(SC::HeaderText(), "%s", heading);
  ImGui::SameLine();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextColored(SC::MutedText(), "%s", hint);
  }
  bool changed = false;
  if (ImGui::BeginTable(table_id, 2, ImGuiTableFlags_SizingStretchSame)) {
    for (size_t i = 0; i < descriptors.size(); ++i) {
      const auto &desc = descriptors[i];
      ImGui::TableNextColumn();
      ImGui::PushID(id_base + static_cast<int>(i));
      const auto [disabled, forced_val, tip] = lock_info(desc.flag);
      bool checked = disabled ? forced_val : filter.has(desc.flag);
      std::array<char, 48> lbl{};
      copyStringToBuffer(desc.label, lbl.data(), lbl.size());
      if (disabled) ImGui::BeginDisabled(true);
      if (ImGui::Checkbox(lbl.data(), &checked) && !disabled) {
        filter.set(desc.flag, checked);
        changed = true;
      }
      if (disabled) {
        ImGui::EndDisabled();
        UI::Utils::SetTooltipOnHover(tip, ImGuiHoveredFlags_AllowWhenDisabled);
      }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  return changed;
}

} // namespace

void FindItemDialog::open(const Domain::Search::FindItemOpenOptions &options,
                          const Services::AppSettings *settings) {
  options_ = options;
  is_open_ = just_opened_ = focus_search_requested_ = pending_tab_sync_ = catalog_dirty_ = true;
  escape_guard_.reset();
  results_view_.reset();
  query_ = {};
  ui_state_ = {};

  Domain::Search::FindItemSelectionKey restored_sel = std::monostate{};
  if (options_.action_set == FindItemActionSet::SearchAndSelect) {
    const Services::SearchFinderSettings *src =
        settings ? &settings->searchFinder : (has_session_state_ ? &session_state_ : nullptr);
    if (src != nullptr) {
      ui_state_ = *src;
      sanitizeFinderState(ui_state_);
      query_.text = ui_state_.query_text;
      query_.type_filter = FindItemTypeFilter::fromRaw(ui_state_.type_filter_bits);
      query_.prop_filter = FindItemPropertyFilter::fromRaw(ui_state_.property_filter_bits);
      query_.sort_key = static_cast<FindItemSortKey>(ui_state_.sort_key);
      query_.sort_dir = static_cast<FindItemSortDir>(ui_state_.sort_dir);
      if (!ui_state_.selected_creature_name.empty()) {
        restored_sel = MapEditor::Utils::toLowerAscii(ui_state_.selected_creature_name);
      } else if (ui_state_.selected_server_id > 0) {
        restored_sel = ui_state_.selected_server_id;
      }
    }
  }
  enforceQueryConstraints();
  if (!options_.include_creatures && Domain::Search::isCreatureSelection(restored_sel)) {
    restored_sel = std::monostate{};
  }
  copyStringToBuffer(query_.text, query_buf_.data(), query_buf_.size());
  results_view_.setSelectedKey(std::move(restored_sel));
}

void FindItemDialog::close(Services::AppSettings *settings) {
  if (is_open_ && settings != nullptr) persistState(settings);
  is_open_ = just_opened_ = focus_search_requested_ = false;
  escape_guard_.reset();
  results_view_.reset();
  fallback_catalog_.invalidate();
  filtered_indices_.clear();
  last_client_data_ = nullptr;
  last_catalog_epoch_ = 0;
}
Services::Search::ItemCatalogService &
FindItemDialog::resolveCatalog(const FindItemDialogRenderContext &ctx) noexcept {
  return ctx.catalog_service ? *ctx.catalog_service : fallback_catalog_;
}
void FindItemDialog::enforceQueryConstraints() noexcept {
  query_.include_creatures = options_.include_creatures;
  if (options_.only_pickupables) query_.prop_filter.set(FindItemPropertyFilter::Flag::Pickupable, true);
  if (!options_.include_creatures) query_.type_filter.set(FindItemTypeFilter::Flag::Creature, false);
}
void FindItemDialog::syncCatalogIfNeeded(const FindItemDialogRenderContext &ctx,
                                         Services::Search::ItemCatalogService &catalog) {
  const uint64_t epoch = ctx.client_data ? ctx.client_data->getCatalogEpoch() : 0u;
  if (!catalog_dirty_ && ctx.client_data == last_client_data_ && epoch == last_catalog_epoch_ &&
      (ctx.client_data == nullptr || catalog.isCacheValid())) return;
  enforceQueryConstraints();
  if (ctx.client_data != nullptr) catalog.query(*ctx.client_data, query_, filtered_indices_);
  else filtered_indices_.clear();
  last_client_data_ = ctx.client_data;
  last_catalog_epoch_ = epoch;
  catalog_dirty_ = false;
  ++results_revision_;
}
void FindItemDialog::persistState(Services::AppSettings *settings, bool *settings_dirty_out) {
  if (options_.action_set != FindItemActionSet::SearchAndSelect) return;
  ui_state_.query_text = query_.text;
  ui_state_.type_filter_bits = query_.type_filter.bits;
  ui_state_.property_filter_bits = query_.prop_filter.bits;
  ui_state_.selected_server_id = 0;
  ui_state_.selected_creature_name.clear();
  if (const auto *sid = std::get_if<uint32_t>(&results_view_.selectedKey())) {
    ui_state_.selected_server_id = *sid;
  } else if (const auto *cname = std::get_if<std::string>(&results_view_.selectedKey())) {
    ui_state_.selected_creature_name = *cname;
  }
  ui_state_.sort_key = static_cast<uint8_t>(query_.sort_key);
  ui_state_.sort_dir = static_cast<uint8_t>(query_.sort_dir);
  sanitizeFinderState(ui_state_);
  session_state_ = ui_state_;
  has_session_state_ = true;
  if (settings != nullptr) {
    settings->searchFinder = ui_state_;
    settings_dirty_ = true;
    if (settings_dirty_out != nullptr) *settings_dirty_out = true;
  }
}
void FindItemDialog::resetFiltersAndQuery() {
  query_buf_[0] = '\0';
  query_.text.clear();
  query_.clearFilters();
  enforceQueryConstraints();
  catalog_dirty_ = focus_search_requested_ = true;
}
bool FindItemDialog::hasClearableCriteria() const noexcept {
  if (!query_.text.empty() || query_.type_filter.any()) return true;
  uint32_t prop_bits = query_.prop_filter.bits;
  if (options_.only_pickupables) {
    prop_bits &= ~static_cast<uint32_t>(FindItemPropertyFilter::Flag::Pickupable);
  }
  return prop_bits != 0u;
}
FindItemDialogResult
FindItemDialog::emitSelectionAction(const Services::Search::CatalogEntry &entry,
                                    bool is_select_item, bool is_confirm) {
  const uint32_t sid = entry.is_creature ? 0u : entry.server_id;
  const std::string cname = entry.is_creature ? entry.name : std::string{};
  if (is_confirm) {
    return ConfirmItemAction{options_.search_scope, entry.is_creature, sid, cname, entry.name,
                             entry.is_npc};
  }
  if (is_select_item) return SelectItemAction{entry.is_creature, sid, cname, entry.is_npc};
  return SearchMapAction{options_.search_scope, entry.is_creature, sid, cname, entry.name};
}
FindItemDialogResult FindItemDialog::emitSearchFilteredAction(
    const Services::Search::ItemCatalogService &catalog) {
  SearchFilteredAction action;
  action.search_query =
      catalog.buildFilteredSearchQuery(filtered_indices_, options_.search_scope);
  return action;
}
FindItemDialogResult FindItemDialog::triggerDefaultAction(
    const Widgets::Search::FindItemResultsViewContext &view_ctx) {
  const auto *sel = results_view_.selectedEntry(view_ctx);
  if (!sel) return std::monostate{};
  if (options_.action_set == FindItemActionSet::ConfirmOnly) return emitSelectionAction(*sel, false, true);
  return emitSelectionAction(*sel, options_.default_action == FindItemDefaultAction::SelectItem, false);
}

void FindItemDialog::renderLeftSidebar(float body_h, bool &search_input_active_out) {
  const float sidebar_w =
      std::min(340.0f, std::max(260.0f, ImGui::GetContentRegionAvail().x * 0.42f));
  if (ImGui::BeginChild("##FindItemLeftPane", ImVec2(sidebar_w, body_h), ImGuiChildFlags_None)) {
    ImGui::TextColored(SC::HeaderText(), "Search");
    const float btn_sz = ImGui::GetFrameHeight();
    constexpr float kGap = 4.0f;
    if (focus_search_requested_) {
      ImGui::SetKeyboardFocusHere();
      focus_search_requested_ = false;
    }
    ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - btn_sz - kGap));
    if (ImGui::InputTextWithHint("##FindItemQuery", "Name, SID, or CID...", query_buf_.data(),
                                 query_buf_.size())) {
      query_.text.assign(query_buf_.data());
      catalog_dirty_ = true;
    }
    search_input_active_out = ImGui::IsItemActive();
    ImGui::SameLine(0.0f, kGap);
    const bool has_criteria = hasClearableCriteria();
    if (UI::Utils::RenderSquareIconButton(
            "clear_find_query", ICON_FA_XMARK,
            has_criteria ? "Clear search and filters"
                         : "No search text or filters to clear",
            false, !has_criteria, SC::INFO, btn_sz)) {
      resetFiltersAndQuery();
    }
    ImGui::Spacing();
    if (ImGui::BeginChild("##FindItemFiltersScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
      if (renderFilterCheckboxGrid(
              "##OrFilterGrid", "OR", "(any selected type)", 0,
              Domain::Search::kFindItemTypeFilterDescriptors, query_.type_filter,
              [this](FindItemTypeFilter::Flag f) {
                return std::tuple{!options_.include_creatures && f == FindItemTypeFilter::Flag::Creature,
                                  false, "Creatures are excluded in this mode"};
              })) {
        catalog_dirty_ = true;
      }
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      if (renderFilterCheckboxGrid(
              "##AndFilterGrid", "AND", "(all selected flags)", 100,
              Domain::Search::kFindItemPropertyFilterDescriptors, query_.prop_filter,
              [this](FindItemPropertyFilter::Flag f) {
                return std::tuple{options_.only_pickupables && f == FindItemPropertyFilter::Flag::Pickupable,
                                  true, "Required when picking pickupable items"};
              })) {
        catalog_dirty_ = true;
      }
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      ImGui::TextColored(SC::HeaderText(), "Hints");
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
      if (options_.action_set == FindItemActionSet::SearchAndSelect) {
        ImGui::TextWrapped("Double left click item to search on the map");
        ImGui::TextWrapped("Double right click to select item in the tileset");
      } else {
        ImGui::TextWrapped("Double left click item to confirm selection");
      }
      ImGui::PopStyleColor(1);
    }
    ImGui::EndChild();
  }
  ImGui::EndChild();
}

void FindItemDialog::renderRightToolbar(const FindItemDialogRenderContext &ctx) {
  const float btn_sz = ImGui::GetFrameHeight();
  constexpr float kGap = 2.0f;
  auto sortMenu = [&](FindItemSortDir dir) {
    constexpr std::array<std::pair<const char *, FindItemSortKey>, 3> kItems{{
        {"By ID", FindItemSortKey::ById}, {"By Name", FindItemSortKey::ByName},
        {"Default", FindItemSortKey::Default},
    }};
    for (const auto &[label, key] : kItems) {
      const bool checked = (key == FindItemSortKey::Default)
                               ? (query_.sort_key == FindItemSortKey::Default)
                               : (query_.sort_key == key && query_.sort_dir == dir);
      if (ImGui::MenuItem(label, nullptr, checked)) {
        query_.sort_key = key;
        if (key != FindItemSortKey::Default) query_.sort_dir = dir;
        catalog_dirty_ = true;
      }
    }
  };
  const bool has_sort = (query_.sort_key != FindItemSortKey::Default);
  UI::Utils::RenderSquareMenuButton(
      "find_sort_asc", ICON_FA_ARROW_DOWN_A_Z, "Sort ascending (A-Z)", "##FindSortAscPopup",
      [&]() { sortMenu(FindItemSortDir::Ascending); },
      has_sort && query_.sort_dir == FindItemSortDir::Ascending, false, SC::INFO, btn_sz);
  ImGui::SameLine(0.0f, kGap);
  UI::Utils::RenderSquareMenuButton(
      "find_sort_desc", ICON_FA_ARROW_DOWN_Z_A, "Sort descending (Z-A)", "##FindSortDescPopup",
      [&]() { sortMenu(FindItemSortDir::Descending); },
      has_sort && query_.sort_dir == FindItemSortDir::Descending, false, SC::INFO, btn_sz);
  ImGui::SameLine(0.0f, kGap);
  if (UI::Utils::RenderSquareIconButton(
          "find_toggle_labels", ICON_FA_TAG,
          ui_state_.grid_mode ? "Toggle labels in Grid" : "Labels are always shown in List view",
          ui_state_.grid_mode && ui_state_.show_labels, !ui_state_.grid_mode, SC::INFO, btn_sz)) {
    ui_state_.show_labels = !ui_state_.show_labels;
  }
  ImGui::SameLine(0.0f, kGap);
  UI::Utils::RenderSquareMenuButton(
      "find_tile_size", ui_state_.grid_mode ? ICON_FA_MAXIMIZE : ICON_FA_LIST,
      "Tile size / View mode", "##FindTileSizePopup",
      [&]() {
        for (const int sz : kTileSizePresets) {
          std::array<char, 24> buf{};
          *std::format_to_n(buf.data(), buf.size() - 1, "{}x{}", sz, sz).out = '\0';
          if (ImGui::MenuItem(buf.data(), nullptr, ui_state_.grid_mode && ui_state_.tile_size == sz)) {
            ui_state_.tile_size = sz;
            ui_state_.grid_mode = pending_tab_sync_ = true;
          }
        }
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_FA_LIST " List", nullptr, !ui_state_.grid_mode)) {
          ui_state_.grid_mode = false;
          pending_tab_sync_ = true;
        }
      },
      false, false, SC::INFO, btn_sz);
  ImGui::SameLine(0.0f, kGap);
  if (UI::Utils::RenderSquareIconButton("find_dog_ear", ICON_FA_PAINTBRUSH, "Brush indicator (dog-ear)",
                                        ui_state_.show_brush_indicator, false, SC::INFO, btn_sz)) {
    ui_state_.show_brush_indicator = !ui_state_.show_brush_indicator;
  }
  ImGui::SameLine(0.0f, kGap);
  bool &decay_flag =
      ctx.app_settings ? ctx.app_settings->paletteShowDecayMarkers : fallback_decay_markers_;
  if (UI::Utils::RenderSquareIconButton("find_decay_markers", ICON_FA_HOURGLASS_HALF, "Decay markers",
                                        decay_flag, false, SC::INFO, btn_sz)) {
    decay_flag = !decay_flag;
    if (ctx.app_settings) {
      settings_dirty_ = true;
      if (ctx.settings_dirty_out) *ctx.settings_dirty_out = true;
    }
  }
  ImGui::SameLine(0.0f, kGap);
  UI::Utils::RenderSquareMenuButton(
      "find_grid_spacing", ICON_FA_TABLE_CELLS, "Grid spacing", "##FindGridSpacingPopup",
      [&]() {
        const int active = Services::normalizePaletteGridSpacing(ui_state_.grid_spacing);
        for (const auto &[px, label] : kSpacingPresets) {
          if (ImGui::MenuItem(label, nullptr, active == px)) ui_state_.grid_spacing = px;
        }
      },
      false, false, SC::INFO, btn_sz);
}
void FindItemDialog::renderRightPane(const FindItemDialogRenderContext &ctx,
                                     const Widgets::Search::FindItemResultsViewContext &view_ctx,
                                     float body_h,
                                     Widgets::Search::FindItemViewEvent &view_event_out) {
  if (ImGui::BeginChild("##FindItemRightPane", ImVec2(0.0f, body_h), ImGuiChildFlags_None)) {
    ImGui::TextColored(SC::HeaderText(), "Results");
    if (options_.only_pickupables) {
      ImGui::SameLine();
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(SC::MutedText(), "(Pickupable items only)");
    }
    renderRightToolbar(ctx);
    if (ImGui::BeginTabBar("##FindItemViewTabs")) {
      const auto tabFlag = [&](bool target) {
        return (pending_tab_sync_ && target) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
      };
      if (ImGui::BeginTabItem("List", nullptr, tabFlag(!ui_state_.grid_mode))) {
        if (!pending_tab_sync_ && ui_state_.grid_mode) ui_state_.grid_mode = false;
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem("Grid", nullptr, tabFlag(ui_state_.grid_mode))) {
        if (!pending_tab_sync_ && !ui_state_.grid_mode) ui_state_.grid_mode = true;
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }
    pending_tab_sync_ = false;
    auto synced_ctx = view_ctx;
    synced_ctx.options.grid_mode = ui_state_.grid_mode;
    view_event_out = results_view_.render(synced_ctx);
  }
  ImGui::EndChild();
}
void FindItemDialog::renderFooter(const Widgets::Search::FindItemResultsViewContext &view_ctx,
                                  Services::Search::ItemCatalogService &catalog,
                                  FindItemDialogResult &result_out) {
  std::array<char, 48> count_buf{};
  *std::format_to_n(count_buf.data(), count_buf.size() - 1, "Results: {}", filtered_indices_.size()).out = '\0';
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::MutedText(), "%s", count_buf.data());

  const auto *sel = results_view_.selectedEntry(view_ctx);
  const bool has_sel = (sel != nullptr);
  const bool can_emit = std::holds_alternative<std::monostate>(result_out);
  const bool in_selection = (options_.search_scope == Domain::Search::SearchScope::Selection);

  ImGui::SameLine(0.0f, 8.0f);

  if (options_.action_set == FindItemActionSet::SearchAndSelect) {
    const bool search_primary = (options_.default_action == FindItemDefaultAction::SearchMap);
    // Pattern A right-aligned cluster: [Search Filtered] [Search Map] [Select Item] [Cancel]
    const std::array<UI::Utils::ModalButtonSpec, 4> buttons{{
        {
            .label = "Search Filtered",
            .emphasis = UI::Utils::ModalButtonEmphasis::SecondaryNeutral,
            .disabled = filtered_indices_.empty(),
            .enabled_tooltip = in_selection
                                   ? "Search the selection for all items matching the current filters"
                                   : "Search the map for all items matching the current filters",
            .disabled_tooltip = "No matching items to search",
        },
        {
            .label = "Search Map",
            .emphasis = search_primary ? UI::Utils::ModalButtonEmphasis::PrimaryAccent
                                       : UI::Utils::ModalButtonEmphasis::SecondaryNeutral,
            .disabled = !has_sel,
            .enabled_tooltip = in_selection
                                   ? "Search the selection for the selected item"
                                   : "Search the map for the selected item",
            .disabled_tooltip = "Select an item first",
        },
        {
            .label = "Select Item",
            .emphasis = !search_primary ? UI::Utils::ModalButtonEmphasis::PrimaryAccent
                                        : UI::Utils::ModalButtonEmphasis::SecondaryNeutral,
            .disabled = !has_sel,
            .enabled_tooltip = "Select this item in the palette / brush",
            .disabled_tooltip = "Select an item first",
        },
        {
            .label = "Cancel",
            .emphasis = UI::Utils::ModalButtonEmphasis::SubtleDismiss,
            .enabled_tooltip = "Close without searching (Esc)",
        },
    }};
    const int clicked = UI::Utils::renderPatternAFooter(buttons, nullptr, 100.0f);
    if (can_emit) {
      if (clicked == 0) result_out = emitSearchFilteredAction(catalog);
      else if (clicked == 1 && sel) result_out = emitSelectionAction(*sel, false, false);
      else if (clicked == 2 && sel) result_out = emitSelectionAction(*sel, true, false);
      else if (clicked == 3) result_out = CancelledAction{};
    }
    return;
  }

  // ConfirmOnly Pattern A cluster: [OK] [Cancel]
  const std::array<UI::Utils::ModalButtonSpec, 2> buttons{{
      {
          .label = "OK",
          .emphasis = UI::Utils::ModalButtonEmphasis::PrimaryAccent,
          .disabled = !has_sel,
          .enabled_tooltip = "Confirm the selected item (Enter)",
          .disabled_tooltip = "Select an item first",
      },
      {
          .label = "Cancel",
          .emphasis = UI::Utils::ModalButtonEmphasis::SubtleDismiss,
          .enabled_tooltip = "Cancel selection (Esc)",
      },
  }};
  const int clicked = UI::Utils::renderPatternAFooter(buttons, nullptr, 96.0f);
  if (can_emit) {
    if (clicked == 0 && sel) result_out = emitSelectionAction(*sel, false, true);
    else if (clicked == 1) result_out = CancelledAction{};
  }
}
FindItemDialogResult FindItemDialog::render(const FindItemDialogRenderContext &ctx) {
  if (!is_open_) return std::monostate{};
  auto &catalog = resolveCatalog(ctx);
  syncCatalogIfNeeded(ctx, catalog);
  if (just_opened_) {
    ImGui::SetNextWindowSize(ImVec2(ui_state_.window_width, ui_state_.window_height), ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowFocus();
    just_opened_ = false;
  }
  ImGui::SetNextWindowSizeConstraints(
      ImVec2(Services::SearchFinderSettings::MIN_WINDOW_WIDTH, Services::SearchFinderSettings::MIN_WINDOW_HEIGHT),
      ImVec2(FLT_MAX, FLT_MAX));
  std::array<char, 128> title_buf{};
  const std::string safe_title = Utils::escapeImGuiLabel(
      options_.window_title.empty() ? std::string_view("Search for Item")
                                    : std::string_view(options_.window_title));
  *std::format_to_n(title_buf.data(), title_buf.size() - 1,
                    "{}###FindItemDialog", safe_title)
       .out = '\0';

  const Services::AppSettings defaults{};
  const Services::AppSettings &eff = ctx.app_settings ? *ctx.app_settings : defaults;
  auto makeViewCtx = [&]() {
    return Widgets::Search::FindItemResultsViewContext{
        .entries = &catalog.entries(), .filtered_indices = filtered_indices_,
        .client_data = ctx.client_data, .sprite_manager = ctx.sprite_manager,
        .brush_registry = ctx.brush_registry, .technical_items = ctx.technical_items,
        .options = {.grid_mode = ui_state_.grid_mode, .tile_size = ui_state_.tile_size,
                    .grid_spacing = ui_state_.grid_spacing, .show_labels = ui_state_.show_labels,
                    .show_brush_indicator = ui_state_.show_brush_indicator,
                    .show_decay_markers = ctx.app_settings ? ctx.app_settings->paletteShowDecayMarkers : fallback_decay_markers_,
                    .allow_right_double_click = (options_.action_set == FindItemActionSet::SearchAndSelect),
                    .animation_mode = eff.uiAnimationMode, .tooltips_enabled = eff.paletteTooltipEnabled,
                    .tooltip_delay_ms = eff.paletteTooltipDelayMs, .tooltip_tile_size = eff.paletteTooltipTileSize},
        .results_revision = results_revision_,
    };
  };
  FindItemDialogResult result = std::monostate{};
  bool open_flag = is_open_;
  if (ImGui::Begin(title_buf.data(), &open_flag, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
    const ImVec2 sz = ImGui::GetWindowSize();
    if (sz.x >= Services::SearchFinderSettings::MIN_WINDOW_WIDTH &&
        sz.y >= Services::SearchFinderSettings::MIN_WINDOW_HEIGHT) {
      ui_state_.window_width = sz.x;
      ui_state_.window_height = sz.y;
    }
    const float footer_h = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f;
    const float body_h = std::max(160.0f, ImGui::GetContentRegionAvail().y - footer_h);
    bool search_input_active = false;
    renderLeftSidebar(body_h, search_input_active);
    syncCatalogIfNeeded(ctx, catalog);
    auto view_ctx = makeViewCtx();
    results_view_.syncSelection(view_ctx);

    const bool esc_close = escape_guard_.consumeEscapeIfSafe();
    if (esc_close) {
      result = CancelledAction{};
    } else if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
               !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
      results_view_.handleNavigationKey(view_ctx, !search_input_active || query_.text.empty());
      if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
        result = triggerDefaultAction(view_ctx);
      }
    }
    ImGui::SameLine();
    Widgets::Search::FindItemViewEvent view_event = Widgets::Search::FindItemViewEvent::None;
    renderRightPane(ctx, view_ctx, body_h, view_event);
    syncCatalogIfNeeded(ctx, catalog);
    view_ctx = makeViewCtx();
    results_view_.syncSelection(view_ctx);

    if (std::holds_alternative<std::monostate>(result)) {
      const auto *sel = results_view_.selectedEntry(view_ctx);
      if (sel && view_event == Widgets::Search::FindItemViewEvent::DoubleLeftActivate) {
        result = emitSelectionAction(*sel, false, options_.action_set == FindItemActionSet::ConfirmOnly);
      } else if (sel && view_event == Widgets::Search::FindItemViewEvent::DoubleRightSelect) {
        result = emitSelectionAction(*sel, true, false);
      }
    }
    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(view_ctx, catalog, result);
  }
  ImGui::End();
  if (!open_flag && std::holds_alternative<std::monostate>(result)) result = CancelledAction{};
  if (!std::holds_alternative<std::monostate>(result)) {
    persistState(ctx.app_settings, ctx.settings_dirty_out);
    is_open_ = just_opened_ = focus_search_requested_ = false;
    escape_guard_.reset();
    results_view_.reset();
  }
  return result;
}

} // namespace MapEditor::UI::Dialogs
