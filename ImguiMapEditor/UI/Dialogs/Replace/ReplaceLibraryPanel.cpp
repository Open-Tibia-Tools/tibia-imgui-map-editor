#include "UI/Dialogs/Replace/ReplaceLibraryPanel.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Replace/ReplaceGridSlotVisuals.h"
#include "UI/Utils/ToolbarButtons.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>
#include <unordered_set>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
namespace BH = Brushes::Helpers;

[[nodiscard]] uint64_t hashItemIdsQuick(std::span<const uint16_t> ids) noexcept {
  uint64_t h = 14695981039346656037ULL ^ ids.size();
  h *= 1099511628211ULL;
  if (ids.empty()) {
    return h;
  }
  const size_t step =
      ids.size() <= 32u ? 1u : std::max<size_t>(1u, ids.size() / 32u);
  for (size_t i = 0u; i < ids.size(); i += step) {
    h = (h ^ ids[i]) * 1099511628211ULL;
  }
  return (h ^ ids.back()) * 1099511628211ULL;
}

void resolveScopedBrushes(const Brushes::BrushRegistry *registry,
                          std::span<const Core::BrushId> brush_ids,
                          std::vector<const Brushes::IBrush *> &out) {
  out.clear();
  if (!registry || brush_ids.empty()) {
    return;
  }
  out.reserve(brush_ids.size());
  for (const Core::BrushId bid : brush_ids) {
    if (const Brushes::IBrush *b = registry->getBrushById(bid)) {
      out.push_back(b);
    }
  }
}

} // namespace

void ReplaceLibraryPanel::ScopedBrushPaneState::clearBrushes() noexcept {
  resolved_brushes.clear();
  selected_brush = nullptr;
  last_related_brush = nullptr;
  related_item_ids.clear();
  last_scope_items_ptr = nullptr;
  last_scope_items_size = 0u;
  last_scope_items_hash = 0u;
  brushes_grid.reset();
  related_grid.reset();
}

void ReplaceLibraryPanel::ScopedBrushPaneState::resetSession() noexcept {
  clearBrushes();
  items_grid.reset();
}

bool ReplaceLibraryPanel::ScopedBrushPaneState::clearMultiSelection() noexcept {
  bool cleared = false;
  if (items_grid.hasMultiSelection()) {
    items_grid.clearSelection();
    cleared = true;
  }
  if (related_grid.hasMultiSelection()) {
    related_grid.clearSelection();
    cleared = true;
  }
  return cleared;
}

void ReplaceLibraryPanel::clearBrushReferences() noexcept {
  catalog_cache_.clear();
  last_brush_registry_ = nullptr;
  last_brush_epoch_ = 0u;
  cached_brushes_.clear();
  for (auto &bucket : category_buckets_) {
    bucket.clear();
  }
  selected_category_ = -1;
  selected_brush_ = nullptr;
  related_item_ids_.clear();
  items_grid_.reset();
  brushes_grid_.reset();
  related_grid_.reset();
  viewport_pane_.clearBrushes();
  selection_pane_.clearBrushes();
}

void ReplaceLibraryPanel::resetSessionState() noexcept {
  viewport_lazy_requested_ = false;
  items_grid_.reset();
  viewport_pane_.resetSession();
  selection_pane_.resetSession();
}

bool ReplaceLibraryPanel::clearMultiSelection() noexcept {
  bool cleared = false;
  if (items_grid_.hasMultiSelection()) {
    items_grid_.clearSelection();
    cleared = true;
  }
  if (related_grid_.hasMultiSelection()) {
    related_grid_.clearSelection();
    cleared = true;
  }
  if (viewport_pane_.clearMultiSelection()) cleared = true;
  if (selection_pane_.clearMultiSelection()) cleared = true;
  return cleared;
}

void ReplaceLibraryPanel::syncToolbarFromSettings(
    const ReplaceDialogViewSettings &settings) {
  toolbar_.tile_size = normalizeReplaceTileSize(settings.library_tile_size);
  toolbar_.grid_spacing =
      Services::normalizePaletteGridSpacing(settings.library_grid_spacing);
  toolbar_.show_labels = settings.library_show_labels;
  toolbar_.show_brush_indicator = settings.library_show_brush_indicator;
}

