#include "UI/Dialogs/Replace/OklabTuningDialog.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
using Domain::Replace::OklabBadgeMetric;
using Domain::Replace::OklabSortMode;
using Domain::Replace::OklabTuningParams;
using Domain::Replace::SuggestionFilterMode;

constexpr float kDefaultWidth = 430.0f;
constexpr float kDefaultHeight = 440.0f;
constexpr float kMinWidth = 370.0f;
constexpr float kMinHeight = 310.0f;
constexpr float kMaxWidth = 620.0f;
constexpr float kMaxHeight = 760.0f;
constexpr float kCopiedBannerDurationSec = 2.0f;

constexpr std::array<const char *, 7> kTuningRowLabels{{
    "Min Score",
    "Class Affinity",
    "Color vs Shape Bias",
    "Sort Mode",
    "Sort Gate",
    "Badge % Shows",
    "Hard Filter",
}};

constexpr std::array<const char *, 9> kTuningTagSamples{{
    "100%",
    "Pure Visual",
    "Balanced",
    "Strong",
    "Shape-first",
    "Color-first",
    "Normal",
    "Wide",
    "Top 96",
}};

constexpr std::array<OklabOptionDescriptor<OklabBadgeMetric>, 2> kBadgeOptions{{
    {OklabBadgeMetric::ActiveSort, "Active Sort Metric",
     "Show the active sort metric % below tiles (ordered high to low)"},
    {OklabBadgeMetric::OverallMatch, "Overall Match %",
     "Always show overall Match % below tiles regardless of sort mode"},
}};

constexpr std::array<OklabOptionDescriptor<SuggestionFilterMode>, 3>
    kHardFilterOptions{{
        {SuggestionFilterMode::None, "Off (Soft Only)",
         "Optional hard property filter (Off recommended: soft class preference only, no items excluded)"},
        {SuggestionFilterMode::Similar, "Similar properties",
         "Optional filter requiring similar core item properties"},
        {SuggestionFilterMode::Exact, "Exact properties",
         "Optional strict filter requiring an exact property match"},
    }};

[[nodiscard]] bool isDefaultOklabParams(const OklabTuningParams &params) noexcept {
  constexpr OklabTuningParams kDefaults{};
  if (params == kDefaults) {
    return true;
  }
  return params.sort_mode == kDefaults.sort_mode &&
         !hasNonDefaultOklabTuning(params);
}

void computeTuningColumnWidths(float &label_col_w_out, float &tag_col_w_out) {
  Typography::ScopedFont small_font(Typography::Role::Small);
  float max_label_w = 0.0f;
  for (const char *lbl : kTuningRowLabels) {
    max_label_w = std::max(max_label_w, ImGui::CalcTextSize(lbl).x);
  }
  float max_tag_w = 0.0f;
  for (const char *tag : kTuningTagSamples) {
    max_tag_w = std::max(max_tag_w, ImGui::CalcTextSize(tag).x);
  }
  label_col_w_out = std::ceil(max_label_w + 8.0f);
  tag_col_w_out = std::ceil(max_tag_w + 6.0f);
}

[[nodiscard]] const char *sortModeToken(OklabSortMode m) noexcept {
  switch (m) {
  case OklabSortMode::Color:
    return "Color";
  case OklabSortMode::Shape:
    return "Shape";
  case OklabSortMode::SameClassFirst:
    return "SameClassFirst";
  case OklabSortMode::SimilarName:
    return "SimilarName";
  case OklabSortMode::BestMatch:
  default:
    return "BestMatch";
  }
}

[[nodiscard]] const char *badgeMetricToken(OklabBadgeMetric m) noexcept {
  return m == OklabBadgeMetric::OverallMatch ? "OverallMatch" : "ActiveSort";
}

[[nodiscard]] const char *hardFilterToken(SuggestionFilterMode m) noexcept {
  switch (m) {
  case SuggestionFilterMode::Similar:
    return "Similar";
  case SuggestionFilterMode::Exact:
    return "Exact";
  case SuggestionFilterMode::None:
  default:
    return "Off";
  }
}

[[nodiscard]] const char *badgeOptionLabel(OklabBadgeMetric m) noexcept {
  for (const auto &opt : kBadgeOptions) {
    if (opt.value == m) return opt.label;
  }
  return kBadgeOptions[0].label;
}

[[nodiscard]] const char *badgeOptionTooltip(OklabBadgeMetric m) noexcept {
  for (const auto &opt : kBadgeOptions) {
    if (opt.value == m) return opt.tooltip;
  }
  return kBadgeOptions[0].tooltip;
}

