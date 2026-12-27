#include "UI/Dialogs/Replace/ReplaceBrushSplitPane.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>

namespace MapEditor::UI::Dialogs {
namespace {
namespace SC = SemanticColors;
namespace BH = Brushes::Helpers;
} // namespace

void ReplaceBrushSplitPane::renderCategoryDropdown(
    int &selected_category_in_out, size_t total_brush_count,
    const std::array<std::vector<Core::BrushId>,
                     BH::kReplaceCatalogBucketSpecs.size()>
        &category_bucket_ids) {
  constexpr size_t kBucketCount = BH::kReplaceCatalogBucketSpecs.size();
  const bool is_light = SC::IsLightTheme();

  std::array<char, 80> preview_buf{};
  if (selected_category_in_out < 0 ||
      static_cast<size_t>(selected_category_in_out) >= kBucketCount) {
    *std::format_to_n(preview_buf.data(), preview_buf.size() - 1u,
                      "All Brushes ({})", total_brush_count)
         .out = '\0';
  } else {
    const size_t idx = static_cast<size_t>(selected_category_in_out);
    const auto &spec = BH::kReplaceCatalogBucketSpecs[idx];
    *std::format_to_n(preview_buf.data(), preview_buf.size() - 1u, "{} ({})",
                      spec.display_name, category_bucket_ids[idx].size())
         .out = '\0';
  }

  ImGui::SetNextItemWidth(-1.0f);
  if (ImGui::BeginCombo("##BrushCategoryCombo", preview_buf.data())) {
    std::array<char, 64> all_lbl{};
    *std::format_to_n(all_lbl.data(), all_lbl.size() - 1u, "All Brushes ({})",
                      total_brush_count)
         .out = '\0';
    const bool all_selected = (selected_category_in_out < 0);
    if (ImGui::Selectable(all_lbl.data(), all_selected)) {
      selected_category_in_out = -1;
    }
    if (all_selected) {
      ImGui::SetItemDefaultFocus();
    }
    ImGui::Separator();

    for (size_t i = 0u; i < kBucketCount; ++i) {
      const auto &bucket = category_bucket_ids[i];
      if (bucket.empty()) {
        continue;
      }
      ImGui::PushID(static_cast<int>(i));
      const auto &spec = BH::kReplaceCatalogBucketSpecs[i];
      const bool is_sel = (selected_category_in_out == static_cast<int>(i));
      const ImVec2 row_pos = ImGui::GetCursorScreenPos();
      std::array<char, 80> item_lbl{};
      *std::format_to_n(item_lbl.data(), item_lbl.size() - 1u, "    {} ({})",
                        spec.display_name, bucket.size())
           .out = '\0';
      if (ImGui::Selectable(item_lbl.data(), is_sel)) {
        selected_category_in_out = static_cast<int>(i);
      }
      if (is_sel) {
        ImGui::SetItemDefaultFocus();
      }
      const ImVec2 r_min = ImGui::GetItemRectMin();
      const ImVec2 r_max = ImGui::GetItemRectMax();
      constexpr float kDotRadius = 4.0f;
      ImGui::GetWindowDrawList()->AddCircleFilled(
          ImVec2(std::floor(row_pos.x + kDotRadius + 3.0f),
                 std::floor((r_min.y + r_max.y) * 0.5f)),
          kDotRadius,
          getDogEarColor(classifyBrushDogEarCategory(spec.type), is_light));
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
}

void ReplaceBrushSplitPane::renderScopeSubTabPill(const char *id_prefix,
                                                  bool &brushes_active_in_out,
                                                  size_t item_count,
                                                  size_t brush_count,
                                                  std::string_view scope_name,
                                                  bool show_counts,
                                                  float frame_h) {
  std::array<char, 40> items_lbl{};
  std::array<char, 40> brushes_lbl{};
  if (show_counts) {
    *std::format_to_n(items_lbl.data(), items_lbl.size() - 1u, "Items {}",
                      item_count)
         .out = '\0';
    *std::format_to_n(brushes_lbl.data(), brushes_lbl.size() - 1u, "Brushes {}",
                      brush_count)
         .out = '\0';
  } else {
    *std::format_to_n(items_lbl.data(), items_lbl.size() - 1u, "Items").out =
        '\0';
    *std::format_to_n(brushes_lbl.data(), brushes_lbl.size() - 1u, "Brushes")
         .out = '\0';
  }

  ImGui::PushID(id_prefix);
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float pad_x = ImGui::GetStyle().FramePadding.x * 2.0f + 4.0f;
    const float w_items = ImGui::CalcTextSize(items_lbl.data()).x + pad_x;
    const float w_brushes = ImGui::CalcTextSize(brushes_lbl.data()).x + pad_x;
    const ImVec4 inactive_bg = SC::FieldTint(SC::MUTED, 0.12f);

    auto drawSeg = [&](const char *lbl, float w, bool active, size_t cnt,
                       const char *noun_s, const char *noun_p) {
      const ImVec4 bg = active ? SC::INFO : inactive_bg;
      const ImVec4 fg =
          active ? SC::AccentButtonText(SC::INFO) : SC::BadgeMutedText();
      ImGui::PushStyleColor(ImGuiCol_Button, bg);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            active ? SC::Lighten(SC::INFO, 0.08f)
                                   : SC::FieldTint(SC::INFO, 0.18f));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                            active ? SC::Darken(SC::INFO, 0.08f)
                                   : SC::FieldTint(SC::INFO, 0.28f));
      ImGui::PushStyleColor(ImGuiCol_Text, fg);
      const bool clicked = ImGui::Button(lbl, ImVec2(w, frame_h));
      ImGui::PopStyleColor(4);

      std::array<char, 96> tip{};
      *std::format_to_n(tip.data(), tip.size() - 1u, "Show {} {} in {}", cnt,
                        cnt == 1u ? noun_s : noun_p, scope_name)
           .out = '\0';
      Utils::SetTooltipOnHover(tip.data());
      return clicked;
    };

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 2.0f);
    if (drawSeg(items_lbl.data(), w_items, !brushes_active_in_out, item_count,
                "item", "items")) {
      brushes_active_in_out = false;
    }
    ImGui::SameLine(0.0f, 1.0f);
    if (drawSeg(brushes_lbl.data(), w_brushes, brushes_active_in_out,
                brush_count, "brush", "brushes")) {
      brushes_active_in_out = true;
    }
    ImGui::PopStyleVar(1);
  }
  ImGui::PopID();
}