void ReplaceLibraryPanel::syncSettingsFromToolbar(
    ReplaceDialogViewSettings &settings) const {
  settings.library_tile_size = normalizeReplaceTileSize(toolbar_.tile_size);
  settings.library_grid_spacing =
      Services::normalizePaletteGridSpacing(toolbar_.grid_spacing);
  settings.library_show_labels = toolbar_.show_labels;
  settings.library_show_brush_indicator = toolbar_.show_brush_indicator;
}

void ReplaceLibraryPanel::syncBrushCatalogIfNeeded(
    const ReplaceDialogRenderContext &ctx) {
  if (ctx.brush_registry == last_brush_registry_ &&
      ctx.brush_epoch == last_brush_epoch_) {
    return;
  }

  last_brush_registry_ = ctx.brush_registry;
  last_brush_epoch_ = ctx.brush_epoch;
  cached_brushes_.clear();
  for (auto &bucket : category_buckets_) {
    bucket.clear();
  }

  if (!ctx.brush_registry) {
    selected_category_ = -1;
    selected_brush_ = nullptr;
    related_item_ids_.clear();
    return;
  }

  const auto all = ctx.brush_registry->getAllBrushes();
  cached_brushes_.reserve(all.size());
  std::unordered_set<const Brushes::IBrush *> seen;
  seen.reserve(all.size());

  // Key strictly by const IBrush* (never deduplicate by lookId - D12/Q15 fix).
  for (const Brushes::IBrush *brush : all) {
    if (!BH::isUsableCatalogBrush(brush, true)) {
      continue;
    }
    const int bucket_idx = BH::brushCatalogBucketIndex(brush, true);
    if (bucket_idx < 0 ||
        static_cast<size_t>(bucket_idx) >= kBrushBucketCount) {
      continue;
    }
    if (seen.insert(brush).second) {
      cached_brushes_.push_back(brush);
      category_buckets_[static_cast<size_t>(bucket_idx)].push_back(brush);
    }
  }

  std::stable_sort(cached_brushes_.begin(), cached_brushes_.end(),
                   BH::compareCatalogBrushesCanonical);
  for (auto &bucket : category_buckets_) {
    std::stable_sort(bucket.begin(), bucket.end(),
                     BH::compareCatalogBrushesWithinBucket);
  }

  if (selected_category_ >= 0 &&
      (static_cast<size_t>(selected_category_) >= kBrushBucketCount ||
       category_buckets_[static_cast<size_t>(selected_category_)].empty())) {
    selected_category_ = -1;
  }

  if (selected_brush_ && !seen.contains(selected_brush_)) {
    selected_brush_ = nullptr;
    related_item_ids_.clear();
  } else if (selected_brush_) {
    rebuildRelatedItemsForSelectedBrush();
  }
}

void ReplaceLibraryPanel::rebuildRelatedItemsForSelectedBrush() {
  collectBrushOwnedItemIds(selected_brush_, {}, related_item_ids_);
}

void ReplaceLibraryPanel::renderItemsTab(const ReplaceDialogRenderContext &ctx,
                                         ReplaceDialogViewSettings &settings,
                                         bool *settings_dirty_out,
                                         ReplaceActionList &actions_out) {
  catalog_cache_.syncSourceIfNeeded({
      .clientData = ctx.client_data,
      .technicalItems = ctx.technical_items,
      .brushRegistry = ctx.brush_registry,
      .populateDisplayMetadata = false,
  });
  if (ctx.client_data && catalog_cache_.hasPendingSpriteChecks()) {
    catalog_cache_.drainPendingSpriteChecks(
        ctx.client_data->getSpriteSource().get(), 2.0);
  }

  const float frame_h = ImGui::GetFrameHeight();
  const size_t hidden_count = catalog_cache_.hiddenEmptyCount();
  std::array<char, 96> toggle_tip{};
  *std::format_to_n(toggle_tip.data(), toggle_tip.size() - 1u,
                    "Hide empty/placeholder items ({} hidden)", hidden_count)
       .out = '\0';
  if (Utils::RenderSquareIconButton(
          "hide_empty_items", ICON_FA_EYE_SLASH, toggle_tip.data(),
          settings.library_hide_empty_items, false, SC::INFO, frame_h)) {
    settings.library_hide_empty_items = !settings.library_hide_empty_items;
    if (settings_dirty_out) {
      *settings_dirty_out = true;
    }
  }

  const std::span<const uint16_t> visible_ids =
      catalog_cache_.visibleItemIds(settings.library_hide_empty_items);
  ImGui::SameLine(0.0f, 8.0f);
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 64> count_buf{};
    if (settings.library_hide_empty_items && hidden_count > 0u &&
        ImGui::GetContentRegionAvail().x >= 165.0f) {
      *std::format_to_n(count_buf.data(), count_buf.size() - 1u,
                        "{} items ({} hidden)", visible_ids.size(),
                        hidden_count)
           .out = '\0';
    } else {
      *std::format_to_n(count_buf.data(), count_buf.size() - 1u, "{} items",
                        visible_ids.size())
           .out = '\0';
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(SC::MutedText(), "%s", count_buf.data());
  }

  uint16_t clicked = 0u;
  items_grid_.renderItems("##LibraryItemsGrid", ctx, toolbar_, visible_ids,
                          true, "No client items loaded.", &clicked,
                          &actions_out);
  if (clicked != 0u) {
    actions_out.push_back(SelectSuggestionSourceAction{clicked});
  }
}

