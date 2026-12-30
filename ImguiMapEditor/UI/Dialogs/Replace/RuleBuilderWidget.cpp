#include "UI/Dialogs/Replace/RuleBuilderWidget.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Replace/ReplaceGridSlotVisuals.h"
#include "UI/Dialogs/Replace/RuleDropTargetHelper.h"
#include "UI/Dialogs/Replace/RuleTelemetryBadges.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <format>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
using Domain::Replace::RuleAction;
using Domain::Replace::RuleGroup;
using Services::Replace::CellColumn;
using Services::Replace::DropZone;

constexpr std::array<int, 4> kRuleIconSizePresets{24, 32, 48, 64};
constexpr float kCellGap = 6.0f;
constexpr float kRowCardPadX = 6.0f;

[[nodiscard]] float computeActionColumnWidth(float table_avail_w) {
  float label_w = 0.0f;
  {
    Typography::ScopedFont small_bold(Typography::Role::Small,
                                      Typography::Weight::Bold);
    label_w = std::max({ImGui::CalcTextSize("REPLACE").x,
                        ImGui::CalcTextSize("REMOVE").x,
                        ImGui::CalcTextSize("ACTION").x});
  }
  const ImGuiStyle &style = ImGui::GetStyle();
  const float ideal_w = std::ceil(label_w + style.FramePadding.x * 2.0f +
                                  style.CellPadding.x * 2.0f + 10.0f);
  const float max_w = std::max(72.0f, std::floor(table_avail_w * 0.36f));
  return std::clamp(ideal_w, 72.0f, max_w);
}

[[nodiscard]] bool
wasLastItemLeftInteracted(bool include_disabled = false) noexcept {
  if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemActive()) {
    return true;
  }
  const ImGuiHoveredFlags flags =
      ImGuiHoveredFlags_AllowWhenBlockedByActiveItem |
      (include_disabled ? ImGuiHoveredFlags_AllowWhenDisabled
                        : ImGuiHoveredFlags_None);
  return ImGui::IsItemHovered(flags) &&
         ImGui::IsMouseClicked(ImGuiMouseButton_Left);
}

} // namespace

void RuleBuilderWidget::resetSessionState() noexcept {
  selection_.reset();
  prev_rule_count_ = 0u;
  has_synced_rules_ = false;
  remove_tracker_.reset();
  scroll_has_vbar_ = false;
  chance_editor_.reset();
  tooltip_card_.reset();
}

void RuleBuilderWidget::syncSelection(
    const ReplaceDialogRenderContext &ctx) noexcept {
  clampSelection(ctx.rule_model);
  const size_t rule_count = ctx.rule_model ? ctx.rule_model->getRuleCount() : 0u;
  if (rule_count == 0u) {
    selection_.reset();
    prev_rule_count_ = 0u;
    has_synced_rules_ = true;
    return;
  }

  if (has_synced_rules_ && rule_count > prev_rule_count_) {
    const size_t newest_row = rule_count - 1u;
    if (const RuleGroup *group = ctx.rule_model->getRule(newest_row)) {
      selectDefaultCellForRow(newest_row, *group);
    }
  }
  prev_rule_count_ = rule_count;
  has_synced_rules_ = true;

  if (!selection_.has_value()) {
    if (ctx.selected_suggestion_item_id != 0u) {
      for (size_t row = 0u; row < rule_count; ++row) {
        const RuleGroup *group = ctx.rule_model->getRule(row);
        if (!group) {
          continue;
        }
        const auto it = std::ranges::find(group->sources,
                                          ctx.selected_suggestion_item_id);
        if (it != group->sources.end()) {
          selection_ = RuleCellSelection{
              row, CellColumn::Source,
              static_cast<size_t>(it - group->sources.begin())};
          return;
        }
      }
    }
    if (const RuleGroup *first = ctx.rule_model->getRule(0u)) {
      selectDefaultCellForRow(0u, *first);
    }
  }
}

