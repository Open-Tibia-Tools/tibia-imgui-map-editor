#include "UI/Dialogs/Replace/SmartSuggestionsPanel.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Replace/ReplaceGridSlotVisuals.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <imgui.h>
#include <string>
#include <string_view>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
using Domain::Replace::OklabTuningParams;

[[nodiscard]] std::string_view
emptyMessageForContext(const ReplaceDialogRenderContext &ctx) noexcept {
  if (!ctx.indexing_progress.finished && ctx.indexing_progress.total > 0u) {
    return "Indexing sprites... Suggestions will populate automatically.";
  }
  if (ctx.selected_suggestion_item_id == 0u) {
    return "Select an item from Library or Rule Builder to view suggestions.";
  }
  return "No similar items found.";
}

} // namespace

void SmartSuggestionsPanel::reset() noexcept {
  grid_.reset();
}

bool SmartSuggestionsPanel::clearMultiSelection() noexcept {
  if (grid_.hasMultiSelection()) {
    grid_.clearSelection();
    return true;
  }
  return false;
}

void SmartSuggestionsPanel::syncToolbarFromSettings(
    const ReplaceDialogViewSettings &settings) {
  toolbar_.sort_key = Services::PaletteSortKey::Default;
  toolbar_.tile_size = normalizeReplaceTileSize(settings.suggestions_tile_size);
  toolbar_.grid_spacing =
      Services::normalizePaletteGridSpacing(settings.suggestions_grid_spacing);
  toolbar_.show_labels = settings.suggestions_show_labels;
  toolbar_.show_brush_indicator = settings.suggestions_show_brush_indicator;
  toolbar_.show_similarity_scores = settings.show_similarity_scores;
}

void SmartSuggestionsPanel::syncSettingsFromToolbar(
    ReplaceDialogViewSettings &settings) const {
  settings.suggestions_tile_size = normalizeReplaceTileSize(toolbar_.tile_size);
  settings.suggestions_grid_spacing =
      Services::normalizePaletteGridSpacing(toolbar_.grid_spacing);
  settings.suggestions_show_labels = toolbar_.show_labels;
  settings.suggestions_show_brush_indicator = toolbar_.show_brush_indicator;
  settings.show_similarity_scores = toolbar_.show_similarity_scores;
}

void SmartSuggestionsPanel::renderSourceHeaderChip(
    const ReplaceDialogRenderContext &ctx) const {
  const uint16_t item_id = ctx.selected_suggestion_item_id;
  if (item_id == 0u) {
    return;
  }

  const Domain::ItemType *type =
      ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id) : nullptr;
  if (!type && ctx.client_data) {
    type = ctx.client_data->getItemTypeByServerId(item_id);
  }
  const std::string full_label =
      (type && !type->name.empty())
          ? std::format("{} (#{})", type->name, item_id)
          : std::format("Item #{}", item_id);

  constexpr float kSpriteSz = 20.0f;
  float small_line_h = ImGui::GetTextLineHeight();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    small_line_h = ImGui::GetTextLineHeight();
  }
  const float chip_w = std::max(60.0f, ImGui::GetContentRegionAvail().x);
  const float chip_h = std::max(kSpriteSz + 6.0f, small_line_h + 8.0f);
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 c_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 c_max(std::floor(pos.x + chip_w), std::floor(pos.y + chip_h));

  ImGui::InvisibleButton("##sugg_source_chip", ImVec2(chip_w, chip_h));
  const bool hovered = ImGui::IsItemHovered();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec4 bg = SC::BadgeBg(SC::INFO);
  const ImVec4 info_fg = SC::InfoText();
  const ImVec4 border(info_fg.x, info_fg.y, info_fg.z, 0.45f);
  dl->AddRectFilled(c_min, c_max, ImGui::ColorConvertFloat4ToU32(bg), 3.0f);
  dl->AddRect(c_min, c_max, ImGui::ColorConvertFloat4ToU32(border), 3.0f);

  const PaletteSlotColors slot_colors = resolvePaletteSlotColors();
  const int64_t anim_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count();
  drawCompactItemPreview(
      dl,
      ImVec2(c_min.x + 4.0f,
             std::floor(c_min.y + (chip_h - kSpriteSz) * 0.5f)),
      kSpriteSz, item_id, ctx, slot_colors, anim_ms);

  const float text_x = c_min.x + 4.0f + kSpriteSz + 6.0f;
  const float text_right = c_max.x - 6.0f;
  const float max_text_w = std::max(12.0f, text_right - text_x);
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 160> el_buf{};
    const std::string_view shown =
        ellipsizeUtf8Line(full_label, max_text_w, el_buf.data(), el_buf.size());
    dl->PushClipRect(ImVec2(text_x, c_min.y + 2.0f),
                     ImVec2(text_right, c_max.y - 2.0f), true);
    dl->AddText(
        ImVec2(std::floor(text_x),
               std::floor(c_min.y + (chip_h - small_line_h) * 0.5f)),
        ImGui::ColorConvertFloat4ToU32(SC::TextPrimary()), shown.data(),
        shown.data() + shown.size());
    dl->PopClipRect();
  }

  if (hovered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    if (ImGui::BeginTooltip()) {
      {
        Typography::ScopedFont small_font(Typography::Role::Small);
        const std::string tip = std::format("Similar to: {}", full_label);
        ImGui::TextUnformatted(tip.data(), tip.data() + tip.size());
      }
      ImGui::EndTooltip();
    }
  }
}

