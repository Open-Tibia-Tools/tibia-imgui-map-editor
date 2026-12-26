#include "UI/Dialogs/Replace/OklabTuningDialog.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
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
using Domain::Replace::OklabTuningParams;
using Domain::Replace::SimilarityProfile;

constexpr float kDefaultWidth = 376.0f;
constexpr float kDefaultHeight = 610.0f;
constexpr float kMinWidth = 340.0f;
constexpr float kMinHeight = 320.0f;
constexpr float kMaxWidth = 560.0f;
constexpr float kMaxHeight = 960.0f;
constexpr float kCopiedBannerDurationSec = 2.0f;

[[nodiscard]] float cleanNonNeg(float v) noexcept {
  return (std::isfinite(v) && v > 0.0f) ? v : 0.0f;
}

[[nodiscard]] const char *profileShortName(SimilarityProfile profile) noexcept {
  switch (profile) {
    case SimilarityProfile::ColorPalette:
      return "ColorPalette";
    case SimilarityProfile::ShapeOnly:
      return "ShapeOnly";
    case SimilarityProfile::ReduxClassic:
      return "ReduxClassic";
    case SimilarityProfile::Balanced:
    default:
      return "Balanced";
  }
}

[[nodiscard]] std::string formatParamsForClipboard(
    SimilarityProfile profile, const OklabTuningParams &p) {
  const int min_pct = static_cast<int>(std::lround(p.min_score * 100.0f));
  const int fill_pct =
      static_cast<int>(std::lround(p.quasi_opaque_fill_ratio * 100.0f));
  return std::format(
      "OKLabTuning(profile={}, min={}%, sep_opaque={}, fill={}% | "
      "trans: sil={:.0f} col={:.0f} str={:.0f} attr={:.0f} name={:.0f} | "
      "opaque: col={:.0f} str={:.0f} attr={:.0f} name={:.0f} | "
      "attr: fp={:.1f} phys={:.1f} cat={:.1f} cont={:.1f} combat={:.1f} "
      "speed={:.1f})",
      profileShortName(profile), min_pct,
      p.separate_opaque_classes ? "true" : "false", fill_pct,
      p.trans_silhouette_weight, p.trans_color_weight, p.trans_structure_weight,
      p.trans_attributes_weight, p.trans_name_weight, p.opaque_color_weight,
      p.opaque_structure_weight, p.opaque_attributes_weight,
      p.opaque_name_weight, p.attr_footprint_weight,
      p.attr_physical_flags_weight, p.attr_brush_category_weight,
      p.attr_container_weight, p.attr_combat_weight,
      p.attr_ground_speed_weight);
}

void renderSectionHeader(const char *title, const char *hint = nullptr) {
  {
    Typography::ScopedFont hdr_font(Typography::Role::Body,
                                    Typography::Weight::Bold);
    ImGui::TextColored(SC::HeaderText(), "%s", title);
  }
  if (hint && hint[0] != '\0') {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextColored(SC::MutedText(), "%s", hint);
  }
}

bool renderNormalizedWeightRow(const char *id, const char *label, float &value,
                               float active_sum, const char *tooltip) {
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::AlignTextToFramePadding();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextUnformatted(label);
  }
  if (tooltip && tooltip[0] != '\0') {
    Utils::SetTooltipOnHover(tooltip);
  }

  ImGui::TableSetColumnIndex(1);
  ImGui::SetNextItemWidth(-FLT_MIN);
  bool changed = false;
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    changed = ImGui::SliderFloat(id, &value, 0.0f, 100.0f, "%.0f",
                                 ImGuiSliderFlags_AlwaysClamp);
  }

  ImGui::TableSetColumnIndex(2);
  const float clean_v = cleanNonNeg(value);
  const int eff_pct =
      (active_sum > 0.0f)
          ? std::clamp(static_cast<int>(std::lround(100.0f * clean_v / active_sum)),
                       0, 100)
          : 0;
  std::array<char, 16> pct_buf{};
  *std::format_to_n(pct_buf.data(), pct_buf.size() - 1u, "{}%", eff_pct).out =
      '\0';
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float text_w = ImGui::CalcTextSize(pct_buf.data()).x;
    const float col_w = ImGui::GetContentRegionAvail().x;
    if (col_w > text_w) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (col_w - text_w));
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(eff_pct > 0 ? SC::InfoText() : SC::MutedText(), "%s",
                       pct_buf.data());
  }
  return changed;
}