void RuleBuilderWidget::clampSelection(
    const Services::Replace::RuleModel *model) noexcept {
  if (!selection_ || !model || selection_->row >= model->getRuleCount()) {
    selection_.reset();
    return;
  }
  const RuleGroup *group = model->getRule(selection_->row);
  if (!group) {
    selection_.reset();
    return;
  }
  const size_t count = (selection_->column == CellColumn::Source)
                           ? group->sources.size()
                           : group->targets.size();
  if (count == 0u || selection_->index >= count) {
    selection_.reset();
  }
}

void RuleBuilderWidget::selectDefaultCellForRow(
    size_t row, const RuleGroup &group) noexcept {
  if (!group.sources.empty()) {
    selection_ = RuleCellSelection{row, CellColumn::Source, 0u};
  } else if (!group.targets.empty()) {
    selection_ = RuleCellSelection{row, CellColumn::Target, 0u};
  }
}

void RuleBuilderWidget::emitDeleteSelectedCell(
    const Services::Replace::RuleModel *model,
    ReplaceActionList &actions_out) const {
  if (!selection_ || !model || selection_->row >= model->getRuleCount()) {
    return;
  }
  actions_out.push_back(RemoveRuleCellAction{
      selection_->row, selection_->column, selection_->index});
}

void RuleBuilderWidget::emitDuplicateSelectedRow(
    const Services::Replace::RuleModel *model,
    ReplaceActionList &actions_out) const {
  if (!selection_ || !model || selection_->row >= model->getRuleCount()) {
    return;
  }
  actions_out.push_back(DuplicateRuleRowAction{selection_->row});
}

void RuleBuilderWidget::renderHeader(
    const ReplaceDialogRenderContext &ctx) const {
  const size_t rule_count = ctx.rule_model ? ctx.rule_model->getRuleCount() : 0u;
  std::array<char, 40> title_buf{};
  *std::format_to_n(title_buf.data(), title_buf.size() - 1u,
                    "RULE BUILDER ({})", rule_count)
       .out = '\0';
  {
    Typography::ScopedFont hdr_font(Typography::Role::Body,
                                    Typography::Weight::Bold);
    ImGui::TextColored(SC::HeaderText(), "%s", title_buf.data());
  }

  const bool has_set_name = !ctx.active_rule_set_name.empty();
  if (!has_set_name && !(ctx.rules_dirty && rule_count > 0u)) {
    return;
  }

  const std::string_view raw_name =
      has_set_name ? ctx.active_rule_set_name : std::string_view("Unsaved");
  ImGui::SameLine(0.0f, 0.0f);
  Typography::ScopedFont sub_font(Typography::Role::Body,
                                  Typography::Weight::Regular);
  const float sep_w = ImGui::CalcTextSize(" - ").x;
  const float star_w = ctx.rules_dirty ? ImGui::CalcTextSize(" *").x : 0.0f;
  const float avail_w = ImGui::GetContentRegionAvail().x - sep_w - star_w - 2.0f;
  if (avail_w > 18.0f) {
    ImGui::TextColored(SC::MutedText(), " - ");
    ImGui::SameLine(0.0f, 0.0f);
    std::array<char, 128> name_buf{};
    const std::string_view shown =
        ellipsizeUtf8Line(raw_name, avail_w, name_buf.data(), name_buf.size());
    ImGui::TextColored(has_set_name ? SC::TextPrimary() : SC::MutedText(),
                       "%.*s", static_cast<int>(shown.size()), shown.data());
    if (shown.size() != raw_name.size()) {
      Utils::SetTooltipOnHover(raw_name);
    }
    if (ctx.rules_dirty) {
      ImGui::SameLine(0.0f, 0.0f);
      ImGui::TextColored(SC::WarningText(), " *");
      Utils::SetTooltipOnHover("Unsaved rule changes (Ctrl+S to save)");
    }
  } else if (ctx.rules_dirty) {
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::TextColored(SC::WarningText(), "*");
    Utils::SetTooltipOnHover("Unsaved rule changes (Ctrl+S to save)");
  }
}

