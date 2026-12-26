#include "UI/Dialogs/Replace/RuleBuilderWidget.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Replace/RuleTelemetryBadges.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <imgui.h>
#include <vector>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
using Domain::Replace::RuleAction;
using Domain::Replace::RuleGroup;
using Services::Replace::CellColumn;
using Services::Replace::DropZone;

constexpr std::array<int, 4> kRuleIconSizePresets{24, 32, 48, 64};
constexpr float kCellGap = 6.0f;
constexpr float kActionColumnWidth = 88.0f;
constexpr float kRemoveBadgeSize = 14.0f;

[[nodiscard]] bool acceptItemDragDrop(DropZone zone, size_t row,
                                      std::optional<size_t> replace_target_idx,
                                      ReplaceActionList &actions_out) {
  const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(kReplaceItemDragPayloadType);
  if (!payload || payload->DataSize != static_cast<int>(sizeof(ReplaceItemDragPayload))) {
    return false;
  }
  ReplaceItemDragPayload data{};
  std::memcpy(&data, payload->Data, sizeof(data));
  const auto span = data.span();
  if (span.empty()) return false;
  actions_out.push_back(DropItemsOnRuleAction{
      .zone = zone, .row = row, .replace_target_index = replace_target_idx,
      .item_ids = std::vector<uint16_t>(span.begin(), span.end()),
  });
  return true;
}

[[nodiscard]] bool acceptRuleCellDrop(DropZone zone, size_t to_row,
                                      std::optional<size_t> replace_target_idx,
                                      CellColumn required_column,
                                      ReplaceActionList &actions_out) {
  const ImGuiPayload *peek = ImGui::GetDragDropPayload();
  if (!peek || !peek->IsDataType(kReplaceRuleCellDragPayloadType) ||
      peek->DataSize != static_cast<int>(sizeof(ReplaceRuleCellDragPayload))) {
    return false;
  }
  ReplaceRuleCellDragPayload preview{};
  std::memcpy(&preview, peek->Data, sizeof(preview));
  if (preview.from_column != required_column) return false;
  if (const ImGuiPayload *accepted = ImGui::AcceptDragDropPayload(kReplaceRuleCellDragPayloadType)) {
    ReplaceRuleCellDragPayload moved{};
    std::memcpy(&moved, accepted->Data, sizeof(moved));
    actions_out.push_back(MoveRuleCellAction{
        .from_row = moved.from_row, .from_column = moved.from_column,
        .from_index = moved.from_index, .to_zone = zone, .to_row = to_row,
        .replace_target_index = replace_target_idx,
    });
    return true;
  }
  return false;
}

void drawRemoveCornerBadge(ImDrawList *dl, ImVec2 cell_min, ImVec2 cell_max, bool hovered) {
  const ImVec2 b_max(std::floor(cell_max.x - 1.0f), std::floor(cell_min.y + 1.0f + kRemoveBadgeSize));
  const ImVec2 b_min(b_max.x - kRemoveBadgeSize, std::floor(cell_min.y + 1.0f));
  const ImVec4 bg = hovered ? SC::DANGER : SC::Darken(SC::DANGER, 0.14f);
  const ImU32 fg = ImGui::ColorConvertFloat4ToU32(SC::AccentButtonText(bg));
  dl->AddRectFilled(b_min, b_max, ImGui::ColorConvertFloat4ToU32(bg), 2.0f);
  const float cx = (b_min.x + b_max.x) * 0.5f, cy = (b_min.y + b_max.y) * 0.5f;
  dl->AddLine(ImVec2(cx - 3.0f, cy - 3.0f), ImVec2(cx + 3.0f, cy + 3.0f), fg, 1.5f);
  dl->AddLine(ImVec2(cx - 3.0f, cy + 3.0f), ImVec2(cx + 3.0f, cy - 3.0f), fg, 1.5f);
}

[[nodiscard]] bool isMouseInRemoveBadge(ImVec2 cell_min, ImVec2 cell_max) noexcept {
  const ImVec2 m = ImGui::GetMousePos();
  return m.x >= (cell_max.x - kRemoveBadgeSize - 2.0f) && m.x <= cell_max.x &&
         m.y >= cell_min.y && m.y <= (cell_min.y + kRemoveBadgeSize + 2.0f);
}