bool renderAttrMultiplierRow(const char *id, const char *label, float &value,
                             const char *tooltip) {
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::AlignTextToFramePadding();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextUnformatted(label);
  }
  if (tooltip && tooltip[0] != '\0') {
    Utils::SetTooltipOnHover(tooltip);
  }

  ImGui::TableSetColumnIndex(1);
  ImGui::SetNextItemWidth(-FLT_MIN);
  bool changed = false;
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    changed = ImGui::SliderFloat(id, &value, 0.0f, 5.0f, "%.1f",
                                 ImGuiSliderFlags_AlwaysClamp);
  }

  ImGui::TableSetColumnIndex(2);
  const float clean_v = cleanNonNeg(value);
  std::array<char, 16> mult_buf{};
  if (clean_v <= 0.0f) {
    *std::format_to_n(mult_buf.data(), mult_buf.size() - 1u, "OFF").out = '\0';
  } else {
    *std::format_to_n(mult_buf.data(), mult_buf.size() - 1u, "{:.1f}x", clean_v)
         .out = '\0';
  }
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float text_w = ImGui::CalcTextSize(mult_buf.data()).x;
    const float col_w = ImGui::GetContentRegionAvail().x;
    if (col_w > text_w) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (col_w - text_w));
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(clean_v > 0.0f ? SC::InfoText() : SC::MutedText(), "%s",
                       mult_buf.data());
  }
  return changed;
}

bool beginSliderTable(const char *table_id, float label_col_w,
                      float readout_col_w) {
  if (!ImGui::BeginTable(table_id, 3,
                         ImGuiTableFlags_SizingStretchProp |
                             ImGuiTableFlags_NoSavedSettings)) {
    return false;
  }
  ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed,
                          label_col_w);
  ImGui::TableSetupColumn("Slider", ImGuiTableColumnFlags_WidthStretch, 1.0f);
  ImGui::TableSetupColumn("Readout", ImGuiTableColumnFlags_WidthFixed,
                          readout_col_w);
  return true;
}

} // namespace

void OklabTuningDialog::open() noexcept {
  is_open_ = true;
  focus_requested_ = true;
}

