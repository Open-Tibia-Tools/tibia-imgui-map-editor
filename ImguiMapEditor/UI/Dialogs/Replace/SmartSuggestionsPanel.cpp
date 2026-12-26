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
using Domain::Replace::SimilarityProfile;
using Domain::Replace::SuggestionFilterMode;

struct OklabProfileOption {
  SimilarityProfile profile;
  const char *label;
  const char *tooltip;
};

constexpr std::array<OklabProfileOption, 3> kOklabProfiles{{
    {SimilarityProfile::Balanced, "Smart (75% Shape)",
     "75% silhouette + 10% color + 5% structure + 6% attributes + 4% name"},
    {SimilarityProfile::ColorPalette, "Color Palette",
     "55% color + 25% silhouette + 6% structure + 9% attributes + 5% name"},
    {SimilarityProfile::ShapeOnly, "Shape Only",
     "80% silhouette + 14% structure + 6% attributes"},
}};

constexpr std::array<std::pair<SuggestionFilterMode, const char *>, 3>
    kOklabFilters{{
        {SuggestionFilterMode::None, "No filter"},
        {SuggestionFilterMode::Similar, "Similar properties"},
        {SuggestionFilterMode::Exact, "Exact properties"},
    }};

[[nodiscard]] const char *profileLabel(SimilarityProfile p) noexcept {
  for (const auto &opt : kOklabProfiles) {
    if (opt.profile == p) {
      return opt.label;
    }
  }
  return kOklabProfiles[0].label;
}

[[nodiscard]] const char *profileTooltip(SimilarityProfile p) noexcept {
  for (const auto &opt : kOklabProfiles) {
    if (opt.profile == p) {
      return opt.tooltip;
    }
  }
  return kOklabProfiles[0].tooltip;
}

[[nodiscard]] const char *filterLabel(SuggestionFilterMode m) noexcept {
  for (const auto &[key, lbl] : kOklabFilters) {
    if (key == m) {
      return lbl;
    }
  }
  return "No filter";
}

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
  const float avail = std::max(140.0f, ImGui::GetContentRegionAvail().x);
  const float combos_avail = std::max(100.0f, avail - btn_sz - kGroupGap);
  const float half_w = std::max(60.0f, (combos_avail - kGroupGap) * 0.5f);

  const SimilarityProfile effective_profile =
      (ctx.oklab_profile == SimilarityProfile::ReduxClassic)
          ? SimilarityProfile::Balanced
          : ctx.oklab_profile;

  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::MutedText(), "Profile:");
  ImGui::SameLine(0.0f, kGap);
  const float profile_combo_w =
      std::max(54.0f, half_w - ImGui::CalcTextSize("Profile:").x - kGap);
  ImGui::SetNextItemWidth(profile_combo_w);
  if (ImGui::BeginCombo("##OklabProfileCombo", profileLabel(effective_profile))) {
    for (size_t i = 0u; i < kOklabProfiles.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const auto &opt = kOklabProfiles[i];
      const bool selected = (effective_profile == opt.profile);
      if (ImGui::Selectable(opt.label, selected)) {
        if (!selected) {
          actions_out.push_back(ChangeOklabProfileAction{opt.profile});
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
  Utils::SetTooltipOnHover(profileTooltip(effective_profile));

  ImGui::SameLine(0.0f, kGroupGap);
  ImGui::TextColored(SC::MutedText(), "Filter:");
  ImGui::SameLine(0.0f, kGap);
  const float filter_combo_w =
      std::max(54.0f, ImGui::GetContentRegionAvail().x - btn_sz - kGroupGap);
  ImGui::SetNextItemWidth(filter_combo_w);
  if (ImGui::BeginCombo("##OklabFilterCombo", filterLabel(ctx.oklab_filter_mode))) {
    for (size_t i = 0u; i < kOklabFilters.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const auto [mode, lbl] = kOklabFilters[i];
      const bool selected = (ctx.oklab_filter_mode == mode);
      if (ImGui::Selectable(lbl, selected)) {
        if (!selected) {
          actions_out.push_back(ChangeOklabFilterAction{mode});
        }
      }
      if (selected) {
        ImGui::SetItemDefaultFocus();
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }

  ImGui::SameLine(0.0f, kGroupGap);
  if (Utils::RenderSquareIconButton(
          "oklab_tuning_btn", ICON_FA_SLIDERS,
          "Open OKLab Hybrid weight & threshold tuning panel",
          ctx.oklab_tuning_open, false, SC::INFO, btn_sz)) {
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

    // P08 4th tab: OKLab Hybrid
    if (ImGui::BeginTabItem("OKLab Hybrid")) {
      const size_t before_actions = actions_out.size();
      renderOklabControls(ctx, actions_out);
      for (size_t i = before_actions; i < actions_out.size(); ++i) {
        if (const auto *p = std::get_if<ChangeOklabProfileAction>(&actions_out[i])) {
          settings.oklab_profile = static_cast<int>(p->profile);
          if (settings_dirty_out) *settings_dirty_out = true;
        } else if (const auto *f = std::get_if<ChangeOklabFilterAction>(&actions_out[i])) {
          settings.oklab_filter_mode = static_cast<int>(f->filter_mode);
          if (settings_dirty_out) *settings_dirty_out = true;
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