void drawItemSlotVisual(ImDrawList *dl, ImVec2 c_min, ImVec2 c_max, float icon_sz,
                        uint16_t item_id, bool show_labels, bool selected, bool hovered,
                        bool dimmed, const ReplaceDialogRenderContext &ctx,
                        const PaletteSlotColors &slot_colors, int64_t anim_ms) {
  const Domain::ItemType *type =
      ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id) : nullptr;
  Utils::ResolvedBrushPreview preview{};
  preview.fallbackLabel = "?";
  preview.isItem = true;
  preview.previewId = item_id;

  Core::TileIndicatorType indicator = Core::TileIndicatorType::None;
  if (ctx.client_data) {
    indicator = Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  }
  if (indicator == Core::TileIndicatorType::None && ctx.sprite_manager && type) {
    const bool animate = ctx.ui_animation_mode == UiAnimationMode::Always ||
                         (ctx.ui_animation_mode == UiAnimationMode::OnHover && hovered);
    const int frame = (animate && type->frames > 1)
                          ? Rendering::ItemAnimation::getPhase(*type, anim_ms, 0, 0, 0) : 0;
    preview.texture = Utils::GetItemPreview(*ctx.sprite_manager, type, std::nullopt, frame);
  }

  PaletteDogEarCategory dog_ear = PaletteDogEarCategory::DefaultRaw;
  if (ctx.brush_registry && item_id != 0u) {
    if (const auto *b = ctx.brush_registry->getBrushForItem(item_id)) {
      dog_ear = classifyBrushDogEarCategory(b->getType());
    }
  }

  const std::string label = show_labels ? formatRawDisplayName(item_id, type) : std::string{};
  renderGridSlot(dl, {.cellMin = c_min, .cellMax = c_max, .iconSize = icon_sz,
                      .preview = &preview, .label = label, .dogEarCategory = dog_ear,
                      .indicator = indicator, .showLabels = show_labels, .showDogEar = true,
                      .showDecayBadge = ctx.show_decay_markers && type && type->decays(),
                      .selected = selected, .hovered = hovered},
                 slot_colors);
  if (dimmed) {
    ImVec4 veil = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    veil.w = 0.58f;
    dl->AddRectFilled(c_min, c_max, ImGui::ColorConvertFloat4ToU32(veil), 0.0f);
  }
}

void emitCellDragSource(size_t row, CellColumn col, size_t idx, uint16_t item_id) {
  if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) return;
  const ReplaceRuleCellDragPayload drag{row, col, idx, item_id};
  ImGui::SetDragDropPayload(kReplaceRuleCellDragPayloadType, &drag, sizeof(drag));
  std::array<char, 48> lbl{};
  *std::format_to_n(lbl.data(), lbl.size() - 1u, "Move {} #{}",
                    col == CellColumn::Source ? "source" : "target", item_id).out = '\0';
  ImGui::TextUnformatted(lbl.data());
  ImGui::EndDragDropSource();
}

} // namespace

void RuleBuilderWidget::resetSessionState() noexcept {
  selection_.reset();
  chance_editor_.reset();
  tooltip_card_.reset();
}

void RuleBuilderWidget::clampSelection(const Services::Replace::RuleModel *model) noexcept {
  if (!selection_ || !model || selection_->row >= model->getRuleCount()) {
    selection_.reset();
    return;
  }
  const RuleGroup *group = model->getRule(selection_->row);
  if (!group) { selection_.reset(); return; }
  const size_t count = (selection_->column == CellColumn::Source)
                           ? group->sources.size() : group->targets.size();
  if (count == 0u || selection_->index >= count) selection_.reset();
}

void RuleBuilderWidget::emitDeleteSelectedCell(const Services::Replace::RuleModel *model,
                                               ReplaceActionList &actions_out) const {
  if (!selection_ || !model || selection_->row >= model->getRuleCount()) return;
  actions_out.push_back(RemoveRuleCellAction{selection_->row, selection_->column, selection_->index});
}

void RuleBuilderWidget::emitDuplicateSelectedRow(const Services::Replace::RuleModel *model,
                                                 ReplaceActionList &actions_out) const {
  if (!selection_ || !model || selection_->row >= model->getRuleCount()) return;
  actions_out.push_back(DuplicateRuleRowAction{selection_->row});
}

