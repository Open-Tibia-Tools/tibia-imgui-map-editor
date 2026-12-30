#include "UI/Dialogs/Replace/ReplaceDialog.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/FeedbackBanner.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <format>
#include <imgui.h>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
using Domain::Replace::ReplaceScope;

constexpr std::array<std::pair<ReplaceScope, const char *>, 3> kScopeItems{{
    {ReplaceScope::Selection, "Selection"},
    {ReplaceScope::Viewport, "Viewport"},
    {ReplaceScope::AllMap, "All Map"},
}};

constexpr const char *kExecuteLabel = ICON_FA_PLAY " Execute Replace";
constexpr const char *kCloseLabel = ICON_FA_XMARK " Close";
constexpr const char *kBeforeLabel = ICON_FA_EYE_SLASH " Before";
constexpr const char *kPostBorderizeLabel = "Re-align borders & walls";

[[nodiscard]] const char *scopeDisplayLabel(ReplaceScope scope,
                                            bool has_selection) noexcept {
  if (scope == ReplaceScope::Selection) {
    return has_selection ? "Selection" : "Selection (empty)";
  }
  for (const auto &[s, lbl] : kScopeItems) {
    if (s == scope) {
      return lbl;
    }
  }
  return "Viewport";
}

} // namespace

void ReplaceDialog::open() noexcept {
  is_open_ = true;
  focus_requested_ = true;
  escape_guard_.reset();
}

void ReplaceDialog::raise() noexcept {
  if (is_open_) {
    focus_requested_ = true;
  }
}

void ReplaceDialog::close() noexcept {
  is_open_ = false;
  is_focused_ = false;
  focus_requested_ = false;
  last_hold_before_ = false;
  escape_guard_.reset();
  rule_builder_.resetSessionState();
  suggestions_panel_.reset();
}

void ReplaceDialog::clearBrushReferences() noexcept {
  library_panel_.clearBrushReferences();
}

void ReplaceDialog::resetSessionUiState() noexcept {
  last_hold_before_ = false;
  library_panel_.resetSessionState();
  rule_builder_.resetSessionState();
  suggestions_panel_.reset();
  saved_rules_panel_.reset();
}

void ReplaceDialog::handleShortcuts(const ReplaceDialogRenderContext &ctx,
                                    ReplaceActionList &actions_out) {
  const bool esc_safe =
      escape_guard_.consumeEscapeIfSafe(ImGui::GetDragDropPayload() != nullptr);
  if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) ||
      ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) ||
      ImGui::GetIO().WantTextInput ||
      ImGui::GetDragDropPayload() != nullptr ||
      ImGui::IsAnyItemActive()) {
    return;
  }

  const ImGuiIO &io = ImGui::GetIO();
  if (io.KeyCtrl && !io.KeyAlt) {
    if (ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
      if (io.KeyShift) {
        actions_out.push_back(RuleRedoAction{});
      } else {
        actions_out.push_back(RuleUndoAction{});
      }
      return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Y, false)) {
      actions_out.push_back(RuleRedoAction{});
      return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_S, false)) {
      if (io.KeyShift) {
        actions_out.push_back(OpenSaveAsDialogAction{});
      } else {
        actions_out.push_back(SaveActiveRuleSetAction{});
      }
      return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_D, false)) {
      rule_builder_.emitDuplicateSelectedRow(ctx.rule_model, actions_out);
      return;
    }
  }

  if (!io.KeyCtrl && !io.KeyAlt && !io.KeyShift) {
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
      rule_builder_.emitDeleteSelectedCell(ctx.rule_model, actions_out);
    } else if (esc_safe) {
      if (library_panel_.clearMultiSelection() ||
          suggestions_panel_.clearMultiSelection()) {
        return;
      }
      actions_out.push_back(RequestCloseAction{});
    }
  }
}