void RuleBuilderWidget::renderToolbar(const ReplaceDialogRenderContext &ctx,
                                      ReplaceDialogViewSettings &settings,
                                      bool *settings_dirty_out,
                                      ReplaceActionList &actions_out) {
  const float btn_sz = ImGui::GetFrameHeight();
  constexpr float kGap = 2.0f;
  const bool has_rules =
      (ctx.rule_model != nullptr && ctx.rule_model->getRuleCount() > 0u);
  const bool can_undo = (ctx.rule_model != nullptr && ctx.rule_model->canUndo());
  const bool can_redo = (ctx.rule_model != nullptr && ctx.rule_model->canRedo());

  if (Utils::RenderSquareIconButton("rule_labels", ICON_FA_TAG,
                                    "Toggle item labels in rule builder",
                                    settings.rule_show_labels, false, SC::INFO,
                                    btn_sz)) {
    settings.rule_show_labels = !settings.rule_show_labels;
    if (settings_dirty_out) {
      *settings_dirty_out = true;
    }
  }
  ImGui::SameLine(0.0f, kGap);
  Utils::RenderSquareMenuButton(
      "rule_icon_size", ICON_FA_MAXIMIZE, "Rule icon size",
      "##RuleIconSizePopup",
      [&]() {
        const int cur = normalizeReplaceRuleIconSize(settings.rule_icon_size);
        for (const int sz : kRuleIconSizePresets) {
          std::array<char, 24> buf{};
          *std::format_to_n(buf.data(), buf.size() - 1u, "{}x{}", sz, sz).out =
              '\0';
          if (ImGui::MenuItem(buf.data(), nullptr, cur == sz)) {
            settings.rule_icon_size = sz;
            if (settings_dirty_out) {
              *settings_dirty_out = true;
            }
          }
        }
      },
      false, false, SC::INFO, btn_sz);
  ImGui::SameLine(0.0f, kGap + 6.0f);
  const bool can_count = has_rules && !ctx.is_planning;
  if (Utils::RenderSquareIconButton(
          "rule_dry_run_count", ICON_FA_MAGNIFYING_GLASS,
          can_count ? "Count matches in current scope (dry-run scan)"
                    : (ctx.is_planning
                           ? "Dry-run scan is already in progress"
                           : "Add at least one rule to count matches"),
          false, !can_count, SC::INFO, btn_sz)) {
    actions_out.push_back(TriggerManualDryRunCountAction{});
  }
  ImGui::SameLine(0.0f, kGap + 6.0f);
  if (Utils::RenderSquareIconButton(
          "rule_undo", ICON_FA_ROTATE_LEFT,
          can_undo ? "Undo rule edit (Ctrl+Z)" : "Nothing to undo", false,
          !can_undo, SC::INFO, btn_sz)) {
    actions_out.push_back(RuleUndoAction{});
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton(
          "rule_redo", ICON_FA_ROTATE_RIGHT,
          can_redo ? "Redo rule edit (Ctrl+Y / Ctrl+Shift+Z)"
                   : "Nothing to redo",
          false, !can_redo, SC::INFO, btn_sz)) {
    actions_out.push_back(RuleRedoAction{});
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton(
          "rule_save", ICON_FA_FLOPPY_DISK,
          has_rules ? "Save active rule set (Ctrl+S)"
                    : "Add at least one rule before saving",
          false, !has_rules, SC::INFO, btn_sz)) {
    actions_out.push_back(SaveActiveRuleSetAction{});
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton(
          "rule_clear_all", ICON_FA_BROOM,
          has_rules ? "Clear all rules" : "No rules to clear", false,
          !has_rules, SC::DANGER, btn_sz)) {
    actions_out.push_back(ClearAllRulesRequestedAction{});
  }
}

void RuleBuilderWidget::renderColumnHeader(float action_col_w, float left_inset,
                                           float table_w) const {
  Typography::ScopedFont small_bold(Typography::Role::Small,
                                    Typography::Weight::Bold);
  if (left_inset > 0.0f) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + left_inset);
  }
  if (ImGui::BeginTable("##RuleStickyHeader", 3,
                        ImGuiTableFlags_SizingStretchProp |
                            ImGuiTableFlags_NoSavedSettings,
                        ImVec2(table_w, 0.0f))) {
    ImGui::TableSetupColumn("IF FOUND", ImGuiTableColumnFlags_WidthStretch,
                            0.42f);
    ImGui::TableSetupColumn("ACTION", ImGuiTableColumnFlags_WidthFixed,
                            action_col_w);
    ImGui::TableSetupColumn("THEN", ImGuiTableColumnFlags_WidthStretch, 0.58f);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(SC::MutedText(), "IF FOUND");
    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(SC::MutedText(), "ACTION");
    ImGui::TableSetColumnIndex(2);
    ImGui::TextColored(SC::MutedText(), "THEN");
    ImGui::EndTable();
  }
  ImGui::Separator();
}