void OklabTuningDialog::close() noexcept {
  is_open_ = false;
  focus_requested_ = false;
  copied_feedback_seconds_ = 0.0f;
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

bool OklabTuningDialog::renderThresholdSection(OklabTuningParams &params,
                                               float label_col_w,
                                               float readout_col_w) const {
  bool changed = false;
  renderSectionHeader("Threshold & Class Separation");

  if (beginSliderTable("##OklabThresholdTbl", label_col_w, readout_col_w)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextUnformatted("Min Score (%)");
    }
    Utils::SetTooltipOnHover(
        "Minimum similarity score required for a candidate to appear (default 15%)");

    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    float min_pct = std::clamp(params.min_score * 100.0f, 0.0f, 95.0f);
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      if (ImGui::SliderFloat("##MinScorePct", &min_pct, 0.0f, 95.0f, "%.0f%%",
                             ImGuiSliderFlags_AlwaysClamp)) {
        params.min_score = std::clamp(min_pct * 0.01f, 0.0f, 0.95f);
        changed = true;
      }
    }

    ImGui::TableSetColumnIndex(2);
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      std::array<char, 16> buf{};
      *std::format_to_n(buf.data(), buf.size() - 1u, "{}%",
                        static_cast<int>(std::lround(params.min_score * 100.0f)))
           .out = '\0';
      const float tw = ImGui::CalcTextSize(buf.data()).x;
      const float cw = ImGui::GetContentRegionAvail().x;
      if (cw > tw) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (cw - tw));
      }
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(SC::InfoText(), "%s", buf.data());
    }
    ImGui::EndTable();
  }

  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    if (ImGui::Checkbox("Separate opaque vs transparent",
                        &params.separate_opaque_classes)) {
      changed = true;
    }
  }
  Utils::SetTooltipOnHover(
      "When enabled, opaque/quasi-opaque full-tile sprites only match other "
      "opaque sprites. Disable to allow cross-class matching.");

  ImGui::BeginDisabled(!params.separate_opaque_classes);
  if (beginSliderTable("##OklabOpaqueFillTbl", label_col_w, readout_col_w)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextUnformatted("Opaque fill ratio");
    }
    Utils::SetTooltipOnHover(
        "Sprites with opaque pixel coverage at or above this threshold are "
        "treated as quasi-opaque full tiles.",
        ImGuiHoveredFlags_AllowWhenDisabled);

    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    float fill_pct =
        std::clamp(params.quasi_opaque_fill_ratio * 100.0f, 80.0f, 100.0f);
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      if (ImGui::SliderFloat("##OpaqueFillPct", &fill_pct, 80.0f, 100.0f,
                             "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
        params.quasi_opaque_fill_ratio =
            std::clamp(fill_pct * 0.01f, 0.80f, 1.00f);
        changed = true;
      }
    }
    Utils::SetTooltipOnHover(
        "Coverage threshold (80%..100%) for classifying a sprite as full-tile opaque.",
        ImGuiHoveredFlags_AllowWhenDisabled);

    ImGui::TableSetColumnIndex(2);
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      std::array<char, 16> buf{};
      *std::format_to_n(
           buf.data(), buf.size() - 1u, "{}%",
           static_cast<int>(std::lround(params.quasi_opaque_fill_ratio * 100.0f)))
           .out = '\0';
      const float tw = ImGui::CalcTextSize(buf.data()).x;
      const float cw = ImGui::GetContentRegionAvail().x;
      if (cw > tw) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (cw - tw));
      }
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(params.separate_opaque_classes ? SC::InfoText()
                                                        : SC::MutedText(),
                         "%s", buf.data());
    }
    ImGui::EndTable();
  }
  ImGui::EndDisabled();

  return changed;
}

bool OklabTuningDialog::renderTransparentSection(OklabTuningParams &params,
                                                 float label_col_w,
                                                 float readout_col_w) const {
  bool changed = false;
  renderSectionHeader(
      "Transparent Object Weights",
      "Auto-normalized (name weight redistributes if item has no name)");

  const float sum = cleanNonNeg(params.trans_silhouette_weight) +
                    cleanNonNeg(params.trans_color_weight) +
                    cleanNonNeg(params.trans_structure_weight) +
                    cleanNonNeg(params.trans_attributes_weight) +
                    cleanNonNeg(params.trans_name_weight);

  if (beginSliderTable("##OklabTransWeightsTbl", label_col_w, readout_col_w)) {
    changed |= renderNormalizedWeightRow(
        "##TransSil", "Silhouette (Dice)", params.trans_silhouette_weight, sum,
        "Full-resolution alpha silhouette overlap (Sorensen-Dice)");
    changed |= renderNormalizedWeightRow(
        "##TransCol", "Color (OKLab)", params.trans_color_weight, sum,
        "Sparse top-24 OKLab perceptual palette histogram similarity");
    changed |= renderNormalizedWeightRow(
        "##TransStr", "Structure (aHash+dHash)", params.trans_structure_weight,
        sum, "Combined perceptual average-hash and difference-hash structure");
    changed |= renderNormalizedWeightRow(
        "##TransAttr", "Attributes (A+B)", params.trans_attributes_weight, sum,
        "Soft weighted structural, brush, and gameplay metadata similarity");
    changed |= renderNormalizedWeightRow(
        "##TransName", "Name Tokens (C)", params.trans_name_weight, sum,
        "ASCII token overlap over item names (ignored for unnamed items)");
    ImGui::EndTable();
  }
  return changed;
}