void ReplaceDialog::renderPlanningBar(const ReplaceDialogRenderContext &ctx,
                                      ReplaceActionList &actions_out) const {
  if (!ctx.is_planning) {
    return;
  }

  const float frac = std::clamp(ctx.planning_progress, 0.0f, 1.0f);
  const int pct =
      std::clamp(static_cast<int>(std::lround(frac * 100.0f)), 0, 100);
  std::array<char, 96> label{};
  *std::format_to_n(label.data(), label.size() - 1u,
                    "Scanning map: {}% ({} / {})", pct, ctx.planning_done_units,
                    ctx.planning_total_units)
       .out = '\0';

  constexpr const char *kCancelScan = ICON_FA_STOP " Cancel";
  const float cancel_w =
      std::max(88.0f, ImGui::CalcTextSize(kCancelScan).x +
                          ImGui::GetStyle().FramePadding.x * 2.0f + 14.0f);
  const float gap = ImGui::GetStyle().ItemSpacing.x;
  const float bar_w =
      std::max(120.0f, ImGui::GetContentRegionAvail().x - cancel_w - gap);
  const float frame_h = ImGui::GetFrameHeight();

  ImGui::PushStyleColor(ImGuiCol_PlotHistogram, SC::ProgressBarFill(SC::INFO));
  ImGui::ProgressBar(frac, ImVec2(bar_w, frame_h), label.data());
  ImGui::PopStyleColor(1);

  ImGui::SameLine(0.0f, gap);
  if (ImGui::Button(kCancelScan, ImVec2(cancel_w, frame_h))) {
    actions_out.push_back(CancelPlanningAction{});
  }
  Utils::SetTooltipOnHover("Cancel the active map scan");
  ImGui::Spacing();
}

ReplaceDialog::FooterLayout
ReplaceDialog::computeFooterLayout(const ReplaceDialogRenderContext &ctx,
                                   float avail_w) const {
  FooterLayout out{};
  const ImGuiStyle &style = ImGui::GetStyle();
  const float frame_h = ImGui::GetFrameHeight();
  const float gap = style.ItemSpacing.x;
  const float group_gap = gap + 6.0f;

  if (ctx.live_preview_enabled) {
    *std::format_to_n(out.preview_label.data(), out.preview_label.size() - 1u,
                      ICON_FA_EYE " Live Preview ({})",
                      ctx.preview_affected_tiles)
         .out = '\0';
  } else {
    *std::format_to_n(out.preview_label.data(), out.preview_label.size() - 1u,
                      ICON_FA_EYE " Live Preview")
         .out = '\0';
  }

  const float max_scope_text_w = std::max({
      ImGui::CalcTextSize("Selection (empty)").x,
      ImGui::CalcTextSize("Viewport").x,
      ImGui::CalcTextSize("All Map").x,
  });
  out.scope_combo_w =
      std::max(112.0f, std::ceil(max_scope_text_w +
                                 style.FramePadding.x * 2.0f + frame_h + 4.0f));
  const float scope_group_w =
      ImGui::CalcTextSize("Scope:").x + 4.0f + out.scope_combo_w;

  const float preview_btn_w =
      ImGui::CalcTextSize(out.preview_label.data()).x +
      style.FramePadding.x * 2.0f;
  const float before_btn_w =
      ImGui::CalcTextSize(kBeforeLabel).x + style.FramePadding.x * 2.0f;
  const float preview_group_w =
      preview_btn_w + 4.0f + frame_h + 4.0f + before_btn_w;

  const float checkbox_w = frame_h + style.ItemInnerSpacing.x +
                           ImGui::CalcTextSize(kPostBorderizeLabel).x;

  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  const float ideal_btn_w =
      std::max(116.0f, std::max(ImGui::CalcTextSize(kExecuteLabel).x,
                                ImGui::CalcTextSize(kCloseLabel).x) +
                           pad_x);
  out.btn_w =
      std::min(ideal_btn_w, std::max(88.0f, (avail_w - gap) * 0.5f));
  out.cluster_w = out.btn_w * 2.0f + gap;

  const float single_line_w = scope_group_w + group_gap + preview_group_w +
                              group_gap + checkbox_w + gap + out.cluster_w;
  if (single_line_w <= avail_w) {
    out.row_count = 1;
    return out;
  }

  // Prefer balanced 2-row footer:
  //   Row 1: Scope + Live Preview controls
  //   Row 2: Re-align checkbox (left) + [Execute Replace] [Close] (right)
  if (scope_group_w + group_gap + preview_group_w <= avail_w &&
      checkbox_w + gap + out.cluster_w <= avail_w) {
    out.preview_new_line = false;
    out.checkbox_new_line = true;
    out.cluster_new_line = false;
    out.row_count = 2;
    return out;
  }

  // Narrow / large-font fallback: deterministic greedy line packing.
  float cur_x = scope_group_w;
  int rows = 1;
  if (cur_x + group_gap + preview_group_w <= avail_w) {
    out.preview_new_line = false;
    cur_x += group_gap + preview_group_w;
  } else {
    out.preview_new_line = true;
    ++rows;
    cur_x = preview_group_w;
  }

  if (cur_x + group_gap + checkbox_w <= avail_w) {
    out.checkbox_new_line = false;
    cur_x += group_gap + checkbox_w;
  } else {
    out.checkbox_new_line = true;
    ++rows;
    cur_x = checkbox_w;
  }

  if (cur_x + gap + out.cluster_w <= avail_w) {
    out.cluster_new_line = false;
  } else {
    out.cluster_new_line = true;
    ++rows;
  }
  out.row_count = rows;
  return out;
}

