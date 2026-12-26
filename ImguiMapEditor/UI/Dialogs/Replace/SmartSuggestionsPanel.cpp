#include "UI/Dialogs/Replace/SmartSuggestionsPanel.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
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
  return "No similar items found for this filter.";
}

} // namespace

void SmartSuggestionsPanel::reset() noexcept {
  grid_none_.reset();
  grid_similar_.reset();
  grid_exact_.reset();
  grid_oklab_.reset();
}

void SmartSuggestionsPanel::syncToolbarFromSettings(
    const ReplaceDialogViewSettings &settings) {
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
  ImGui::PushStyleColor(ImGuiCol_PlotHistogram, SC::INFO);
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
  const float avail = std::max(150.0f, ImGui::GetContentRegionAvail().x);
  const float combos_avail = std::max(100.0f, avail - btn_sz - kGroupGap);
  const float half_w = std::max(60.0f, (combos_avail - kGroupGap) * 0.5f);

  const OklabTuningParams &tuning = ctx.oklab_tuning;

  // Stage-1 Retrieval Match Mode selector
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::MutedText(), "Match:");
  ImGui::SameLine(0.0f, kGap);
  const float match_combo_w =
      std::max(54.0f, half_w - ImGui::CalcTextSize("Match:").x - kGap);
  ImGui::SetNextItemWidth(match_combo_w);
  if (ImGui::BeginCombo("##OklabMatchCombo",
                        oklabMatchModeLabel(tuning.match_mode))) {
    for (size_t i = 0u; i < kOklabMatchModeOptions.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const auto &opt = kOklabMatchModeOptions[i];
      const bool selected = (tuning.match_mode == opt.value);
      if (ImGui::Selectable(opt.label, selected)) {
        if (!selected) {
          actions_out.push_back(UpdateOklabTuningAction{
              applyOklabMatchModeChange(tuning, opt.value)});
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
  Utils::SetTooltipOnHover(oklabMatchModeTooltip(tuning.match_mode));

  // Stage-2 Instant Re-Rank Sort Mode selector
  ImGui::SameLine(0.0f, kGroupGap);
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
                                   ReplaceActionList &actions_out) {
  syncToolbarFromSettings(settings);

  {
    Typography::ScopedFont hdr_font(Typography::Role::Body,
                                    Typography::Weight::Bold);
    ImGui::TextColored(SC::HeaderText(), "SMART SUGGESTIONS");
  }
  if (ctx.selected_suggestion_item_id != 0u) {
    ImGui::SameLine(0.0f, 6.0f);
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 24> id_buf{};
    *std::format_to_n(id_buf.data(), id_buf.size() - 1u, "(#{})",
                      ctx.selected_suggestion_item_id)
         .out = '\0';
    ImGui::TextColored(SC::MutedText(), "%s", id_buf.data());
  }

  bool prefs_changed = false;
  renderReplaceGridToolbar("sugg_toolbar", toolbar_, true, &prefs_changed);
  if (prefs_changed) {
    syncSettingsFromToolbar(settings);
    if (settings_dirty_out) {
      *settings_dirty_out = true;
    }
  }

  renderIndexingProgressBar(ctx.indexing_progress);

  const std::string_view empty_msg = emptyMessageForContext(ctx);
  const bool show_scores = toolbar_.show_similarity_scores;

  // Clicking items in ANY of the 4 suggestion tabs NEVER re-triggers suggestions
  // (clicked_item_out == nullptr -> strict Redux parity D18).
  if (ImGui::BeginTabBar("##SmartSuggestionsTabs")) {
    if (ImGui::BeginTabItem("No filter")) {
      grid_none_.renderMatches("##SuggestionsNoneGrid", ctx, toolbar_,
                               ctx.suggestions_none, show_scores, true,
                               empty_msg, nullptr);
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Similar properties")) {
      grid_similar_.renderMatches("##SuggestionsSimilarGrid", ctx, toolbar_,
                                  ctx.suggestions_similar, show_scores, true,
                                  empty_msg, nullptr);
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Exact properties")) {
      grid_exact_.renderMatches("##SuggestionsExactGrid", ctx, toolbar_,
                                ctx.suggestions_exact, show_scores, true,
                                empty_msg, nullptr);
      ImGui::EndTabItem();
    }

    // P08 4th tab: OKLab Hybrid (Visual V2 Two-Stage Retrieve -> Re-Rank)
    if (ImGui::BeginTabItem("OKLab Hybrid")) {
      const size_t before_actions = actions_out.size();
      renderOklabControls(ctx, actions_out);
      for (size_t i = before_actions; i < actions_out.size(); ++i) {
        if (const auto *u =
                std::get_if<UpdateOklabTuningAction>(&actions_out[i])) {
          settings.oklab_match_mode = static_cast<int>(u->params.match_mode);
          settings.oklab_sort_mode = static_cast<int>(u->params.sort_mode);
          settings.oklab_hard_filter = static_cast<int>(u->params.hard_filter);
          settings.oklab_badge_metric =
              static_cast<int>(u->params.badge_metric);
          if (settings_dirty_out) {
            *settings_dirty_out = true;
          }
        }
      }
      grid_oklab_.renderMatches("##SuggestionsOklabGrid", ctx, toolbar_,
                                ctx.oklab_hybrid_results, show_scores, true,
                                empty_msg, nullptr);
      ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
  }
}

} // namespace MapEditor::UI::Dialogs