[[nodiscard]] const char *hardFilterLabel(SuggestionFilterMode m) noexcept {
  for (const auto &opt : kHardFilterOptions) {
    if (opt.value == m) return opt.label;
  }
  return kHardFilterOptions[0].label;
}

[[nodiscard]] const char *hardFilterTooltip(SuggestionFilterMode m) noexcept {
  for (const auto &opt : kHardFilterOptions) {
    if (opt.value == m) return opt.tooltip;
  }
  return kHardFilterOptions[0].tooltip;
}

[[nodiscard]] const char *affinityTag(float strength) noexcept {
  if (strength <= 0.005f) return "Pure Visual";
  if (strength > 1.15f) return "Strong";
  return "Balanced";
}

[[nodiscard]] const char *biasTag(float bias) noexcept {
  if (bias < -0.10f) return "Shape-first";
  if (bias > 0.10f) return "Color-first";
  return "Auto";
}

[[nodiscard]] const char *gateTag(float ratio) noexcept {
  if (ratio >= 0.78f) return "Tight";
  if (ratio <= 0.60f) return "Wide";
  return "Normal";
}

[[nodiscard]] std::string formatParamsForClipboard(const OklabTuningParams &p) {
  const float eff_aff = std::clamp(p.class_affinity_strength, 0.0f, 1.5f);
  const float bias =
      std::abs(p.color_shape_bias) < 0.005f ? 0.0f : p.color_shape_bias;
  return std::format(
      "OklabV2(sort={}, min={}%, affinity={}%, gate={}%, bias={:.2f}, badge={}, filter={})",
      sortModeToken(p.sort_mode),
      static_cast<int>(std::lround(std::clamp(p.min_score, 0.0f, 0.85f) * 100.0f)),
      static_cast<int>(std::lround(eff_aff * 100.0f)),
      static_cast<int>(std::lround(std::clamp(p.rerank_gate_ratio, 0.40f, 0.90f) * 100.0f)),
      bias, badgeMetricToken(p.badge_metric), hardFilterToken(p.hard_filter));
}

void renderSectionHeader(const char *title) {
  Typography::ScopedFont hdr_font(Typography::Role::Body,
                                  Typography::Weight::Bold);
  ImGui::TextColored(SC::HeaderText(), "%s", title);
}

[[nodiscard]] bool beginTwoColTable(const char *id, float label_col_w) {
  if (!ImGui::BeginTable(id, 2,
                         ImGuiTableFlags_SizingStretchProp |
                             ImGuiTableFlags_NoSavedSettings)) {
    return false;
  }
  ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed,
                          label_col_w);
  ImGui::TableSetupColumn("Control", ImGuiTableColumnFlags_WidthStretch, 1.0f);
  return true;
}

[[nodiscard]] bool beginThreeColTable(const char *id, float label_col_w,
                                      float tag_col_w) {
  if (!ImGui::BeginTable(id, 3,
                         ImGuiTableFlags_SizingStretchProp |
                             ImGuiTableFlags_NoSavedSettings)) {
    return false;
  }
  ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed,
                          label_col_w);
  ImGui::TableSetupColumn("Slider", ImGuiTableColumnFlags_WidthStretch, 1.0f);
  ImGui::TableSetupColumn("Tag", ImGuiTableColumnFlags_WidthFixed, tag_col_w);
  return true;
}

void renderRowLabel(const char *label) {
  ImGui::AlignTextToFramePadding();
  Typography::ScopedFont small_font(Typography::Role::Small);
  ImGui::TextUnformatted(label);
}

void renderRowTag(const char *tag, const ImVec4 &color) {
  ImGui::AlignTextToFramePadding();
  Typography::ScopedFont small_font(Typography::Role::Small);
  ImGui::TextColored(color, "%s", tag);
}

} // namespace

void OklabTuningDialog::open() noexcept {
  is_open_ = true;
  focus_requested_ = true;
}

void OklabTuningDialog::close() noexcept {
  is_open_ = false;
  is_focused_ = false;
  focus_requested_ = false;
}

void OklabTuningDialog::toggle() noexcept {
  if (is_open_) {
    close();
  } else {
    open();
  }
}

void OklabTuningDialog::raise() noexcept {
  if (is_open_) {
    focus_requested_ = true;
  }
}