void ReplaceDialog::renderFooter(const ReplaceDialogRenderContext &ctx,
                                 const FooterLayout &layout,
                                 ReplaceActionList &actions_out) {
  renderPlanningBar(ctx, actions_out);

  const ImGuiStyle &style = ImGui::GetStyle();
  const float frame_h = ImGui::GetFrameHeight();
  const float gap = style.ItemSpacing.x;
  const float group_gap = gap + 6.0f;
  const float line_start_x = ImGui::GetCursorPosX();
  const float avail_w = ImGui::GetContentRegionAvail().x;

  // Scope selector
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::MutedText(), "Scope:");
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::SetNextItemWidth(layout.scope_combo_w);
  if (ImGui::BeginCombo("##ReplaceScopeCombo",
                        scopeDisplayLabel(ctx.scope, ctx.has_selection))) {
    for (size_t i = 0u; i < kScopeItems.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const ReplaceScope scope_val = kScopeItems[i].first;
      const char *lbl = scopeDisplayLabel(scope_val, ctx.has_selection);
      const bool selected = (ctx.scope == scope_val);
      if (ImGui::Selectable(lbl, selected)) {
        if (!selected) {
          actions_out.push_back(ChangeScopeAction{scope_val});
        }
      }
      if (selected) {
        ImGui::SetItemDefaultFocus();
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }

  // Live Preview controls
  if (!layout.preview_new_line) {
    ImGui::SameLine(0.0f, group_gap);
  }
  {
    const bool active = ctx.live_preview_enabled;
    if (active) {
      const ImVec4 info_fg = SC::InfoText();
      ImGui::PushStyleColor(ImGuiCol_Button, SC::BadgeBg(SC::INFO));
      ImGui::PushStyleColor(
          ImGuiCol_ButtonHovered,
          SC::FieldTint(SC::INFO, SC::IsLightTheme() ? 0.22f : 0.28f));
      ImGui::PushStyleColor(
          ImGuiCol_ButtonActive,
          SC::FieldTint(SC::INFO, SC::IsLightTheme() ? 0.30f : 0.36f));
      ImGui::PushStyleColor(ImGuiCol_Text, info_fg);
      ImGui::PushStyleColor(ImGuiCol_Border, info_fg);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    }
    if (ImGui::Button(layout.preview_label.data())) {
      actions_out.push_back(ToggleLivePreviewAction{!active});
    }
    if (active) {
      ImGui::PopStyleVar(1);
      ImGui::PopStyleColor(5);
    }
    if (active) {
      std::array<char, 192> tip{};
      *std::format_to_n(
           tip.data(), tip.size() - 1u,
           "Non-destructive canvas preview overlay - map is not modified until "
           "Execute Replace ({} tile(s) previewed)",
           ctx.preview_affected_tiles)
           .out = '\0';
      Utils::SetTooltipOnHover(tip.data());
    } else {
      Utils::SetTooltipOnHover(
          "Non-destructive canvas preview overlay - map is not modified until "
          "Execute Replace");
    }
  }

  ImGui::SameLine(0.0f, 4.0f);
  if (Utils::RenderSquareIconButton(
          "reroll_preview_seed", ICON_FA_DICE,
          ctx.live_preview_enabled
              ? "Reroll preview seed (committed Execute matches preview)"
              : "Enable Live Preview to reroll random seed",
          false, !ctx.live_preview_enabled, SC::INFO, frame_h)) {
    actions_out.push_back(RerollPreviewSeedAction{});
  }

  ImGui::SameLine(0.0f, 4.0f);
  ImGui::BeginDisabled(!ctx.live_preview_enabled);
  ImGui::Button(kBeforeLabel);
  const bool hold_now = ctx.live_preview_enabled && ImGui::IsItemActive();
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      "Hold to temporarily hide the preview overlay and compare the original map",
      ImGuiHoveredFlags_AllowWhenDisabled);
  if (hold_now != last_hold_before_) {
    last_hold_before_ = hold_now;
    actions_out.push_back(SetPreviewHoldBeforeAction{hold_now});
  }

  // Post-borderize opt-in checkbox (default OFF)
  if (!layout.checkbox_new_line) {
    ImGui::SameLine(0.0f, group_gap);
  }
  bool post_borderize = ctx.post_borderize;
  if (ImGui::Checkbox(kPostBorderizeLabel, &post_borderize)) {
    actions_out.push_back(SetPostBorderizeAction{post_borderize});
  }
  Utils::SetTooltipOnHover(
      "Optional: borderize and align affected tiles and neighbors after "
      "replacing items, all inside a single Ctrl+Z undo operation.");

  // Pattern A right-aligned equal-width cluster: [Execute Replace] [Close]
  const float target_x =
      std::max(line_start_x, line_start_x + avail_w - layout.cluster_w);
  if (!layout.cluster_new_line) {
    ImGui::SameLine();
  }
  ImGui::SetCursorPosX(target_x);

  const bool selection_empty =
      (ctx.scope == ReplaceScope::Selection && !ctx.has_selection);
  const bool execute_disabled =
      ctx.is_planning || !ctx.has_complete_rule || selection_empty;
  const char *execute_tip = "Scan scope and confirm replacement rules";
  if (ctx.is_planning) {
    execute_tip = "A map scan is already in progress";
  } else if (!ctx.has_complete_rule) {
    execute_tip =
        "Add at least one complete rule (IF FOUND + target or Remove mode) "
        "to execute";
  } else if (selection_empty) {
    execute_tip =
        "Select tiles on the map or switch Scope to Viewport / All Map";
  }

  // Primary CTA: Execute Replace
  ImGui::BeginDisabled(execute_disabled);
  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO, 0.08f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO, 0.08f));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  if (ImGui::Button(kExecuteLabel, ImVec2(layout.btn_w, frame_h)) &&
      !execute_disabled) {
    actions_out.push_back(ExecuteReplaceAction{});
  }
  ImGui::PopStyleColor(4);
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(execute_tip, ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine(0.0f, gap);

  // Subtle neutral Close strictly rightmost
  ImVec4 close_bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
  close_bg.w *= 0.50f;
  ImGui::PushStyleColor(ImGuiCol_Button, close_bg);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  if (ImGui::Button(kCloseLabel, ImVec2(layout.btn_w, frame_h))) {
    actions_out.push_back(RequestCloseAction{});
  }
  ImGui::PopStyleVar(1);
  ImGui::PopStyleColor(1);
  Utils::SetTooltipOnHover("Close Advanced Replace Tool (Esc)");
}