void ReplaceLibraryPanel::renderBrushesTab(
    const ReplaceDialogRenderContext &ctx, ReplaceDialogViewSettings &settings,
    bool *settings_dirty_out, ReplaceActionList &actions_out) {
  syncBrushCatalogIfNeeded(ctx);
  ReplaceBrushSplitPane::renderCategoryDropdown(
      selected_category_, cached_brushes_.size(), category_buckets_);

  const std::span<const Brushes::IBrush *const> active_brushes =
      (selected_category_ >= 0 &&
       static_cast<size_t>(selected_category_) < kBrushBucketCount)
          ? std::span<const Brushes::IBrush *const>(
                category_buckets_[static_cast<size_t>(selected_category_)])
          : std::span<const Brushes::IBrush *const>(cached_brushes_);

  const std::string_view q =
      MapEditor::Utils::trimAsciiWhitespace(toolbar_.filterText());
  std::array<char, 160> empty_buf{};
  std::string_view empty_msg = "No brushes available.";
  bool reset_to_all = false;
  bool *reset_ptr = nullptr;
  const char *reset_lbl = nullptr;
  if (selected_category_ >= 0 &&
      static_cast<size_t>(selected_category_) < kBrushBucketCount &&
      !q.empty()) {
    const char *cat_name =
        BH::kReplaceCatalogBucketSpecs[static_cast<size_t>(selected_category_)]
            .display_name;
    const auto res = std::format_to_n(empty_buf.data(), empty_buf.size() - 1u,
                                      "No {} brushes match '{}'", cat_name, q);
    *res.out = '\0';
    empty_msg = std::string_view(
        empty_buf.data(), static_cast<size_t>(res.out - empty_buf.data()));
    reset_ptr = &reset_to_all;
    reset_lbl = "Search All Brushes";
  }

  const Brushes::IBrush *prev_selected = selected_brush_;
  brush_split_pane_.render(
      {.id_prefix = "all_brushes_split",
       .ctx = &ctx,
       .toolbar = &toolbar_,
       .settings = &settings,
       .settings_dirty_out = settings_dirty_out,
       .brushes_grid = &brushes_grid_,
       .related_grid = &related_grid_,
       .brushes = active_brushes,
       .selected_brush_in_out = &selected_brush_,
       .related_item_ids = related_item_ids_,
       .drag_scope_filter_sorted = {},
       .empty_brushes_msg = empty_msg,
       .empty_related_msg =
           selected_brush_ ? "Selected brush has no related items."
                           : "Select a brush above to inspect related items.",
       .reset_category_clicked_out = reset_ptr,
       .reset_category_label = reset_lbl},
      actions_out);

  if (selected_brush_ != prev_selected) {
    rebuildRelatedItemsForSelectedBrush();
  }
  if (reset_to_all) {
    selected_category_ = -1;
  }
}