bool OklabTuningDialog::renderOpaqueSection(OklabTuningParams &params,
                                            float label_col_w,
                                            float readout_col_w) const {
  bool changed = false;
  renderSectionHeader("Opaque Full-Tile Weights",
                      "Used when both source and candidate are opaque/quasi-opaque");

  const float sum = cleanNonNeg(params.opaque_color_weight) +
                    cleanNonNeg(params.opaque_structure_weight) +
                    cleanNonNeg(params.opaque_attributes_weight) +
                    cleanNonNeg(params.opaque_name_weight);

  if (beginSliderTable("##OklabOpaqueWeightsTbl", label_col_w, readout_col_w)) {
    changed |= renderNormalizedWeightRow(
        "##OpqCol", "Color (OKLab)", params.opaque_color_weight, sum,
        "Sparse top-24 OKLab perceptual palette histogram similarity");
    changed |= renderNormalizedWeightRow(
        "##OpqStr", "Structure (aHash+dHash)", params.opaque_structure_weight,
        sum, "Combined perceptual average-hash and difference-hash structure");
    changed |= renderNormalizedWeightRow(
        "##OpqAttr", "Attributes (A+B)", params.opaque_attributes_weight, sum,
        "Soft weighted structural, brush, and gameplay metadata similarity");
    changed |= renderNormalizedWeightRow(
        "##OpqName", "Name Tokens (C)", params.opaque_name_weight, sum,
        "ASCII token overlap over item names (ignored for unnamed items)");
    ImGui::EndTable();
  }
  return changed;
}

bool OklabTuningDialog::renderAttributeSection(OklabTuningParams &params,
                                               float label_col_w,
                                               float readout_col_w) const {
  bool changed = false;
  renderSectionHeader("Attribute Sub-Group Multipliers (0.0 = off .. 5.0)");

  if (beginSliderTable("##OklabAttrWeightsTbl", label_col_w, readout_col_w)) {
    changed |= renderAttrMultiplierRow(
        "##AttrFp", "Footprint (WxH)", params.attr_footprint_weight,
        "Multi-tile width x height footprint matching (0.0 disables)");
    changed |= renderAttrMultiplierRow(
        "##AttrPhys", "Physical Flags", params.attr_physical_flags_weight,
        "Blocking, pickupable, moveable, light, animation, elevation, decay");
    changed |= renderAttrMultiplierRow(
        "##AttrCat", "Brush & Category", params.attr_brush_category_weight,
        "Ground, wall, border, table, carpet, door, group, and item type");
    changed |= renderAttrMultiplierRow(
        "##AttrCont", "Container & Volume", params.attr_container_weight,
        "Container flag and slot volume proximity");
    changed |= renderAttrMultiplierRow(
        "##AttrCombat", "Combat & Slots", params.attr_combat_weight,
        "Weapon family, attack/defense/armor, equipment slot, charges, range");
    changed |= renderAttrMultiplierRow(
        "##AttrSpeed", "Ground Speed", params.attr_ground_speed_weight,
        "Walk speed proximity for ground tiles");
    ImGui::EndTable();
  }
  return changed;
}