void RuleBuilderWidget::renderActionPill(size_t row, const RuleGroup &group,
                                         ReplaceActionList &actions_out) {
  const char *label = group.remove
                          ? "REMOVE"
                          : (group.action == RuleAction::Add ? "ADD" : "REPLACE");
  const ImVec4 bg = group.remove
                        ? SC::DANGER
                        : (group.action == RuleAction::Add ? SC::SAVED : SC::INFO);
  const float pill_h = std::max(24.0f, ImGui::GetFrameHeight());

  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                      ImVec2(4.0f, ImGui::GetStyle().FramePadding.y));
  ImGui::PushStyleColor(ImGuiCol_Button, bg);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(bg, 0.08f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(bg, 0.08f));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(bg));
  {
    Typography::ScopedFont small_bold(Typography::Role::Small,
                                      Typography::Weight::Bold);
    if (ImGui::Button(label, ImVec2(-FLT_MIN, pill_h))) {
      actions_out.push_back(CycleRuleActionAction{row});
    }
  }
  ImGui::PopStyleColor(4);
  ImGui::PopStyleVar(1);
  Utils::SetTooltipOnHover(
      "Click to cycle mode: REPLACE -> ADD -> REMOVE (right-click for menu)");

  if (ImGui::BeginPopupContextItem("##action_pill_ctx")) {
    if (ImGui::MenuItem("Replace the item", nullptr,
                        !group.remove && group.action == RuleAction::Replace)) {
      actions_out.push_back(SetRuleActionAction{row, RuleAction::Replace, false});
    }
    if (ImGui::MenuItem("Add the item as well", nullptr,
                        !group.remove && group.action == RuleAction::Add)) {
      actions_out.push_back(SetRuleActionAction{row, RuleAction::Add, false});
    }
    if (ImGui::MenuItem("Delete the found items", nullptr, group.remove)) {
      actions_out.push_back(SetRuleActionAction{row, RuleAction::Replace, true});
    }
    ImGui::EndPopup();
  }
}