void RuleBuilderWidget::renderToolbar(const ReplaceDialogRenderContext &ctx,
                                      ReplaceDialogViewSettings &settings,
                                      bool *settings_dirty_out, ReplaceActionList &actions_out) {
  const float btn_sz = ImGui::GetFrameHeight();
  constexpr float kGap = 2.0f;
  const bool has_rules = (ctx.rule_model != nullptr && ctx.rule_model->getRuleCount() > 0u);
  const bool can_undo = (ctx.rule_model != nullptr && ctx.rule_model->canUndo());
  const bool can_redo = (ctx.rule_model != nullptr && ctx.rule_model->canRedo());

  if (Utils::RenderSquareIconButton("rule_labels", ICON_FA_TAG,
                                    "Toggle item labels in rule builder",
                                    settings.rule_show_labels, false, SC::INFO, btn_sz)) {
    settings.rule_show_labels = !settings.rule_show_labels;
    if (settings_dirty_out) *settings_dirty_out = true;
  }
  ImGui::SameLine(0.0f, kGap);
  Utils::RenderSquareMenuButton(
      "rule_icon_size", ICON_FA_MAXIMIZE, "Rule icon size", "##RuleIconSizePopup",
      [&]() {
        const int cur = normalizeReplaceRuleIconSize(settings.rule_icon_size);
        for (const int sz : kRuleIconSizePresets) {
          std::array<char, 24> buf{};
          *std::format_to_n(buf.data(), buf.size() - 1u, "{}x{}", sz, sz).out = '\0';
          if (ImGui::MenuItem(buf.data(), nullptr, cur == sz)) {
            settings.rule_icon_size = sz;
            if (settings_dirty_out) *settings_dirty_out = true;
          }
        }
      },
      false, false, SC::INFO, btn_sz);
  ImGui::SameLine(0.0f, kGap + 6.0f);
  if (Utils::RenderSquareIconButton("rule_dry_run_count", ICON_FA_MAGNIFYING_GLASS,
                                    "Count matches in current scope (dry-run scan)",
                                    false, !has_rules || ctx.is_planning, SC::INFO, btn_sz)) {
    actions_out.push_back(TriggerManualDryRunCountAction{});
  }
  ImGui::SameLine(0.0f, kGap + 6.0f);
  if (Utils::RenderSquareIconButton("rule_undo", ICON_FA_ROTATE_LEFT, "Undo rule edit (Ctrl+Z)",
                                    false, !can_undo, SC::INFO, btn_sz)) {
    actions_out.push_back(RuleUndoAction{});
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton("rule_redo", ICON_FA_ROTATE_RIGHT,
                                    "Redo rule edit (Ctrl+Y / Ctrl+Shift+Z)",
                                    false, !can_redo, SC::INFO, btn_sz)) {
    actions_out.push_back(RuleRedoAction{});
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton("rule_save_as", ICON_FA_FLOPPY_DISK,
                                    "Save as new rule set (Ctrl+Shift+S)",
                                    false, !has_rules, SC::INFO, btn_sz)) {
    actions_out.push_back(OpenSaveAsDialogAction{});
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton("rule_clear_all", ICON_FA_BROOM, "Clear all rules",
                                    false, !has_rules, SC::DANGER, btn_sz)) {
    actions_out.push_back(ClearAllRulesRequestedAction{});
  }
}

void RuleBuilderWidget::renderColumnHeader() const {
  Typography::ScopedFont small_bold(Typography::Role::Small, Typography::Weight::Bold);
  if (ImGui::BeginTable("##RuleStickyHeader", 3,
                        ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings)) {
    ImGui::TableSetupColumn("IF FOUND", ImGuiTableColumnFlags_WidthStretch, 0.42f);
    ImGui::TableSetupColumn("ACTION", ImGuiTableColumnFlags_WidthFixed, kActionColumnWidth);
    ImGui::TableSetupColumn("THEN", ImGuiTableColumnFlags_WidthStretch, 0.58f);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0); ImGui::TextColored(SC::MutedText(), "IF FOUND");
    ImGui::TableSetColumnIndex(1); ImGui::TextColored(SC::MutedText(), "ACTION");
    ImGui::TableSetColumnIndex(2); ImGui::TextColored(SC::MutedText(), "THEN");
    ImGui::EndTable();
  }
  ImGui::Separator();
}

