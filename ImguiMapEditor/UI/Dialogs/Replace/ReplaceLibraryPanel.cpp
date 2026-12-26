#include "UI/Dialogs/Replace/ReplaceLibraryPanel.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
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

[[nodiscard]] bool isLibraryBrushType(Brushes::BrushType type) noexcept {
  using Brushes::BrushType;
  switch (type) {
  case BrushType::Ground:
  case BrushType::Wall:
  case BrushType::WallDecoration:
  case BrushType::Table:
  case BrushType::Carpet:
  case BrushType::Door:
  case BrushType::Doodad:
  case BrushType::Border:
  case BrushType::OptionalBorder:
    return true;
  case BrushType::Raw:
  case BrushType::Creature:
  case BrushType::Spawn:
  case BrushType::House:
  case BrushType::HouseExit:
  case BrushType::Waypoint:
  case BrushType::TownTemple:
  case BrushType::Flag:
  case BrushType::Zone:
  case BrushType::Eraser:
  case BrushType::Placeholder:
  default:
    return false;
  }
}

} // namespace

void ReplaceLibraryPanel::clearBrushReferences() noexcept {
  last_brush_registry_ = nullptr;
  last_brush_epoch_ = 0u;
  cached_brushes_.clear();
  selected_brush_ = nullptr;
  related_item_ids_.clear();
  brushes_grid_.reset();
  related_grid_.reset();
}

void ReplaceLibraryPanel::resetSessionState() noexcept {
  viewport_lazy_requested_ = false;
  items_grid_.reset();
  viewport_grid_.reset();
  selection_grid_.reset();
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

  if (!ctx.brush_registry) {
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
    if (!brush || !isLibraryBrushType(brush->getType())) {
      continue;
    }
    if (seen.insert(brush).second) {
      cached_brushes_.push_back(brush);
    }
  }

  std::stable_sort(cached_brushes_.begin(), cached_brushes_.end(),
                   [](const Brushes::IBrush *a, const Brushes::IBrush *b) {
                     return MapEditor::Utils::compareIgnoreCaseAscii(
                                a->getName(), b->getName()) < 0;
                   });

  if (selected_brush_ && !seen.contains(selected_brush_)) {
    selected_brush_ = nullptr;
    related_item_ids_.clear();
  } else if (selected_brush_) {
    rebuildRelatedItemsForSelectedBrush();
  }
}

void ReplaceLibraryPanel::rebuildRelatedItemsForSelectedBrush() {
  related_item_ids_.clear();
  if (!selected_brush_) {
    return;
  }

  std::vector<uint16_t> raw_ids;
  selected_brush_->collectOwnedItemIds(raw_ids);
  const uint16_t preview_id = selected_brush_->getPreviewItemId();
  if (preview_id != 0u) {
    raw_ids.push_back(preview_id);
  }

  std::unordered_set<uint16_t> seen;
  seen.reserve(raw_ids.size());
  related_item_ids_.reserve(raw_ids.size());
  for (const uint16_t id : raw_ids) {
    if (id >= 100u && seen.insert(id).second) {
      related_item_ids_.push_back(id);
    }
  }
}