ReplaceActionList ReplaceDialog::render(const ReplaceDialogRenderContext &ctx) {
  ReplaceActionList actions;
  if (!is_open_) {
    is_focused_ = false;
    if (last_hold_before_) {
      last_hold_before_ = false;
      actions.push_back(SetPreviewHoldBeforeAction{false});
    }
    return actions;
  }
  is_focused_ = false;

  ReplaceDialogViewSettings &settings =
      ctx.view_settings ? *ctx.view_settings : fallback_settings_;

  if (!size_initialized_) {
    const float w = std::clamp(settings.window_width,
                               Services::ReplaceToolSettings::MIN_WINDOW_WIDTH,
                               3840.0f);
    const float h = std::clamp(settings.window_height,
                               Services::ReplaceToolSettings::MIN_WINDOW_HEIGHT,
                               2160.0f);
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    size_initialized_ = true;
  }
  if (focus_requested_) {
    ImGui::SetNextWindowFocus();
    focus_requested_ = false;
  }

  ImGui::SetNextWindowSizeConstraints(
      ImVec2(Services::ReplaceToolSettings::MIN_WINDOW_WIDTH,
             Services::ReplaceToolSettings::MIN_WINDOW_HEIGHT),
      ImVec2(FLT_MAX, FLT_MAX));

  bool open_flag = true;
  if (ImGui::Begin(windowTitle(ctx.rules_dirty), &open_flag,
                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
    is_focused_ =
        is_open_ && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

    const ImVec2 win_sz = ImGui::GetWindowSize();
    if (win_sz.x >= Services::ReplaceToolSettings::MIN_WINDOW_WIDTH &&
        win_sz.y >= Services::ReplaceToolSettings::MIN_WINDOW_HEIGHT) {
      if (std::abs(settings.window_width - win_sz.x) > 1.0f ||
          std::abs(settings.window_height - win_sz.y) > 1.0f) {
        settings.window_width = win_sz.x;
        settings.window_height = win_sz.y;
        if (ctx.settings_dirty_out) {
          *ctx.settings_dirty_out = true;
        }
      }
    }

    handleShortcuts(ctx, actions);

    if (ctx.banner_visible && !ctx.banner_message.empty()) {
      const auto banner = Widgets::renderFeedbackBanner({
          .severity = ctx.banner_severity,
          .message = ctx.banner_message,
          .action_label = "Dismiss",
          .action_tooltip = "Dismiss this message",
          .id = "##ReplaceDialogFeedbackBanner",
      });
      if (banner.action_clicked) {
        actions.push_back(DismissBannerAction{});
      }
      ImGui::Spacing();
    }

    const ImGuiStyle &style = ImGui::GetStyle();
    const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
    const FooterLayout footer_layout = computeFooterLayout(ctx, avail_w);
    const float row_h = ImGui::GetFrameHeight();
    const float spacing_y = style.ItemSpacing.y;
    const float plan_h = ctx.is_planning ? (row_h + spacing_y * 2.0f) : 0.0f;
    const float rows_h =
        static_cast<float>(footer_layout.row_count) * row_h +
        static_cast<float>(std::max(0, footer_layout.row_count - 1)) *
            spacing_y;
    const float footer_h = plan_h + rows_h + spacing_y * 3.0f + 4.0f;
    const float body_h =
        std::max(180.0f, ImGui::GetContentRegionAvail().y - footer_h);

    rule_builder_.syncSelection(ctx);

    const auto validSelectedRow = [&]() noexcept -> std::optional<size_t> {
      const auto row = rule_builder_.getSelectedRow();
      if (row.has_value() && ctx.rule_model &&
          *row < ctx.rule_model->getRuleCount()) {
        return row;
      }
      return std::nullopt;
    };

    // 4-Column Layout with exact 3 : 4 : 3 : 2 proportions
    if (ImGui::BeginTable("##ReplaceFourColumns", 4,
                          ImGuiTableFlags_BordersInnerV |
                              ImGuiTableFlags_SizingStretchProp |
                              ImGuiTableFlags_NoSavedSettings,
                          ImVec2(0.0f, body_h))) {
      ImGui::TableSetupColumn("Library", ImGuiTableColumnFlags_WidthStretch,
                              3.0f);
      ImGui::TableSetupColumn("RuleBuilder", ImGuiTableColumnFlags_WidthStretch,
                              4.0f);
      ImGui::TableSetupColumn("Suggestions", ImGuiTableColumnFlags_WidthStretch,
                              3.0f);
      ImGui::TableSetupColumn("SavedRules", ImGuiTableColumnFlags_WidthStretch,
                              2.0f);
      ImGui::TableNextRow(ImGuiTableRowFlags_None, body_h);

      ImGui::TableSetColumnIndex(0);
      if (ImGui::BeginChild("##ReplaceColLibrary", ImVec2(0.0f, body_h),
                            ImGuiChildFlags_None)) {
        library_panel_.render(ctx, settings, ctx.settings_dirty_out,
                              validSelectedRow(), actions);
      }
      ImGui::EndChild();

      ImGui::TableSetColumnIndex(1);
      if (ImGui::BeginChild("##ReplaceColRules", ImVec2(0.0f, body_h),
                            ImGuiChildFlags_None)) {
        rule_builder_.render(ctx, settings, ctx.settings_dirty_out, actions);
      }
      ImGui::EndChild();

      ImGui::TableSetColumnIndex(2);
      if (ImGui::BeginChild("##ReplaceColSuggestions", ImVec2(0.0f, body_h),
                            ImGuiChildFlags_None)) {
        suggestions_panel_.render(ctx, settings, ctx.settings_dirty_out,
                                  validSelectedRow(), actions);
      }
      ImGui::EndChild();

      ImGui::TableSetColumnIndex(3);
      if (ImGui::BeginChild("##ReplaceColSaved", ImVec2(0.0f, body_h),
                            ImGuiChildFlags_None)) {
        saved_rules_panel_.render(ctx, actions);
      }
      ImGui::EndChild();

      ImGui::EndTable();
    }

    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(ctx, footer_layout, actions);
  }
  ImGui::End();

  if (!open_flag) {
    // Route title-bar 'X' through RequestCloseAction so dirty-rules prompt works
    actions.push_back(RequestCloseAction{});
  }

  return actions;
}

} // namespace MapEditor::UI::Dialogs