void RuleBuilderWidget::renderSourceCell(size_t row, size_t idx, uint16_t item_id, float icon_sz,
                                         bool show_labels, const ReplaceDialogRenderContext &ctx,
                                         const PaletteSlotColors &slot_colors, int64_t anim_ms,
                                         uint16_t &hovered_item_out,
                                         ReplaceActionList &actions_out) {
  const float cell_w = paletteGridCellWidth(icon_sz);
  const float cell_h = paletteGridCellHeight(icon_sz, show_labels);

  ImGui::PushID(static_cast<int>(idx));
  const ImVec2 c_min = ImGui::GetCursorScreenPos();
  const ImVec2 c_max(c_min.x + cell_w, c_min.y + cell_h);

  ImGui::InvisibleButton("##src_cell", ImVec2(cell_w, cell_h));
  const bool hovered = ImGui::IsItemHovered();
  const bool in_remove_x = hovered && isMouseInRemoveBadge(c_min, c_max);
  if (hovered && !in_remove_x) hovered_item_out = item_id;

  if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    if (in_remove_x) {
      actions_out.push_back(RemoveRuleCellAction{row, CellColumn::Source, idx});
    } else {
      selection_ = CellSelection{row, CellColumn::Source, idx};
      tooltip_card_.onClickItem(item_id);
      if (item_id != 0u) actions_out.push_back(SelectSuggestionSourceAction{item_id});
    }
  }

  // RMB Context Menu #3: Source
  if (ImGui::BeginPopupContextItem("##src_cell_ctx")) {
    selection_ = CellSelection{row, CellColumn::Source, idx};
    if (ImGui::MenuItem(ICON_FA_TRASH " Remove source")) {
      actions_out.push_back(RemoveRuleCellAction{row, CellColumn::Source, idx});
    }
    ImGui::EndPopup();
  }
  if (!in_remove_x) emitCellDragSource(row, CellColumn::Source, idx, item_id);
  if (ImGui::BeginDragDropTarget()) {
    static_cast<void>(acceptItemDragDrop(DropZone::Source, row, std::nullopt, actions_out));
    static_cast<void>(acceptRuleCellDrop(DropZone::Source, row, std::nullopt,
                                         CellColumn::Source, actions_out));
    ImGui::EndDragDropTarget();
  }

  const bool selected = selection_ && selection_->row == row &&
                        selection_->column == CellColumn::Source && selection_->index == idx;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawItemSlotVisual(dl, c_min, c_max, icon_sz, item_id, show_labels, selected, hovered, false,
                     ctx, slot_colors, anim_ms);
  if (hovered) {
    drawRemoveCornerBadge(dl, c_min, c_max, in_remove_x);
    if (in_remove_x) Utils::SetTooltipOnHover("Remove source item");
  }
  ImGui::PopID();
}