bool OklabTuningDialog::renderMatchQualitySection(OklabTuningParams &params,
                                                  float label_col_w,
                                                  float tag_col_w) const {
  bool changed = false;
  renderSectionHeader("Match Quality");

  if (beginThreeColTable("##OklabMatchQualitySlidersTbl", label_col_w,
                         tag_col_w)) {
    // Min Score: 0% .. 85% (default 15%)
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    renderRowLabel("Min Score");
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    float min_pct = std::clamp(params.min_score * 100.0f, 0.0f, 85.0f);
    if (ImGui::SliderFloat("##MinScorePct", &min_pct, 0.0f, 85.0f, "%.0f%%",
                           ImGuiSliderFlags_AlwaysClamp)) {
      params.min_score = std::clamp(min_pct * 0.01f, 0.0f, 0.85f);
      changed = true;
    }
    Utils::SetTooltipOnHover(
        "Minimum match score required to appear in Smart Suggestions (default 15%).");
    ImGui::TableSetColumnIndex(2);
    {
      std::array<char, 16> pct_buf{};
      *std::format_to_n(pct_buf.data(), pct_buf.size() - 1u, "{}%",
                        static_cast<int>(std::lround(min_pct)))
           .out = '\0';
      renderRowTag(pct_buf.data(), SC::InfoText());
    }

    // Class Affinity: 0% .. 150% (default 100%; 0% acts as Pure Visual)
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    renderRowLabel("Class Affinity");
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    float aff_pct =
        std::clamp(params.class_affinity_strength * 100.0f, 0.0f, 150.0f);
    if (ImGui::SliderFloat("##AffinityPct", &aff_pct, 0.0f, 150.0f, "%.0f%%",
                           ImGuiSliderFlags_AlwaysClamp)) {
      params.class_affinity_strength =
          (aff_pct < 0.5f)
              ? 0.0f
              : std::clamp(std::round(aff_pct) * 0.01f, 0.0f, 1.50f);
      changed = true;
    }
    Utils::SetTooltipOnHover(
        "Favors compatible item classes (ground, walls, props) without "
        "hiding fallback matches (0% = Pure Visual, 100% = Balanced, 150% = Strong).");
    ImGui::TableSetColumnIndex(2);
    renderRowTag(affinityTag(params.class_affinity_strength), SC::InfoText());

    // Color vs Shape Bias: -1.00 .. +1.00 (default 0.00)
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    renderRowLabel("Color vs Shape Bias");
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    float bias = std::clamp(params.color_shape_bias, -1.0f, 1.0f);
    if (ImGui::SliderFloat("##ColorShapeBias", &bias, -1.0f, 1.0f, "%+.2f",
                           ImGuiSliderFlags_AlwaysClamp)) {
      params.color_shape_bias =
          (std::abs(bias) < 0.01f) ? 0.0f : std::clamp(bias, -1.0f, 1.0f);
      changed = true;
    }
    Utils::SetTooltipOnHover(
        "0.00 = Auto (shape-led for cutout sprites, balanced for full tiles); "
        ">0 favors color similarity; <0 favors silhouette and contour.");
    ImGui::TableSetColumnIndex(2);
    renderRowTag(biasTag(bias), SC::InfoText());

    ImGui::EndTable();
  }
  return changed;
}

bool OklabTuningDialog::renderSortPoolSection(OklabTuningParams &params,
                                              size_t last_rerank_gate_count,
                                              size_t oklab_result_count,
                                              float label_col_w,
                                              float tag_col_w) const {
  bool changed = false;
  renderSectionHeader("Sort & Pool");

  if (beginTwoColTable("##OklabSortPoolComboTbl", label_col_w)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    renderRowLabel("Sort Mode");
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##TuningSortMode",
                          oklabSortModeLabel(params.sort_mode))) {
      for (size_t i = 0u; i < kOklabSortModeOptions.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const auto &opt = kOklabSortModeOptions[i];
        const bool selected = (params.sort_mode == opt.value);
        if (ImGui::Selectable(opt.label, selected)) {
          if (!selected) {
            params.sort_mode = opt.value;
            changed = true;
          }
        }
        Utils::SetTooltipOnHover(opt.tooltip);
        if (selected) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }
    Utils::SetTooltipOnHover(oklabSortModeTooltip(params.sort_mode));
    ImGui::EndTable();
  }

  if (beginThreeColTable("##OklabSortPoolSlidersTbl", label_col_w, tag_col_w)) {
    // Sort Gate: 40% .. 90% (default 72%)
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    renderRowLabel("Sort Gate");
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    float gate_pct = std::clamp(params.rerank_gate_ratio * 100.0f, 40.0f, 90.0f);
    if (ImGui::SliderFloat("##RerankGatePct", &gate_pct, 40.0f, 90.0f, "%.0f%%",
                           ImGuiSliderFlags_AlwaysClamp)) {
      params.rerank_gate_ratio = std::clamp(gate_pct * 0.01f, 0.40f, 0.90f);
      changed = true;
    }
    if (last_rerank_gate_count > 0u) {
      std::array<char, 220> tip{};
      *std::format_to_n(
           tip.data(), tip.size() - 1u,
           "Controls how many top matches (up to 96) are re-sorted by Sort Mode; "
           "remaining matches stay in Best Match order. Currently sorting Top {} of {} matches.",
           last_rerank_gate_count,
           std::max(last_rerank_gate_count, oklab_result_count))
           .out = '\0';
      Utils::SetTooltipOnHover(tip.data());
    } else {
      Utils::SetTooltipOnHover(
          "Controls how many top matches (up to 96) are re-sorted by Sort Mode; "
          "remaining matches stay in Best Match order.");
    }
    ImGui::TableSetColumnIndex(2);
    if (last_rerank_gate_count > 0u) {
      std::array<char, 24> count_buf{};
      *std::format_to_n(count_buf.data(), count_buf.size() - 1u, "Top {}",
                        last_rerank_gate_count)
           .out = '\0';
      renderRowTag(count_buf.data(), SC::InfoText());
    } else {
      renderRowTag(gateTag(gate_pct * 0.01f), SC::InfoText());
    }

    ImGui::EndTable();
  }
  return changed;
}