void OklabTuningDialog::renderFooter(SimilarityProfile active_profile,
                                     OklabTuningParams &params,
                                     OklabTuningDialogResult &result) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float frame_h = ImGui::GetFrameHeight();
  const float gap = style.ItemSpacing.x;

  constexpr const char *kCopyLabel = ICON_FA_COPY " Copy Params";
  constexpr const char *kResetLabel = ICON_FA_ROTATE_LEFT " Reset";
  constexpr const char *kCloseLabel = ICON_FA_XMARK " Close";

  const float pad_x = style.FramePadding.x * 2.0f + 12.0f;
  const float max_label_w = std::max(
      {ImGui::CalcTextSize(kCopyLabel).x, ImGui::CalcTextSize(kResetLabel).x,
       ImGui::CalcTextSize(kCloseLabel).x});
  const float avail = ImGui::GetContentRegionAvail().x;
  const float ideal_btn_w = std::max(84.0f, max_label_w + pad_x);
  const float max_fit_w = std::max(64.0f, (avail - gap * 2.0f) / 3.0f);
  const float btn_w = std::min(ideal_btn_w, max_fit_w);
  const float cluster_w = btn_w * 3.0f + gap * 2.0f;

  if (avail > cluster_w) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - cluster_w));
  }

  // CTA Pattern A equal-width cluster: [Copy Params] [Reset] [Close]
  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO, 0.08f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO, 0.08f));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  if (ImGui::Button(kCopyLabel, ImVec2(btn_w, frame_h))) {
    const std::string text = formatParamsForClipboard(active_profile, params);
    ImGui::SetClipboardText(text.c_str());
    copied_feedback_seconds_ = kCopiedBannerDurationSec;
  }
  ImGui::PopStyleColor(4);
  Utils::SetTooltipOnHover("Copy current OKLab tuning parameters to clipboard");

  ImGui::SameLine(0.0f, gap);

  if (ImGui::Button(kResetLabel, ImVec2(btn_w, frame_h))) {
    const OklabTuningParams defaults =
        Domain::Replace::makeDefaultOklabTuningParams(active_profile);
    if (params != defaults) {
      params = defaults;
      result.params_changed = true;
      result.updated_params = params;
    }
  }
  Utils::SetTooltipOnHover("Reset sliders to the active profile defaults");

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
  Utils::SetTooltipOnHover("Close OKLab Hybrid Tuning panel (Esc)");
}

OklabTuningDialogResult
OklabTuningDialog::render(const OklabTuningDialogRenderContext &ctx) {
  OklabTuningDialogResult result{};
  result.updated_params = ctx.params;

  if (!is_open_) {
    return result;
  }

  if (copied_feedback_seconds_ > 0.0f) {
    copied_feedback_seconds_ =
        std::max(0.0f, copied_feedback_seconds_ - ImGui::GetIO().DeltaTime);
  }

  ImGui::SetNextWindowSize(ImVec2(kDefaultWidth, kDefaultHeight),
                           ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints(ImVec2(kMinWidth, kMinHeight),
                                      ImVec2(kMaxWidth, kMaxHeight));
  if (focus_requested_) {
    ImGui::SetNextWindowFocus();
    focus_requested_ = false;
  }

  bool open_flag = true;
  if (ImGui::Begin("OKLab Hybrid Tuning###OklabTuningDialog", &open_flag,
                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::GetIO().WantTextInput &&
        ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      open_flag = false;
    }

    OklabTuningParams edited = ctx.params;

    float label_col_w = 148.0f;
    float readout_col_w = 42.0f;
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      label_col_w =
          std::max(144.0f, ImGui::CalcTextSize("Structure (aHash+dHash)").x + 8.0f);
      readout_col_w = std::max(40.0f, ImGui::CalcTextSize("100%").x + 6.0f);
    }

    if (copied_feedback_seconds_ > 0.0f) {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(SC::SuccessText(),
                         ICON_FA_CHECK " Parameters copied to clipboard");
      ImGui::Separator();
    }

    const float footer_h =
        ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y * 3.0f + 4.0f;
    const float body_h =
        std::max(140.0f, ImGui::GetContentRegionAvail().y - footer_h);

    bool changed = false;
    if (ImGui::BeginChild("##OklabTuningBody", ImVec2(0.0f, body_h),
                          ImGuiChildFlags_None)) {
      changed |= renderThresholdSection(edited, label_col_w, readout_col_w);
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      changed |= renderTransparentSection(edited, label_col_w, readout_col_w);
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      changed |= renderOpaqueSection(edited, label_col_w, readout_col_w);
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      changed |= renderAttributeSection(edited, label_col_w, readout_col_w);
    }
    ImGui::EndChild();

    if (changed && edited != ctx.params) {
      result.params_changed = true;
      result.updated_params = edited;
    }

    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(ctx.active_profile, edited, result);
  }
  ImGui::End();

  if (!open_flag && is_open_) {
    close();
    result.closed = true;
  }

  return result;
}

} // namespace MapEditor::UI::Dialogs