void RuleBuilderWidget::renderTargetCell(size_t row, size_t idx, const RuleGroup &group,
                                         float icon_sz, bool show_labels,
                                         const ReplaceDialogRenderContext &ctx,
                                         const PaletteSlotColors &slot_colors, int64_t anim_ms,
                                         uint16_t &hovered_item_out,
                                         ReplaceActionList &actions_out) {
  const float cell_w = paletteGridCellWidth(icon_sz);
  const float cell_h = paletteGridCellHeight(icon_sz, show_labels);
  const uint16_t item_id = group.targets[idx].id;
  const bool dimmed = group.remove;

  ImGui::PushID(static_cast<int>(idx));
  ImGui::BeginGroup();

  const ImVec2 c_min = ImGui::GetCursorScreenPos();
  const ImVec2 c_max(c_min.x + cell_w, c_min.y + cell_h);
  ImGui::InvisibleButton("##tgt_cell", ImVec2(cell_w, cell_h));
  const bool hovered = ImGui::IsItemHovered();
  const bool in_remove_x = hovered && isMouseInRemoveBadge(c_min, c_max);
  if (hovered && !in_remove_x) hovered_item_out = item_id;

  if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    if (in_remove_x) {
      actions_out.push_back(RemoveRuleCellAction{row, CellColumn::Target, idx});
    } else {
      selection_ = CellSelection{row, CellColumn::Target, idx};
      tooltip_card_.onClickItem(item_id);
      if (item_id != 0u) actions_out.push_back(SelectSuggestionSourceAction{item_id});
    }
  }

  // RMB Context Menu #2: Target / Percent
  auto renderTargetMenu = [&](const char *popup_id) {
    if (!ImGui::BeginPopupContextItem(popup_id)) return;
    selection_ = CellSelection{row, CellColumn::Target, idx};
    if (ImGui::MenuItem(ICON_FA_SLIDERS " Chance...", nullptr, false, !group.remove)) {
      actions_out.push_back(OpenChanceDialogAction{row});
    }
    if (ImGui::MenuItem(ICON_FA_SCALE_BALANCED " Distribute Evenly", nullptr, false,
                        !group.remove && group.targets.size() > 1u)) {
      actions_out.push_back(DistributeEvenlyAction{row});
    }
    ImGui::Separator();
    if (ImGui::MenuItem(ICON_FA_TRASH " Remove target")) {
      actions_out.push_back(RemoveRuleCellAction{row, CellColumn::Target, idx});
    }
    ImGui::EndPopup();
  };

  renderTargetMenu("##tgt_cell_ctx");
  if (!in_remove_x && !dimmed) emitCellDragSource(row, CellColumn::Target, idx, item_id);
  if (!dimmed && ImGui::BeginDragDropTarget()) {
    static_cast<void>(acceptItemDragDrop(DropZone::Target, row, idx, actions_out));
    static_cast<void>(acceptRuleCellDrop(DropZone::Target, row, idx, CellColumn::Target, actions_out));
    ImGui::EndDragDropTarget();
  }

  const bool selected = selection_ && selection_->row == row &&
                        selection_->column == CellColumn::Target && selection_->index == idx;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawItemSlotVisual(dl, c_min, c_max, icon_sz, item_id, show_labels, selected, hovered, dimmed,
                     ctx, slot_colors, anim_ms);
  if (hovered) {
    drawRemoveCornerBadge(dl, c_min, c_max, in_remove_x);
    if (in_remove_x) Utils::SetTooltipOnHover("Remove target item");
  }

  bool open_popover = false;
  const ImVec2 pill_pos = ImGui::GetCursorScreenPos();
  chance_editor_.renderTargetPercentPill(row, idx, group, cell_w, dimmed, open_popover, actions_out);
  renderTargetMenu("##tgt_pct_ctx");
  if (open_popover) chance_editor_.openPopover(row, ImVec2(pill_pos.x, pill_pos.y + 20.0f));

  ImGui::EndGroup();
  ImGui::PopID();
}