void ReplaceLibraryPanel::renderScopedTab(
    const char *id_prefix, std::string_view scope_name,
    bool show_refresh_button, const ReplaceDialogRenderContext &ctx,
    ReplaceDialogViewSettings &settings, bool *settings_dirty_out,
    std::span<const uint16_t> scope_items,
    std::span<const Core::BrushId> scope_brush_ids, ScopedBrushPaneState &pane,
    std::string_view empty_items_msg, std::string_view empty_brushes_msg,
    ReplaceActionList &actions_out) {
  resolveScopedBrushes(ctx.brush_registry, scope_brush_ids,
                       pane.resolved_brushes);
  if (pane.selected_brush &&
      std::find(pane.resolved_brushes.begin(), pane.resolved_brushes.end(),
                pane.selected_brush) == pane.resolved_brushes.end()) {
    pane.selected_brush = nullptr;
    pane.last_related_brush = nullptr;
    pane.related_item_ids.clear();
  }

  const uint64_t scope_hash = hashItemIdsQuick(scope_items);
  if (pane.selected_brush != pane.last_related_brush ||
      pane.last_scope_items_ptr != scope_items.data() ||
      pane.last_scope_items_size != scope_items.size() ||
      pane.last_scope_items_hash != scope_hash) {
    pane.last_related_brush = pane.selected_brush;
    pane.last_scope_items_ptr = scope_items.data();
    pane.last_scope_items_size = scope_items.size();
    pane.last_scope_items_hash = scope_hash;
    collectBrushOwnedItemIds(pane.selected_brush, scope_items,
                             pane.related_item_ids);
  }

  const float frame_h = ImGui::GetFrameHeight();
  const float avail_w = ImGui::GetContentRegionAvail().x;
  const float row_right_x = ImGui::GetCursorPosX() + avail_w;
  bool brushes_active = (pane.sub_tab == ScopeSubTab::Brushes);
  ReplaceBrushSplitPane::renderScopeSubTabPill(
      id_prefix, brushes_active, scope_items.size(),
      pane.resolved_brushes.size(), scope_name, avail_w >= 230.0f, frame_h);
  pane.sub_tab = brushes_active ? ScopeSubTab::Brushes : ScopeSubTab::Items;

  const float right_w =
      show_refresh_button ? (frame_h * 2.0f + 4.0f) : frame_h;
  const float target_x = row_right_x - right_w;
  const float prev_right_x =
      ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX();
  if (target_x >= prev_right_x + 4.0f) {
    ImGui::SameLine();
    ImGui::SetCursorPosX(target_x);
  } else {
    ImGui::SameLine(0.0f, 4.0f);
  }

  ImGui::PushID(id_prefix);
  if (show_refresh_button) {
    if (Utils::RenderSquareIconButton("refresh_scope", ICON_FA_ARROWS_ROTATE,
                                      "Refresh items and brushes in viewport",
                                      false, false, SC::INFO, frame_h)) {
      actions_out.push_back(RefreshViewportLibraryAction{});
    }
    ImGui::SameLine(0.0f, 4.0f);
  }

  if (pane.sub_tab == ScopeSubTab::Items) {
    std::array<char, 80> add_tip{};
    *std::format_to_n(add_tip.data(), add_tip.size() - 1u,
                      "Add all {} items as rules", scope_name)
         .out = '\0';
    if (Utils::RenderSquareIconButton("add_all_scope", ICON_FA_SQUARE_PLUS,
                                      add_tip.data(), false,
                                      scope_items.empty(), SC::INFO, frame_h)) {
      actions_out.push_back(AddAllLibraryItemsAsRulesAction{
          std::vector<uint16_t>(scope_items.begin(), scope_items.end())});
    }
  } else {
    std::array<char, 96> add_tip{};
    if (pane.selected_brush && !pane.related_item_ids.empty()) {
      *std::format_to_n(add_tip.data(), add_tip.size() - 1u,
                        "Add {} {} of '{}' in {} as rules",
                        pane.related_item_ids.size(),
                        pane.related_item_ids.size() == 1u ? "item" : "items",
                        pane.selected_brush->getName(), scope_name)
           .out = '\0';
    } else {
      *std::format_to_n(add_tip.data(), add_tip.size() - 1u,
                        "Select a brush to add its {} items as rules",
                        scope_name)
           .out = '\0';
    }
    if (Utils::RenderSquareIconButton("add_brush_scope_items",
                                      ICON_FA_SQUARE_PLUS, add_tip.data(),
                                      false, pane.related_item_ids.empty(),
                                      SC::INFO, frame_h)) {
      actions_out.push_back(AddRuleSourcesAction{pane.related_item_ids});
    }
  }
  ImGui::PopID();

  if (pane.sub_tab == ScopeSubTab::Items) {
    uint16_t clicked = 0u;
    std::array<char, 48> grid_id{};
    *std::format_to_n(grid_id.data(), grid_id.size() - 1u, "##{}ItemsGrid",
                      id_prefix)
         .out = '\0';
    pane.items_grid.renderItems(grid_id.data(), ctx, toolbar_, scope_items,
                                true, empty_items_msg, &clicked, &actions_out);
    if (clicked != 0u) {
      actions_out.push_back(SelectSuggestionSourceAction{clicked});
    }
  } else {
    const Brushes::IBrush *prev = pane.selected_brush;
    std::array<char, 96> empty_rel{};
    if (pane.selected_brush) {
      *std::format_to_n(empty_rel.data(), empty_rel.size() - 1u,
                        "Selected brush has no items in {}.", scope_name)
           .out = '\0';
    } else {
      *std::format_to_n(empty_rel.data(), empty_rel.size() - 1u,
                        "Select a brush above to inspect its {} items.",
                        scope_name)
           .out = '\0';
    }
    brush_split_pane_.render(
        {.id_prefix = id_prefix,
         .ctx = &ctx,
         .toolbar = &toolbar_,
         .settings = &settings,
         .settings_dirty_out = settings_dirty_out,
         .brushes_grid = &pane.brushes_grid,
         .related_grid = &pane.related_grid,
         .brushes = pane.resolved_brushes,
         .selected_brush_in_out = &pane.selected_brush,
         .related_item_ids = pane.related_item_ids,
         .drag_scope_filter_sorted = scope_items,
         .empty_brushes_msg = empty_brushes_msg,
         .empty_related_msg = empty_rel.data()},
        actions_out);
    if (pane.selected_brush != prev) {
      pane.last_related_brush = pane.selected_brush;
      collectBrushOwnedItemIds(pane.selected_brush, scope_items,
                               pane.related_item_ids);
    }
  }
}