void ReplaceBrushSplitPane::render(const RenderParams &p,
                                   ReplaceActionList &actions_out) {
  if (!p.ctx || !p.toolbar || !p.settings || !p.brushes_grid ||
      !p.related_grid || !p.selected_brush_id_in_out) {
    return;
  }

  ImGui::PushID(p.id_prefix ? p.id_prefix : "brush_split");
  const ImGuiStyle &style = ImGui::GetStyle();
  const float avail_w = std::max(1.0f, ImGui::GetContentRegionAvail().x);
  const float total_h = std::max(120.0f, ImGui::GetContentRegionAvail().y);
  const float frame_h = ImGui::GetFrameHeight();
  const bool collapsed = p.settings->library_related_collapsed;

  std::array<char, 64> hdr{};
  *std::format_to_n(hdr.data(), hdr.size() - 1u, "Related Items ({})",
                    p.related_item_ids.size())
       .out = '\0';
  constexpr const char *kStrictLongLbl = "Strict doors";
  constexpr const char *kStrictShortLbl = "Strict";
  float hdr_text_w = 0.0f;
  float strict_long_w = 0.0f;
  float strict_short_w = 0.0f;
  {
    Typography::ScopedFont small_bold(Typography::Role::Small,
                                      Typography::Weight::Bold);
    hdr_text_w = ImGui::CalcTextSize(hdr.data()).x;
  }
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float cb_extra = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x;
    strict_long_w = ImGui::CalcTextSize(kStrictLongLbl).x + cb_extra;
    strict_short_w = ImGui::CalcTextSize(kStrictShortLbl).x + cb_extra;
  }
  const float left_w = frame_h + 4.0f + hdr_text_w;
  const float right_w_long = frame_h + 4.0f + strict_long_w + 6.0f + frame_h;
  const bool use_short_strict = (right_w_long > avail_w);
  const float right_w =
      use_short_strict ? (frame_h + 4.0f + strict_short_w + 6.0f + frame_h)
                       : right_w_long;
  const bool header_wraps = (left_w + 6.0f + right_w > avail_w);

  constexpr float kSplitterH = 6.0f;
  const float collapsed_bar_h =
      header_wraps ? (frame_h * 2.0f + style.ItemSpacing.y * 2.0f + 4.0f)
                   : (frame_h + style.ItemSpacing.y + 4.0f);

  float top_h = 0.0f;
  if (collapsed) {
    top_h = std::max(60.0f, total_h - collapsed_bar_h);
  } else {
    constexpr float kMinPaneH = 72.0f;
    top_h = std::clamp(total_h * split_ratio_, kMinPaneH,
                       std::max(kMinPaneH, total_h - kMinPaneH - kSplitterH));
  }

  if (ImGui::BeginChild("##BrushesTopPane", ImVec2(0.0f, top_h),
                        ImGuiChildFlags_None)) {
    p.brushes_grid->renderBrushes("##LibraryBrushesGrid", *p.ctx, *p.toolbar,
                                  p.brush_ids, p.empty_brushes_msg,
                                  p.selected_brush_id_in_out,
                                  p.drag_scope_filter_sorted,
                                  p.reset_category_clicked_out,
                                  p.reset_category_label);
  }
  ImGui::EndChild();

  if (!collapsed) {
    ImGui::InvisibleButton("##BrushPaneSplitter", ImVec2(-1.0f, kSplitterH));
    const bool splitter_hovered = ImGui::IsItemHovered();
    const bool splitter_active = ImGui::IsItemActive();
    if (splitter_hovered || splitter_active) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    }
    if (splitter_active && total_h > 1.0f) {
      split_ratio_ =
          std::clamp(split_ratio_ + ImGui::GetIO().MouseDelta.y / total_h,
                     0.20f, 0.80f);
    }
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

  const Core::BrushId selected_brush_id = *p.selected_brush_id_in_out;
  const Brushes::IBrush *selected_brush =
      (selected_brush_id != Core::InvalidBrushId && p.ctx->brush_registry)
          ? p.ctx->brush_registry->getBrushById(selected_brush_id)
          : nullptr;
  if (ImGui::BeginChild("##BrushesBottomPane", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_None)) {
    const float row_right_x =
        ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (Utils::RenderSquareIconButton(
            "toggle_related_pane",
            collapsed ? ICON_FA_CHEVRON_UP : ICON_FA_CHEVRON_DOWN,
            collapsed ? "Expand Related Items" : "Collapse Related Items",
            false, false, SC::INFO, frame_h)) {
      p.settings->library_related_collapsed = !collapsed;
      if (p.settings_dirty_out) {
        *p.settings_dirty_out = true;
      }
    }
    ImGui::SameLine(0.0f, 4.0f);
    {
      Typography::ScopedFont small_bold(Typography::Role::Small,
                                        Typography::Weight::Bold);
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(SC::HeaderText(), "%s", hdr.data());
    }

    const float target_x = row_right_x - right_w;
    const float prev_right_x =
        ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX();
    if (!header_wraps && target_x >= prev_right_x + 6.0f) {
      ImGui::SameLine();
      ImGui::SetCursorPosX(target_x);
    } else {
      ImGui::SetCursorPosX(std::max(0.0f, target_x));
    }

    if (Utils::RenderSquareIconButton(
            "add_related_as_rules", ICON_FA_SQUARE_PLUS,
            p.related_item_ids.empty()
                ? "Select a brush with items to add as rules"
                : "Add all related items of this brush as rules",
            false, p.related_item_ids.empty(), SC::INFO, frame_h)) {
      actions_out.push_back(AddRuleSourcesAction{
          std::vector<uint16_t>(p.related_item_ids.begin(),
                                p.related_item_ids.end())});
    }
    ImGui::SameLine(0.0f, 4.0f);

    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      const char *strict_cb_lbl = use_short_strict
                                      ? "Strict###StrictDoorsCheck"
                                      : "Strict doors###StrictDoorsCheck";
      if (ImGui::Checkbox(strict_cb_lbl, &p.settings->strict_door_matching)) {
        if (p.settings_dirty_out) {
          *p.settings_dirty_out = true;
        }
      }
      Utils::SetTooltipOnHover(
          "Strict doors: leave doors unmatched if the target wall has no "
          "matching door type instead of falling back to plain wall segments");
    }

    ImGui::SameLine(0.0f, 6.0f);
    if (Utils::RenderSquareIconButton(
            "auto_match_brush", ICON_FA_WAND_MAGIC_SPARKLES,
            selected_brush
                ? "Auto-Match: fill unmatched rules with items from this brush"
                : "Select a brush above to enable Auto-Match",
            false, selected_brush == nullptr, SC::INFO, frame_h)) {
      actions_out.push_back(AutoMatchBrushAction{
          .target_brush_id = selected_brush_id,
          .options =
              Domain::Replace::AutoMatchOptions{
                  .strict_door_matching = p.settings->strict_door_matching,
                  .enable_extended_brushes = true,
              },
      });
    }

    if (!collapsed) {
      ReplaceGridToolbarState related_toolbar = *p.toolbar;
      related_toolbar.clearFilter();
      uint16_t clicked_related = 0u;
      p.related_grid->renderItems(
          "##LibraryRelatedItemsGrid", *p.ctx, related_toolbar,
          p.related_item_ids, true, p.empty_related_msg, &clicked_related,
          &actions_out, GridActionContext::librarySources(p.selected_rule_row));
      if (clicked_related != 0u) {
        actions_out.push_back(SelectSuggestionSourceAction{clicked_related});
      }
    }
  }
  ImGui::EndChild();
  ImGui::PopID();
}

} // namespace MapEditor::UI::Dialogs