void RuleBuilderWidget::renderAddSlot(size_t row, DropZone zone, bool remove_mode, float icon_sz,
                                      const PaletteSlotColors &slot_colors,
                                      ReplaceActionList &actions_out) {
  const float slot_sz = paletteGridCellWidth(icon_sz);
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 s_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 s_max(s_min.x + slot_sz, s_min.y + slot_sz);

  // D13 FIX: clicking '+' NEVER toggles Remove mode.
  ImGui::InvisibleButton(zone == DropZone::Source ? "##add_src" : "##add_tgt",
                         ImVec2(slot_sz, slot_sz));
  const bool hovered = ImGui::IsItemHovered();
  bool drop_hovered = false;
  const bool accepts_drop = !(zone == DropZone::Target && remove_mode);
  if (accepts_drop && ImGui::BeginDragDropTarget()) {
    drop_hovered = true;
    static_cast<void>(acceptItemDragDrop(zone, row, std::nullopt, actions_out));
    const CellColumn req = (zone == DropZone::Source) ? CellColumn::Source : CellColumn::Target;
    static_cast<void>(acceptRuleCellDrop(zone, row, std::nullopt, req, actions_out));
    ImGui::EndDragDropTarget();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawSunkenSlotChrome(dl, s_min, s_max, drop_hovered, hovered && accepts_drop, slot_colors);
  const char *glyph = (zone == DropZone::Target && remove_mode) ? ICON_FA_TRASH : ICON_FA_PLUS;
  const ImVec4 fg = (zone == DropZone::Target && remove_mode) ? SC::DangerText() : SC::MutedText();
  const ImVec2 tsz = ImGui::CalcTextSize(glyph);
  dl->AddText(ImVec2(std::floor(s_min.x + (slot_sz - tsz.x) * 0.5f),
                     std::floor(s_min.y + (slot_sz - tsz.y) * 0.5f)),
              ImGui::ColorConvertFloat4ToU32(fg), glyph);

  if (hovered) {
    Utils::SetTooltipOnHover(
        zone == DropZone::Source
            ? "Drop item(s) here to add another source"
            : (remove_mode ? "Row is in Remove mode - toggle the trash button to add targets"
                           : "Drop item(s) here to add a replacement target"));
  }
}

void RuleBuilderWidget::renderActionPill(size_t row, const RuleGroup &group,
                                         ReplaceActionList &actions_out) {
  const char *label =
      group.remove ? "REMOVE" : (group.action == RuleAction::Add ? "ADD" : "REPLACE");
  const ImVec4 bg =
      group.remove ? SC::DANGER : (group.action == RuleAction::Add ? SC::SAVED : SC::INFO);

  ImGui::PushStyleColor(ImGuiCol_Button, bg);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(bg, 0.08f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(bg, 0.08f));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(bg));
  {
    Typography::ScopedFont small_bold(Typography::Role::Small, Typography::Weight::Bold);
    if (ImGui::Button(label, ImVec2(kActionColumnWidth - 8.0f, 24.0f))) {
      actions_out.push_back(CycleRuleActionAction{row});
    }
  }
  ImGui::PopStyleColor(4);
  Utils::SetTooltipOnHover("Click to cycle mode: REPLACE -> ADD -> REMOVE (right-click for menu)");

  // RMB Context Menu #1: RuleAction
  if (ImGui::BeginPopupContextItem("##action_pill_ctx")) {
    if (ImGui::MenuItem("Replace the item", nullptr, !group.remove && group.action == RuleAction::Replace)) {
      actions_out.push_back(SetRuleActionAction{row, RuleAction::Replace, false});
    }
    if (ImGui::MenuItem("Add the item as well", nullptr, !group.remove && group.action == RuleAction::Add)) {
      actions_out.push_back(SetRuleActionAction{row, RuleAction::Add, false});
    }
    if (ImGui::MenuItem("Delete the found items", nullptr, group.remove)) {
      actions_out.push_back(SetRuleActionAction{row, RuleAction::Replace, true});
    }
    ImGui::EndPopup();
  }
}

