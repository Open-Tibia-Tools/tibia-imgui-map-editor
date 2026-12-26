#include "UI/Dialogs/Replace/ReplaceDialog.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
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

[[nodiscard]] const char *scopeLabel(ReplaceScope scope) noexcept {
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
}

void ReplaceDialog::raise() noexcept {
  if (is_open_) {
    focus_requested_ = true;
  }
}

void ReplaceDialog::close() noexcept {
  is_open_ = false;
  focus_requested_ = false;
  last_hold_before_ = false;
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
  if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) ||
      ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) ||
      ImGui::GetIO().WantTextInput) {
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
    } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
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

  ImGui::PushStyleColor(ImGuiCol_PlotHistogram, SC::INFO);
  ImGui::ProgressBar(frac, ImVec2(bar_w, frame_h), label.data());
  ImGui::PopStyleColor(1);

  ImGui::SameLine(0.0f, gap);
  if (ImGui::Button(kCancelScan, ImVec2(cancel_w, frame_h))) {
    actions_out.push_back(CancelPlanningAction{});
  }
  Utils::SetTooltipOnHover("Cancel the active map scan");
  ImGui::Spacing();
}

void ReplaceDialog::renderFooter(const ReplaceDialogRenderContext &ctx,
                                 ReplaceActionList &actions_out) {
  renderPlanningBar(ctx, actions_out);

  const ImGuiStyle &style = ImGui::GetStyle();
  const float frame_h = ImGui::GetFrameHeight();
  const float gap = style.ItemSpacing.x;

  // Scope selector
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::MutedText(), "Scope:");
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::SetNextItemWidth(112.0f);
  if (ImGui::BeginCombo("##ReplaceScopeCombo", scopeLabel(ctx.scope))) {
    for (size_t i = 0u; i < kScopeItems.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const auto [scope_val, lbl] = kScopeItems[i];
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

  // P04 Live Preview controls
  ImGui::SameLine(0.0f, gap + 6.0f);
  {
    const bool active = ctx.live_preview_enabled;
    if (active) {
      ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO, 0.08f));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO, 0.08f));
      ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
    }
    if (ImGui::Button(ICON_FA_EYE " Live Preview")) {
      actions_out.push_back(ToggleLivePreviewAction{!active});
    }
    if (active) {
      ImGui::PopStyleColor(4);
    }
    if (active && ctx.preview_affected_tiles > 0u) {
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
  ImGui::Button("Before");
  const bool hold_now = ctx.live_preview_enabled && ImGui::IsItemActive();
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      "Hold to temporarily hide the preview overlay and compare the original map",
      ImGuiHoveredFlags_AllowWhenDisabled);
  if (hold_now != last_hold_before_) {
    last_hold_before_ = hold_now;
    actions_out.push_back(SetPreviewHoldBeforeAction{hold_now});
  }

  // P10 Post-borderize opt-in checkbox (default OFF)
  ImGui::SameLine(0.0f, gap + 6.0f);
  bool post_borderize = ctx.post_borderize;
  if (ImGui::Checkbox("Re-align borders & walls", &post_borderize)) {
    actions_out.push_back(SetPostBorderizeAction{post_borderize});
  }
  Utils::SetTooltipOnHover(
      "Optional: borderize and align affected tiles and neighbors after "
      "replacing items, all inside a single Ctrl+Z undo operation.");

  // Pattern A right-aligned equal-width cluster: [Execute Replace] [Close]
  constexpr const char *kExecuteLabel = ICON_FA_PLAY " Execute Replace";
  constexpr const char *kCloseLabel = ICON_FA_XMARK " Close";
  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  const float btn_w = std::max(
      116.0f, std::max(ImGui::CalcTextSize(kExecuteLabel).x,
                       ImGui::CalcTextSize(kCloseLabel).x) +
                  pad_x);
  const float cluster_w = btn_w * 2.0f + gap;
  const float line_start_x = ImGui::GetCursorPosX();
  const float target_x =
      line_start_x + ImGui::GetContentRegionAvail().x - cluster_w;
  const float prev_right_x =
      ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX();
  if (target_x >= prev_right_x + gap) {
    ImGui::SameLine();
    ImGui::SetCursorPosX(target_x);
    footer_wrapped_ = false;
  } else {
    ImGui::SetCursorPosX(std::max(line_start_x, target_x));
    footer_wrapped_ = true;
  }

  // Primary CTA: Execute Replace
  ImGui::BeginDisabled(ctx.is_planning);
  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO, 0.08f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO, 0.08f));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  if (ImGui::Button(kExecuteLabel, ImVec2(btn_w, frame_h)) && !ctx.is_planning) {
    actions_out.push_back(ExecuteReplaceAction{});
  }
  ImGui::PopStyleColor(4);
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover("Scan scope and confirm replacement rules",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine(0.0f, gap);

  // Subtle neutral Close strictly rightmost
  ImVec4 close_bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
  close_bg.w *= 0.50f;
  ImGui::PushStyleColor(ImGuiCol_Button, close_bg);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  if (ImGui::Button(kCloseLabel, ImVec2(btn_w, frame_h))) {
    actions_out.push_back(RequestCloseAction{});
  }
  ImGui::PopStyleVar(1);
  ImGui::PopStyleColor(1);
  Utils::SetTooltipOnHover("Close Advanced Replace Tool (Esc)");
}

ReplaceActionList ReplaceDialog::render(const ReplaceDialogRenderContext &ctx) {
  ReplaceActionList actions;
  if (!is_open_) {
    if (last_hold_before_) {
      last_hold_before_ = false;
      actions.push_back(SetPreviewHoldBeforeAction{false});
    }
    return actions;
  }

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
  if (ImGui::Begin("Advanced Replace Tool###ReplaceToolDialog", &open_flag,
                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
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

    const float frame_h = ImGui::GetFrameHeightWithSpacing();
    const float extra_plan_h = ctx.is_planning ? (frame_h + 4.0f) : 0.0f;
    const bool reserve_wrapped_footer =
        footer_wrapped_ || (ImGui::GetContentRegionAvail().x < 960.0f);
    const float extra_wrap_h = reserve_wrapped_footer ? frame_h : 0.0f;
    const float footer_h = frame_h + ImGui::GetStyle().ItemSpacing.y * 3.0f +
                           extra_plan_h + extra_wrap_h + 6.0f;
    const float body_h =
        std::max(180.0f, ImGui::GetContentRegionAvail().y - footer_h);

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
        library_panel_.render(ctx, settings, ctx.settings_dirty_out, actions);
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
                                  actions);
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
    renderFooter(ctx, actions);
  }
  ImGui::End();

  if (!open_flag) {
    // Route title-bar 'X' through RequestCloseAction so dirty-rules prompt works
    actions.push_back(RequestCloseAction{});
  }

  return actions;
}

} // namespace MapEditor::UI::Dialogs