bool OklabTuningDialog::renderDisplayFiltersSection(OklabTuningParams &params,
                                                    float label_col_w) const {
  bool changed = false;
  renderSectionHeader("Display & Filters");

  if (beginTwoColTable("##OklabDisplayFiltersTbl", label_col_w)) {
    // Badge % Shows
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    renderRowLabel("Badge % Shows");
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##TuningBadgeMetric",
                          badgeOptionLabel(params.badge_metric))) {
      for (size_t i = 0u; i < kBadgeOptions.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const auto &opt = kBadgeOptions[i];
        const bool selected = (params.badge_metric == opt.value);
        if (ImGui::Selectable(opt.label, selected)) {
          if (!selected) {
            params.badge_metric = opt.value;
            changed = true;
          }
        }
        Utils::SetTooltipOnHover(opt.tooltip);
        if (selected) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }
    Utils::SetTooltipOnHover(badgeOptionTooltip(params.badge_metric));

    // Hard Filter (optional; full note in tooltip)
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    renderRowLabel("Hard Filter");
    Utils::SetTooltipOnHover(
        "Optional hard property filter to restrict Smart Suggestions by item "
        "properties (Off recommended).");
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##TuningHardFilter",
                          hardFilterLabel(params.hard_filter))) {
      for (size_t i = 0u; i < kHardFilterOptions.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const auto &opt = kHardFilterOptions[i];
        const bool selected = (params.hard_filter == opt.value);
        if (ImGui::Selectable(opt.label, selected)) {
          if (!selected) {
            params.hard_filter = opt.value;
            changed = true;
          }
        }
        Utils::SetTooltipOnHover(opt.tooltip);
        if (selected) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }
    Utils::SetTooltipOnHover(hardFilterTooltip(params.hard_filter));

    ImGui::EndTable();
  }
  return changed;
}

void OklabTuningDialog::renderFooter(OklabTuningParams &params,
                                     OklabTuningDialogResult &result) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float frame_h = ImGui::GetFrameHeight();
  const float gap = style.ItemSpacing.x;
  constexpr const char *kCopyLabel = ICON_FA_COPY " Copy";
  constexpr const char *kResetLabel = ICON_FA_ROTATE_LEFT " Reset";
  constexpr const char *kCloseLabel = ICON_FA_XMARK " Close";

  const float max_label_w = std::max(
      {ImGui::CalcTextSize(kCopyLabel).x, ImGui::CalcTextSize(kResetLabel).x,
       ImGui::CalcTextSize(kCloseLabel).x});
  const float avail = ImGui::GetContentRegionAvail().x;
  const float btn_w = std::min(
      std::max(84.0f, max_label_w + style.FramePadding.x * 2.0f + 12.0f),
      std::max(64.0f, (avail - gap * 2.0f) / 3.0f));
  const float cluster_w = btn_w * 3.0f + gap * 2.0f;

  // CTA Pattern A right-aligned equal-width cluster: [Copy] [Reset] [Close]
  if (avail > cluster_w) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - cluster_w));
  }

  if (ImGui::Button(kCopyLabel, ImVec2(btn_w, frame_h))) {
    const std::string text = formatParamsForClipboard(params);
    ImGui::SetClipboardText(text.c_str());
    copied_feedback_seconds_ = kCopiedBannerDurationSec;
  }
  Utils::SetTooltipOnHover("Copy current OKLab V2 parameters to clipboard");

  ImGui::SameLine(0.0f, gap);
  const bool is_default = isDefaultOklabParams(params);
  ImGui::BeginDisabled(is_default);
  if (ImGui::Button(kResetLabel, ImVec2(btn_w, frame_h)) && !is_default) {
    constexpr OklabTuningParams kDefaults{};
    params = kDefaults;
    result.params_changed = true;
    result.updated_params = params;
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      is_default ? "Already using default settings"
                 : "Reset all OKLab Hybrid V2 settings to defaults",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine(0.0f, gap);
  ImVec4 close_bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
  close_bg.w *= 0.50f;
  ImGui::PushStyleColor(ImGuiCol_Button, close_bg);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  if (ImGui::Button(kCloseLabel, ImVec2(btn_w, frame_h))) {
    close();
    result.closed = true;
  }
  ImGui::PopStyleVar(1);
  ImGui::PopStyleColor(1);
  Utils::SetTooltipOnHover("Close tuning panel (Esc)");
}