void ReplaceLibraryPanel::render(const ReplaceDialogRenderContext &ctx,
                                 ReplaceDialogViewSettings &settings,
                                 bool *settings_dirty_out,
                                 ReplaceActionList &actions_out) {
  syncToolbarFromSettings(settings);

  {
    Typography::ScopedFont hdr_font(Typography::Role::Body,
                                    Typography::Weight::Bold);
    ImGui::TextColored(SC::HeaderText(), "ITEM LIBRARY");
  }

  bool prefs_changed = false;
  renderReplaceGridToolbar("lib_toolbar", toolbar_, false, &prefs_changed);
  if (prefs_changed) {
    syncSettingsFromToolbar(settings);
    if (settings_dirty_out) {
      *settings_dirty_out = true;
    }
  }

  if (ImGui::BeginTabBar("##ReplaceLibraryTabs")) {
    if (ImGui::BeginTabItem("Items")) {
      renderItemsTab(ctx, settings, settings_dirty_out, actions_out);
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Brushes")) {
      renderBrushesTab(ctx, settings, settings_dirty_out, actions_out);
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Viewport")) {
      if (!viewport_lazy_requested_ && ctx.viewport_items.empty()) {
        viewport_lazy_requested_ = true;
        actions_out.push_back(RefreshViewportLibraryAction{});
      }
      renderScopedTab(
          "viewport_scope", "viewport", true, ctx, settings, settings_dirty_out,
          ctx.viewport_items, ctx.viewport_brushes, viewport_pane_,
          "No items found in viewport. Click Refresh to rescan.",
          "No brushes found in viewport. Click Refresh to rescan.",
          actions_out);
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Selection")) {
      renderScopedTab(
          "selection_scope", "selection", false, ctx, settings,
          settings_dirty_out, ctx.selection_items, ctx.selection_brushes,
          selection_pane_, "No items in current map selection.",
          "No brushes in current map selection.", actions_out);
      ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
  }
}

} // namespace MapEditor::UI::Dialogs