void ReplaceLibraryPanel::renderBrushesTab(
    const ReplaceDialogRenderContext &ctx, ReplaceDialogViewSettings &settings,
    bool *settings_dirty_out, ReplaceActionList &actions_out) {
  syncBrushCatalogIfNeeded(ctx);

  const float total_h = std::max(140.0f, ImGui::GetContentRegionAvail().y);
  constexpr float kSplitterH = 6.0f;
  const float min_pane_h = 72.0f;
  const float top_h = std::clamp(total_h * brush_split_ratio_, min_pane_h,
                                 std::max(min_pane_h, total_h - min_pane_h - kSplitterH));

  const Brushes::IBrush *prev_selected = selected_brush_;
  if (ImGui::BeginChild("##BrushesTopPane", ImVec2(0.0f, top_h),
                        ImGuiChildFlags_None)) {
    brushes_grid_.renderBrushes("##LibraryBrushesGrid", ctx, toolbar_,
                                cached_brushes_, "No brushes available.",
                                &selected_brush_);
  }
  ImGui::EndChild();

  if (selected_brush_ != prev_selected) {
    rebuildRelatedItemsForSelectedBrush();
  }

  // Horizontal splitter between Brushes and Related Items
  ImGui::InvisibleButton("##BrushPaneSplitter", ImVec2(-1.0f, kSplitterH));
  const bool splitter_hovered = ImGui::IsItemHovered();
  const bool splitter_active = ImGui::IsItemActive();
  if (splitter_hovered || splitter_active) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  }
  if (splitter_active && total_h > 1.0f) {
    brush_split_ratio_ =
        std::clamp(brush_split_ratio_ + ImGui::GetIO().MouseDelta.y / total_h,
                   0.20f, 0.80f);
  }
  {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 s_min = ImGui::GetItemRectMin();
    const ImVec2 s_max = ImGui::GetItemRectMax();
    const float mid_y = (s_min.y + s_max.y) * 0.5f;
    const ImU32 line_col =
        (splitter_hovered || splitter_active)
            ? ImGui::ColorConvertFloat4ToU32(SC::InfoText())
            : ImGui::GetColorU32(ImGuiCol_Border);
    dl->AddLine(ImVec2(s_min.x + 8.0f, mid_y), ImVec2(s_max.x - 8.0f, mid_y),
                line_col, (splitter_hovered || splitter_active) ? 2.0f : 1.0f);
  }

  // Bottom pane: Related Items + Auto-Match + P10 Strict doors toggle
  if (ImGui::BeginChild("##BrushesBottomPane", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_None)) {
    const float frame_h = ImGui::GetFrameHeight();
    {
      Typography::ScopedFont small_bold(Typography::Role::Small,
                                        Typography::Weight::Bold);
      std::array<char, 64> hdr{};
      *std::format_to_n(hdr.data(), hdr.size() - 1u, "Related Items ({})",
                        related_item_ids_.size())
           .out = '\0';
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(SC::HeaderText(), "%s", hdr.data());
    }

    // Right-aligned P10 Strict doors checkbox + square Auto-Match button
    const char *strict_lbl = "Strict doors";
    float strict_w = 0.0f;
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      strict_w = ImGui::CalcTextSize(strict_lbl).x + ImGui::GetFrameHeight() +
                 ImGui::GetStyle().ItemInnerSpacing.x;
    }
    const float right_w = strict_w + 6.0f + frame_h;
    const float line_start_x = ImGui::GetCursorPosX();
    const float target_x =
        line_start_x + ImGui::GetContentRegionAvail().x - right_w;
    const float prev_right_x =
        ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX();
    if (target_x >= prev_right_x + 6.0f) {
      ImGui::SameLine();
      ImGui::SetCursorPosX(target_x);
    } else {
      ImGui::SetCursorPosX(std::max(line_start_x, target_x));
    }

    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      if (ImGui::Checkbox(strict_lbl, &settings.strict_door_matching)) {
        if (settings_dirty_out) {
          *settings_dirty_out = true;
        }
      }
      Utils::SetTooltipOnHover(
          "Strict doors: leave doors unmatched if the target wall has no "
          "matching door type instead of falling back to plain wall segments");
    }

    ImGui::SameLine(0.0f, 6.0f);
    if (Utils::RenderSquareIconButton(
            "auto_match_brush", ICON_FA_WAND_MAGIC_SPARKLES,
            selected_brush_
                ? "Auto-Match: fill unmatched rules with items from this brush"
                : "Select a brush above to enable Auto-Match",
            false, selected_brush_ == nullptr, SC::INFO, frame_h)) {
      actions_out.push_back(AutoMatchBrushAction{
          .target_brush = selected_brush_,
          .options =
              Domain::Replace::AutoMatchOptions{
                  .strict_door_matching = settings.strict_door_matching,
                  .enable_extended_brushes = true,
              },
      });
    }

    uint16_t clicked_related = 0u;
    related_grid_.renderItems(
        "##LibraryRelatedItemsGrid", ctx, toolbar_, related_item_ids_, true,
        selected_brush_ ? "Selected brush has no related items."
                        : "Select a brush above to inspect related items.",
        &clicked_related);
    if (clicked_related != 0u) {
      actions_out.push_back(SelectSuggestionSourceAction{clicked_related});
    }
  }
  ImGui::EndChild();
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

  const float frame_h = ImGui::GetFrameHeight();
  if (ImGui::BeginTabBar("##ReplaceLibraryTabs")) {
    if (ImGui::BeginTabItem("Items")) {
      uint16_t clicked = 0u;
      items_grid_.renderItems("##LibraryItemsGrid", ctx, toolbar_, ctx.all_items,
                              true, "No client items loaded.", &clicked);
      if (clicked != 0u) {
        actions_out.push_back(SelectSuggestionSourceAction{clicked});
      }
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

      if (Utils::RenderSquareIconButton("refresh_viewport",
                                        ICON_FA_ARROWS_ROTATE,
                                        "Refresh items visible in viewport",
                                        false, false, SC::INFO, frame_h)) {
        actions_out.push_back(RefreshViewportLibraryAction{});
      }
      ImGui::SameLine(0.0f, 4.0f);
      if (Utils::RenderSquareIconButton(
              "add_all_viewport", ICON_FA_SQUARE_PLUS,
              "Add all viewport items as rules", false,
              ctx.viewport_items.empty(), SC::INFO, frame_h)) {
        actions_out.push_back(AddAllLibraryItemsAsRulesAction{
            std::vector<uint16_t>(ctx.viewport_items.begin(),
                                  ctx.viewport_items.end())});
      }
      ImGui::SameLine(0.0f, 8.0f);
      {
        Typography::ScopedFont small_font(Typography::Role::Small);
        std::array<char, 48> cnt{};
        *std::format_to_n(cnt.data(), cnt.size() - 1u, "{} item(s)",
                          ctx.viewport_items.size())
             .out = '\0';
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(SC::MutedText(), "%s", cnt.data());
      }

      uint16_t clicked = 0u;
      viewport_grid_.renderItems(
          "##LibraryViewportGrid", ctx, toolbar_, ctx.viewport_items, true,
          "No items found in viewport. Click Refresh to rescan.", &clicked);
      if (clicked != 0u) {
        actions_out.push_back(SelectSuggestionSourceAction{clicked});
      }
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Selection")) {
      if (Utils::RenderSquareIconButton(
              "add_all_selection", ICON_FA_SQUARE_PLUS,
              "Add all selected items as rules", false,
              ctx.selection_items.empty(), SC::INFO, frame_h)) {
        actions_out.push_back(AddAllLibraryItemsAsRulesAction{
            std::vector<uint16_t>(ctx.selection_items.begin(),
                                  ctx.selection_items.end())});
      }
      ImGui::SameLine(0.0f, 8.0f);
      {
        Typography::ScopedFont small_font(Typography::Role::Small);
        std::array<char, 48> cnt{};
        *std::format_to_n(cnt.data(), cnt.size() - 1u, "{} item(s)",
                          ctx.selection_items.size())
             .out = '\0';
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(SC::MutedText(), "%s", cnt.data());
      }

      uint16_t clicked = 0u;
      selection_grid_.renderItems(
          "##LibrarySelectionGrid", ctx, toolbar_, ctx.selection_items, true,
          "No items in current map selection.", &clicked);
      if (clicked != 0u) {
        actions_out.push_back(SelectSuggestionSourceAction{clicked});
      }
      ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
  }
}

} // namespace MapEditor::UI::Dialogs