void SmartSuggestionsPanel::renderIndexingProgressBar(
    const Domain::Replace::VisualIndexingProgress &progress) const {
  if (progress.finished) {
    return;
  }
  if (progress.total == 0u && progress.indexed == 0u) {
    return;
  }

  const float frac = std::clamp(progress.fraction(), 0.0f, 1.0f);
  const int pct =
      std::clamp(static_cast<int>(std::lround(frac * 100.0f)), 0, 100);
  std::array<char, 96> label{};
  *std::format_to_n(label.data(), label.size() - 1u,
                    "Indexing sprites: {} / {} ({}%)", progress.indexed,
                    progress.total, pct)
       .out = '\0';

  Typography::ScopedFont small_font(Typography::Role::Small);
  const float bar_h = std::max(16.0f, ImGui::GetTextLineHeight() + 6.0f);
  ImGui::PushStyleColor(ImGuiCol_PlotHistogram, SC::ProgressBarFill(SC::INFO));
  ImGui::ProgressBar(frac, ImVec2(-1.0f, bar_h), label.data());
  ImGui::PopStyleColor(1);
}

void SmartSuggestionsPanel::renderOklabControls(
    const ReplaceDialogRenderContext &ctx,
    ReplaceActionList &actions_out) const {
  Typography::ScopedFont small_font(Typography::Role::Small);
  const float btn_sz = ImGui::GetFrameHeight();
  constexpr float kGap = 4.0f;
  constexpr float kGroupGap = 6.0f;

  const OklabTuningParams &tuning = ctx.oklab_tuning;

  // Stage-2 Instant Re-Rank Sort Mode selector spanning available width
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::MutedText(), "Sort:");
  ImGui::SameLine(0.0f, kGap);
  const float sort_combo_w =
      std::max(54.0f, ImGui::GetContentRegionAvail().x - btn_sz - kGroupGap);
  ImGui::SetNextItemWidth(sort_combo_w);
  if (ImGui::BeginCombo("##OklabSortCombo",
                        oklabSortModeLabel(tuning.sort_mode))) {
    for (size_t i = 0u; i < kOklabSortModeOptions.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const auto &opt = kOklabSortModeOptions[i];
      const bool selected = (tuning.sort_mode == opt.value);
      if (ImGui::Selectable(opt.label, selected)) {
        if (!selected) {
          OklabTuningParams next = tuning;
          next.sort_mode = opt.value;
          actions_out.push_back(UpdateOklabTuningAction{next});
        }
      }
      Utils::SetTooltipOnHover(opt.tooltip);
      if (selected) {
        ImGui::SetItemDefaultFocus();
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  Utils::SetTooltipOnHover(oklabSortModeTooltip(tuning.sort_mode));

  // Tuning dialog toggle button (highlighted when open or custom tuning active)
  ImGui::SameLine(0.0f, kGroupGap);
  const bool custom_active = hasNonDefaultOklabTuning(tuning);
  const char *btn_tooltip =
      custom_active
          ? "Open OKLab Hybrid tuning panel (custom tuning active)"
          : "Open OKLab Hybrid tuning panel";
  if (Utils::RenderSquareIconButton("oklab_tuning_btn", ICON_FA_SLIDERS,
                                    btn_tooltip,
                                    ctx.oklab_tuning_open || custom_active,
                                    false, SC::INFO, btn_sz)) {
    actions_out.push_back(ToggleOklabTuningDialogAction{});
  }
}

void SmartSuggestionsPanel::render(const ReplaceDialogRenderContext &ctx,
                                   ReplaceDialogViewSettings &settings,
                                   bool *settings_dirty_out,
                                   std::optional<size_t> selected_rule_row,
                                   ReplaceActionList &actions_out) {
  syncToolbarFromSettings(settings);

  {
    Typography::ScopedFont hdr_font(Typography::Role::Body,
                                    Typography::Weight::Bold);
    ImGui::TextColored(SC::HeaderText(), "SMART SUGGESTIONS");
  }

  renderSourceHeaderChip(ctx);

  bool prefs_changed = false;
  renderReplaceGridToolbar("sugg_toolbar", toolbar_,
                           {.show_score_toggle = true,
                            .show_sort_buttons = false},
                           &prefs_changed);
  toolbar_.sort_key = Services::PaletteSortKey::Default;
  if (prefs_changed) {
    syncSettingsFromToolbar(settings);
    if (settings_dirty_out) {
      *settings_dirty_out = true;
    }
  }

  renderIndexingProgressBar(ctx.indexing_progress);

  const std::string_view empty_msg = emptyMessageForContext(ctx);
  const bool show_scores = toolbar_.show_similarity_scores;

  // Unified OKLab Hybrid (Auto 2-Pass) controls + results grid.
  // Clicking suggestion items NEVER re-triggers suggestions (clicked_item_out == nullptr).
  renderOklabControls(ctx, actions_out);

  grid_.renderMatches("##SuggestionsOklabGrid", ctx, toolbar_,
                      ctx.oklab_hybrid_results, show_scores, true, empty_msg,
                      nullptr, &actions_out,
                      GridActionContext::suggestionTargets(selected_rule_row));
}

} // namespace MapEditor::UI::Dialogs