void RuleBuilderWidget::renderRuleRow(size_t row, const RuleGroup &group,
                                      const ReplaceDialogRenderContext &ctx,
                                      const ReplaceDialogViewSettings &settings,
                                      const PaletteSlotColors &slot_colors, int64_t anim_ms,
                                      uint16_t &hovered_item_out, ReplaceActionList &actions_out) {
  const float icon_sz = static_cast<float>(normalizeReplaceRuleIconSize(settings.rule_icon_size));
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
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 5.0f));

  if (ImGui::BeginChild("##row_card", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
    {
      Typography::ScopedFont small_bold(Typography::Role::Small, Typography::Weight::Bold);
      std::array<char, 24> idx_buf{};
      *std::format_to_n(idx_buf.data(), idx_buf.size() - 1u, "#{}", row + 1u).out = '\0';
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(SC::MutedText(), "%s", idx_buf.data());
    }
    if (row < ctx.row_telemetry.size()) {
      RuleTelemetryBadges::render(ctx.row_telemetry[row], ctx.scope, true, 8.0f);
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
    if (Utils::RenderSquareIconButton("row_chances", ICON_FA_SLIDERS,
                                      can_edit_chances ? "Edit target chance budget"
                                                       : "Add targets to edit chances",
                                      false, !can_edit_chances, SC::INFO, frame_h)) {
      chance_editor_.openPopover(row, ImVec2(sliders_pos.x, sliders_pos.y + frame_h + 2.0f));
    }
    ImGui::SameLine(0.0f, 2.0f);
    if (Utils::RenderSquareIconButton("row_trash", ICON_FA_TRASH,
                                      group.remove ? "Stop deleting and keep targets"
                                                   : "Delete matched items (Remove mode)",
                                      group.remove, false, SC::DANGER, frame_h)) {
      actions_out.push_back(ToggleRuleRemoveAction{row});
    }
    // RMB Context Menu #4: TrashRule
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
      actions_out.push_back(DeleteRuleRowAction{row});
    }

    if (ImGui::BeginTable("##row_body", 3,
                          ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings)) {
      ImGui::TableSetupColumn("Src", ImGuiTableColumnFlags_WidthStretch, 0.42f);
      ImGui::TableSetupColumn("Act", ImGuiTableColumnFlags_WidthFixed, kActionColumnWidth);
      ImGui::TableSetupColumn("Tgt", ImGuiTableColumnFlags_WidthStretch, 0.58f);
      ImGui::TableNextRow();

      ImGui::TableSetColumnIndex(0);
      {
        const int per_line = std::max(
            1, static_cast<int>(std::floor((std::max(cell_w, ImGui::GetContentRegionAvail().x) + kCellGap) /
                                           (cell_w + kCellGap))));
        int placed = 0;
        for (size_t s = 0u; s < group.sources.size(); ++s) {
          if (placed > 0 && (placed % per_line) != 0) ImGui::SameLine(0.0f, kCellGap);
          renderSourceCell(row, s, group.sources[s], icon_sz, settings.rule_show_labels, ctx,
                           slot_colors, anim_ms, hovered_item_out, actions_out);
          ++placed;
        }
        if (placed > 0 && (placed % per_line) != 0) ImGui::SameLine(0.0f, kCellGap);
        renderAddSlot(row, DropZone::Source, false, icon_sz, slot_colors, actions_out);
      }

      ImGui::TableSetColumnIndex(1);
      renderActionPill(row, group, actions_out);

      ImGui::TableSetColumnIndex(2);
      {
        const int per_line = std::max(
            1, static_cast<int>(std::floor((std::max(cell_w, ImGui::GetContentRegionAvail().x) + kCellGap) /
                                           (cell_w + kCellGap))));
        int placed = 0;
        for (size_t t = 0u; t < group.targets.size(); ++t) {
          if (placed > 0 && (placed % per_line) != 0) ImGui::SameLine(0.0f, kCellGap);
          renderTargetCell(row, t, group, icon_sz, settings.rule_show_labels, ctx, slot_colors,
                           anim_ms, hovered_item_out, actions_out);
          ++placed;
        }
        if (placed > 0 && (placed % per_line) != 0) ImGui::SameLine(0.0f, kCellGap);
        renderAddSlot(row, DropZone::Target, group.remove, icon_sz, slot_colors, actions_out);

        if (!group.remove && !group.targets.empty()) {
          ImGui::Dummy(ImVec2(0.0f, 2.0f));
          chance_editor_.renderInlineBudgetBar(
              row, group, std::max(40.0f, ImGui::GetContentRegionAvail().x - 6.0f));
        }
      }
      ImGui::EndTable();
    }

    // RMB Context Menu #5: Row background (native ImGui NoOpenOverItems avoids cell menu overlap)
    if (ImGui::BeginPopupContextWindow(
            "##row_bg_ctx",
            ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
      if (ImGui::MenuItem(ICON_FA_COPY " Duplicate rule")) {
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

void RuleBuilderWidget::renderNewRuleDropZone(bool empty_rules,
                                              const PaletteSlotColors &slot_colors,
                                              ReplaceActionList &actions_out) {
  (void)slot_colors;
  constexpr float kZoneH = 48.0f;
  const float w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 z_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 z_max(z_min.x + w, z_min.y + kZoneH);

  ImGui::InvisibleButton("##new_rule_drop_zone", ImVec2(w, kZoneH));
  bool drop_hovered = false;
  if (ImGui::BeginDragDropTarget()) {
    drop_hovered = true;
    static_cast<void>(acceptItemDragDrop(DropZone::NewRule, 0u, std::nullopt, actions_out));
    static_cast<void>(acceptRuleCellDrop(DropZone::NewRule, 0u, std::nullopt,
                                         CellColumn::Source, actions_out));
    ImGui::EndDragDropTarget();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(z_min, z_max,
                    ImGui::ColorConvertFloat4ToU32(
                        drop_hovered ? SC::BadgeBg(SC::INFO) : SC::FieldTint(SC::MUTED, 0.08f)),
                    4.0f);
  dl->AddRect(z_min, z_max,
              drop_hovered ? ImGui::ColorConvertFloat4ToU32(SC::InfoText())
                           : ImGui::GetColorU32(ImGuiCol_Border),
              4.0f, 0, drop_hovered ? 2.0f : 1.0f);

  const char *msg = empty_rules ? "Drop a tile here to create your first rule"
                                : "Drop a tile here to add another rule";
  Typography::ScopedFont small_font(Typography::Role::Small);
  const ImVec2 tsz = ImGui::CalcTextSize(msg);
  dl->AddText(ImVec2(std::floor(z_min.x + (w - tsz.x) * 0.5f),
                     std::floor(z_min.y + (kZoneH - tsz.y) * 0.5f)),
              ImGui::ColorConvertFloat4ToU32(drop_hovered ? SC::InfoText() : SC::MutedText()), msg);
}

void RuleBuilderWidget::renderHoverTooltip(const ReplaceDialogRenderContext &ctx,
                                           const PaletteSlotColors &slot_colors,
                                           uint16_t hovered_item_id, int64_t anim_ms) {
  const double now_sec = ImGui::GetTime();
  if (!ctx.tooltips_enabled || hovered_item_id == 0u ||
      ImGui::GetDragDropPayload() != nullptr) {
    static_cast<void>(tooltip_card_.updateHoverTarget(nullptr, 0u, now_sec, ctx.tooltip_delay_ms));
    return;
  }
  if (!tooltip_card_.updateHoverTarget(nullptr, hovered_item_id, now_sec, ctx.tooltip_delay_ms)) {
    return;
  }
  if (ctx.client_data) {
    tooltip_card_.renderTooltip({
        .brush = nullptr, .rawItemId = hovered_item_id, .brushRegistry = ctx.brush_registry,
        .clientData = ctx.client_data, .technicalItems = ctx.technical_items,
        .spriteManager = ctx.sprite_manager, .uiAnimationMode = ctx.ui_animation_mode,
        .tileSize = ctx.tooltip_tile_size, .elapsedMs = anim_ms,
        .nowSeconds = now_sec, .isLightTheme = slot_colors.isLightTheme,
    });
  } else if (ImGui::BeginTooltip()) {
    const Domain::ItemType *type =
        ctx.item_store ? ctx.item_store->getItemTypeByServerId(hovered_item_id) : nullptr;
    const std::string title = formatRawBrushTitle(hovered_item_id, type);
    ImGui::TextUnformatted(title.data(), title.data() + title.size());
    ImGui::EndTooltip();
  }
}

void RuleBuilderWidget::render(const ReplaceDialogRenderContext &ctx,
                               ReplaceDialogViewSettings &settings,
                               bool *settings_dirty_out, ReplaceActionList &actions_out) {
  clampSelection(ctx.rule_model);
  {
    Typography::ScopedFont hdr_font(Typography::Role::Body, Typography::Weight::Bold);
    ImGui::TextColored(SC::HeaderText(), "RULE BUILDER");
  }
  renderToolbar(ctx, settings, settings_dirty_out, actions_out);
  renderColumnHeader();

  const PaletteSlotColors slot_colors = resolvePaletteSlotColors();
  const int64_t anim_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now().time_since_epoch()).count();
  uint16_t hovered_item_id = 0u;

  if (ImGui::BeginChild("##RuleBuilderScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
    const size_t count = ctx.rule_model ? ctx.rule_model->getRuleCount() : 0u;
    for (size_t row = 0u; row < count; ++row) {
      if (const RuleGroup *group = ctx.rule_model->getRule(row)) {
        renderRuleRow(row, *group, ctx, settings, slot_colors, anim_ms, hovered_item_id,
                      actions_out);
      }
    }
    renderNewRuleDropZone(count == 0u, slot_colors, actions_out);
  }
  ImGui::EndChild();

  chance_editor_.renderPopover(ctx, actions_out);
  renderHoverTooltip(ctx, slot_colors, hovered_item_id, anim_ms);
}

} // namespace MapEditor::UI::Dialogs