OklabTuningDialogResult
OklabTuningDialog::render(const OklabTuningDialogRenderContext &ctx) {
  OklabTuningDialogResult result{};
  result.updated_params = ctx.params;
  if (!is_open_) {
    is_focused_ = false;
    return result;
  }
  is_focused_ = false;
  if (copied_feedback_seconds_ > 0.0f) {
    copied_feedback_seconds_ =
        std::max(0.0f, copied_feedback_seconds_ - ImGui::GetIO().DeltaTime);
  }
  float label_col_w = 136.0f;
  float tag_col_w = 74.0f;
  computeTuningColumnWidths(label_col_w, tag_col_w);
  const float dyn_min_w = std::max(kMinWidth, label_col_w + tag_col_w + 150.0f);
  const float dyn_def_w = std::max(kDefaultWidth, dyn_min_w + 36.0f);
  const float dyn_max_w = std::max(kMaxWidth, dyn_min_w + 180.0f);

  ImGui::SetNextWindowSize(ImVec2(dyn_def_w, kDefaultHeight),
                           ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints(ImVec2(dyn_min_w, kMinHeight),
                                      ImVec2(dyn_max_w, kMaxHeight));
  if (focus_requested_) {
    ImGui::SetNextWindowFocus();
    focus_requested_ = false;
  }

  bool open_flag = true;
  if (ImGui::Begin("OKLab Hybrid Tuning###OklabTuningDialog", &open_flag,
                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
    is_focused_ =
        is_open_ && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (is_focused_ &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
        !ImGui::GetIO().WantTextInput &&
        ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      open_flag = false;
    }

    OklabTuningParams edited = ctx.params;

    const ImGuiStyle &style = ImGui::GetStyle();
    float small_line_h = ImGui::GetTextLineHeight();
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      small_line_h = ImGui::GetTextLineHeight();
    }
    const float feedback_h =
        (copied_feedback_seconds_ > 0.0f)
            ? (small_line_h + style.ItemSpacing.y * 2.0f)
            : 0.0f;
    const float footer_h = feedback_h + style.ItemSpacing.y * 3.0f + 1.0f +
                           ImGui::GetFrameHeight() + 2.0f;
    const float body_h =
        std::max(80.0f, ImGui::GetContentRegionAvail().y - footer_h);

    bool changed = false;
    if (ImGui::BeginChild("##TuningScroll", ImVec2(0.0f, body_h),
                          ImGuiChildFlags_None)) {
      changed |= renderMatchQualitySection(edited, label_col_w, tag_col_w);
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      changed |= renderSortPoolSection(edited, ctx.last_rerank_gate_count,
                                       ctx.oklab_result_count, label_col_w,
                                       tag_col_w);
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      changed |= renderDisplayFiltersSection(edited, label_col_w);
    }
    ImGui::EndChild();

    if (changed && edited != ctx.params) {
      result.params_changed = true;
      result.updated_params = edited;
    }

    if (copied_feedback_seconds_ > 0.0f) {
      ImGui::Spacing();
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(SC::SuccessText(),
                         "Copied OKLab V2 params to clipboard.");
    }

    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(edited, result);
  }
  ImGui::End();

  if (!open_flag && is_open_) {
    close();
    result.closed = true;
  }
  return result;
}

} // namespace MapEditor::UI::Dialogs