void RuleBuilderWidget::renderRowHeader(size_t row, const RuleGroup &group,
                                        float frame_h,
                                        const ReplaceDialogRenderContext &ctx,
                                        bool &interactive_clicked_out,
                                        ReplaceActionList &actions_out) {
  const auto markInteractive = [&](bool include_disabled = false) noexcept {
    if (!interactive_clicked_out && wasLastItemLeftInteracted(include_disabled)) {
      interactive_clicked_out = true;
    }
  };
  {
    Typography::ScopedFont small_bold(Typography::Role::Small,
                                      Typography::Weight::Bold);
    std::array<char, 24> idx_buf{};
    *std::format_to_n(idx_buf.data(), idx_buf.size() - 1u, "#{}", row + 1u)
         .out = '\0';
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(SC::MutedText(), "%s", idx_buf.data());
  }
  if (row < ctx.row_telemetry.size()) {
    const size_t prev_actions = actions_out.size();
    RuleTelemetryBadges::render(ctx.row_telemetry[row], ctx.scope, group.action,
                                true, 8.0f, &actions_out);
    if (actions_out.size() > prev_actions) {
      interactive_clicked_out = true;
    }
  }

  const float right_btns_w = frame_h * 3.0f + 4.0f;
  const float line_start_x = ImGui::GetCursorPosX();
  const float target_x =
      line_start_x + ImGui::GetContentRegionAvail().x - right_btns_w;
  const float prev_right_x =
      ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX();
  if (target_x >= prev_right_x + 6.0f) {
    ImGui::SameLine();
    ImGui::SetCursorPosX(target_x);
  } else {
    ImGui::SetCursorPosX(std::max(line_start_x, target_x));
  }

  const bool can_edit_chances = !group.remove && !group.targets.empty();
  const ImVec2 sliders_pos = ImGui::GetCursorScreenPos();
  if (Utils::RenderSquareIconButton(
          "row_chances", ICON_FA_SLIDERS,
          can_edit_chances
              ? "Edit target chance budget"
              : (group.remove ? "Chances are unused in Remove mode"
                              : "Add targets to edit chances"),
          false, !can_edit_chances, SC::INFO, frame_h)) {
    interactive_clicked_out = true;
    chance_editor_.openPopover(
        row, ImVec2(sliders_pos.x, sliders_pos.y + frame_h + 2.0f));
  }
  markInteractive(true);
  ImGui::SameLine(0.0f, 2.0f);
  if (Utils::RenderSquareIconButton(
          "row_trash", ICON_FA_TRASH,
          group.remove ? "Stop deleting and keep targets"
                       : "Delete matched items (Remove mode)",
          group.remove, false, SC::DANGER, frame_h)) {
    interactive_clicked_out = true;
    actions_out.push_back(ToggleRuleRemoveAction{row});
  }
  markInteractive();
  if (ImGui::BeginPopupContextItem("##row_trash_ctx")) {
    if (ImGui::MenuItem(group.remove ? "Stop deleting and keep targets"
                                     : "Delete the found items")) {
      actions_out.push_back(ToggleRuleRemoveAction{row});
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine(0.0f, 2.0f);
  if (Utils::RenderSquareIconButton("row_delete", ICON_FA_XMARK, "Remove rule",
                                    false, false, SC::DANGER, frame_h)) {
    interactive_clicked_out = true;
    actions_out.push_back(DeleteRuleRowAction{row});
  }
  markInteractive();
}

void RuleBuilderWidget::renderRuleRow(
    size_t row, const RuleGroup &group, float action_col_w,
    const ReplaceDialogRenderContext &ctx,
    const ReplaceDialogViewSettings &settings,
    const PaletteSlotColors &slot_colors, int64_t anim_ms,
    uint16_t &hovered_item_out, ReplaceActionList &actions_out) {
  const float icon_sz =
      static_cast<float>(normalizeReplaceRuleIconSize(settings.rule_icon_size));
  const float cell_w = paletteGridCellWidth(icon_sz);
  const float frame_h = ImGui::GetFrameHeight();
  const bool row_selected = selection_.has_value() && selection_->row == row;

  ImGui::PushID(static_cast<int>(row));

  ImVec4 row_bg = ImGui::GetStyleColorVec4(ImGuiCol_ChildBg);
  if (group.remove) {
    const ImVec4 d = SC::DangerText();
    row_bg = ImVec4(d.x, d.y, d.z, 0.16f);
  } else if ((row % 2u) == 1u) {
    row_bg = SC::FieldTint(SC::MUTED, SC::IsLightTheme() ? 0.05f : 0.08f);
  }
  const ImVec4 border_col =
      row_selected ? SC::InfoText() : ImGui::GetStyleColorVec4(ImGuiCol_Border);

  ImGui::PushStyleColor(ImGuiCol_ChildBg, row_bg);
  ImGui::PushStyleColor(ImGuiCol_Border, border_col);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 4.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, row_selected ? 1.5f : 1.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kRowCardPadX, 5.0f));

  if (ImGui::BeginChild("##row_card", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
    bool interactive_clicked = false;
    const auto markInteractive = [&]() noexcept {
      if (!interactive_clicked && wasLastItemLeftInteracted(false)) {
        interactive_clicked = true;
      }
    };
    renderRowHeader(row, group, frame_h, ctx, interactive_clicked, actions_out);

    ImVec2 src_col_min{};
    float src_col_w = 0.0f;
    ImVec2 tgt_col_min{};
    float tgt_col_w = 0.0f;
    bool tgt_cell_swap_active = false;
    bool body_rendered = false;

    auto renderCellColumn = [&](CellColumn col, DropZone zone, size_t item_count,
                                bool remove_mode, ImVec2 &col_min_out,
                                float &col_w_out) {
      col_min_out = ImGui::GetCursorScreenPos();
      col_w_out = std::max(cell_w, ImGui::GetContentRegionAvail().x);
      const int per_line = std::max(
          1, static_cast<int>(std::floor((col_w_out + kCellGap) /
                                         (cell_w + kCellGap))));
      int placed = 0;
      for (size_t i = 0u; i < item_count; ++i) {
        if (placed > 0 && (placed % per_line) != 0) {
          ImGui::SameLine(0.0f, kCellGap);
        }
        renderInteractiveRuleCell(
            {.row = row,
             .column = col,
             .index = i,
             .group = &group,
             .icon_size = icon_sz,
             .show_labels = settings.rule_show_labels,
             .ctx = &ctx,
             .slot_colors = &slot_colors,
             .anim_ms = anim_ms},
            remove_tracker_, selection_, chance_editor_, tooltip_card_,
            hovered_item_out, tgt_cell_swap_active, actions_out);
        markInteractive();
        ++placed;
      }
      if (placed > 0 && (placed % per_line) != 0) {
        ImGui::SameLine(0.0f, kCellGap);
      }
      renderRuleAddDropSlot(zone, remove_mode, icon_sz, slot_colors);
      markInteractive();
    };

    if (ImGui::BeginTable("##row_body", 3,
                          ImGuiTableFlags_SizingStretchProp |
                              ImGuiTableFlags_NoSavedSettings)) {
      body_rendered = true;
      ImGui::TableSetupColumn("Src", ImGuiTableColumnFlags_WidthStretch, 0.42f);
      ImGui::TableSetupColumn("Act", ImGuiTableColumnFlags_WidthFixed,
                              action_col_w);
      ImGui::TableSetupColumn("Tgt", ImGuiTableColumnFlags_WidthStretch, 0.58f);
      ImGui::TableNextRow();

      ImGui::TableSetColumnIndex(0);
      renderCellColumn(CellColumn::Source, DropZone::Source,
                       group.sources.size(), false, src_col_min, src_col_w);

      ImGui::TableSetColumnIndex(1);
      renderActionPill(row, group, actions_out);
      markInteractive();

      ImGui::TableSetColumnIndex(2);
      renderCellColumn(CellColumn::Target, DropZone::Target,
                       group.targets.size(), group.remove, tgt_col_min,
                       tgt_col_w);
      if (!group.remove && !group.targets.empty()) {
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        chance_editor_.renderInlineBudgetBar(
            row, group,
            std::max(40.0f, ImGui::GetContentRegionAvail().x - 6.0f));
        markInteractive();
      }
      ImGui::EndTable();
    }

    if (body_rendered) {
      const float bottom_y = ImGui::GetCursorScreenPos().y;
      registerRuleColumnDropZone("##src_col_drop", src_col_min, src_col_w,
                                 cell_w, bottom_y, row, DropZone::Source, true,
                                 actions_out);
      if (!tgt_cell_swap_active) {
        registerRuleColumnDropZone("##tgt_col_drop", tgt_col_min, tgt_col_w,
                                   cell_w, bottom_y, row, DropZone::Target,
                                   !group.remove, actions_out);
      }
    }

    if (!interactive_clicked &&
        ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows |
                               ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
        ImGui::GetDragDropPayload() == nullptr) {
      selectDefaultCellForRow(row, group);
      if (!group.sources.empty() && group.sources.front() != 0u) {
        actions_out.push_back(SelectSuggestionSourceAction{group.sources.front()});
      } else if (!group.targets.empty() && group.targets.front().id != 0u) {
        actions_out.push_back(
            SelectSuggestionSourceAction{group.targets.front().id});
      }
    }

    if (ImGui::BeginPopupContextWindow(
            "##row_bg_ctx",
            ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
      selectDefaultCellForRow(row, group);
      if (ImGui::MenuItem(ICON_FA_COPY " Duplicate rule", "Ctrl+D")) {
        actions_out.push_back(DuplicateRuleRowAction{row});
      }
      if (ImGui::MenuItem(ICON_FA_TRASH " Remove rule")) {
        actions_out.push_back(DeleteRuleRowAction{row});
      }
      ImGui::EndPopup();
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar(3);
  ImGui::PopStyleColor(2);

  ImGui::Dummy(ImVec2(0.0f, 3.0f));
  ImGui::PopID();
}

void RuleBuilderWidget::renderHoverTooltip(const ReplaceDialogRenderContext &ctx,
                                           const PaletteSlotColors &slot_colors,
                                           uint16_t hovered_item_id,
                                           int64_t anim_ms) {
  const double now_sec = ImGui::GetTime();
  if (!ctx.tooltips_enabled || hovered_item_id == 0u ||
      ImGui::GetDragDropPayload() != nullptr) {
    static_cast<void>(tooltip_card_.updateHoverTarget(nullptr, 0u, now_sec,
                                                      ctx.tooltip_delay_ms));
    return;
  }
  if (!tooltip_card_.updateHoverTarget(nullptr, hovered_item_id, now_sec,
                                       ctx.tooltip_delay_ms)) {
    return;
  }
  if (ctx.client_data) {
    tooltip_card_.renderTooltip({
        .brush = nullptr,
        .rawItemId = hovered_item_id,
        .brushRegistry = ctx.brush_registry,
        .clientData = ctx.client_data,
        .technicalItems = ctx.technical_items,
        .spriteManager = ctx.sprite_manager,
        .uiAnimationMode = ctx.ui_animation_mode,
        .tileSize = ctx.tooltip_tile_size,
        .elapsedMs = anim_ms,
        .nowSeconds = now_sec,
        .isLightTheme = slot_colors.isLightTheme,
    });
  } else if (ImGui::BeginTooltip()) {
    const Domain::ItemType *type =
        ctx.item_store ? ctx.item_store->getItemTypeByServerId(hovered_item_id)
                       : nullptr;
    const std::string title = formatRawBrushTitle(hovered_item_id, type);
    ImGui::TextUnformatted(title.data(), title.data() + title.size());
    ImGui::EndTooltip();
  }
}

void RuleBuilderWidget::render(const ReplaceDialogRenderContext &ctx,
                               ReplaceDialogViewSettings &settings,
                               bool *settings_dirty_out,
                               ReplaceActionList &actions_out) {
  remove_tracker_.beginFrame();
  syncSelection(ctx);
  renderHeader(ctx);
  renderToolbar(ctx, settings, settings_dirty_out, actions_out);

  const ImGuiStyle &style = ImGui::GetStyle();
  const float left_inset = style.WindowPadding.x + kRowCardPadX;
  const float right_inset =
      style.WindowPadding.x + kRowCardPadX +
      (scroll_has_vbar_ ? style.ScrollbarSize : 0.0f);
  const float table_w = std::max(
      120.0f, ImGui::GetContentRegionAvail().x - left_inset - right_inset);
  const float action_col_w = computeActionColumnWidth(table_w);
  renderColumnHeader(action_col_w, left_inset, table_w);

  const PaletteSlotColors slot_colors = resolvePaletteSlotColors();
  const int64_t anim_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
  uint16_t hovered_item_id = 0u;

  if (ImGui::BeginChild("##RuleBuilderScroll", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders)) {
    scroll_has_vbar_ = (ImGui::GetScrollMaxY() > 0.0f);
    const size_t count = ctx.rule_model ? ctx.rule_model->getRuleCount() : 0u;
    for (size_t row = 0u; row < count; ++row) {
      if (const RuleGroup *group = ctx.rule_model->getRule(row)) {
        renderRuleRow(row, *group, action_col_w, ctx, settings, slot_colors,
                      anim_ms, hovered_item_id, actions_out);
      }
    }
    renderNewRuleDropZoneBanner(count == 0u, actions_out);
  }
  ImGui::EndChild();

  chance_editor_.renderPopover(ctx, actions_out);
  renderHoverTooltip(ctx, slot_colors, hovered_item_id, anim_ms);
}

} // namespace MapEditor::UI::Dialogs
