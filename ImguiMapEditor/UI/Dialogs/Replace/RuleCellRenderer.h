#pragma once

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/RuleModel.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/ReplaceGridSlotVisuals.h"
#include "UI/Dialogs/Replace/RuleChanceEditor.h"
#include "UI/Dialogs/Replace/RuleDropTargetHelper.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/PaletteTooltipCard.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <optional>
#include <string>

namespace MapEditor::UI::Dialogs {

struct RuleCellSelection {
  size_t row = 0u;
  Services::Replace::CellColumn column =
      Services::Replace::CellColumn::Source;
  size_t index = 0u;
};

/**
 * Tracks mouse-press -> mouse-release clicks strictly inside a rule cell's
 * corner remove 'X' badge so dragging a small (24px) cell never triggers
 * accidental deletion.
 */
class RuleCellRemoveTracker {
public:
  void reset() noexcept {
    pressed_cell_.reset();
    press_origin_ = ImVec2(0.0f, 0.0f);
    dragged_ = false;
  }

  void beginFrame() noexcept {
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
        !ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
      pressed_cell_.reset();
      dragged_ = false;
    }
  }

  void clearPress() noexcept {
    pressed_cell_.reset();
    dragged_ = false;
  }

  [[nodiscard]] bool handleInteraction(size_t row,
                                       Services::Replace::CellColumn col,
                                       size_t idx, bool hovered,
                                       bool in_remove_x,
                                       ReplaceActionList &actions_out) {
    const auto matchesThis =
        [&](const std::optional<RuleCellSelection> &c) noexcept {
          return c.has_value() && c->row == row && c->column == col &&
                 c->index == idx;
        };

    bool handled_press = false;
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && in_remove_x) {
      pressed_cell_ = RuleCellSelection{row, col, idx};
      press_origin_ = ImGui::GetMousePos();
      dragged_ = false;
      handled_press = true;
    }

    if (matchesThis(pressed_cell_)) {
      if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const ImVec2 m = ImGui::GetMousePos();
        const float dx = m.x - press_origin_.x;
        const float dy = m.y - press_origin_.y;
        const float thresh = ImGui::GetIO().MouseDragThreshold;
        if ((dx * dx + dy * dy) > (thresh * thresh) ||
            ImGui::GetDragDropPayload() != nullptr) {
          dragged_ = true;
        }
      }
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const bool should_remove = !dragged_ && hovered && in_remove_x &&
                                   ImGui::GetDragDropPayload() == nullptr;
        pressed_cell_.reset();
        dragged_ = false;
        if (should_remove) {
          actions_out.push_back(RemoveRuleCellAction{row, col, idx});
          return true;
        }
      }
    }
    return handled_press;
  }

private:
  std::optional<RuleCellSelection> pressed_cell_{};
  ImVec2 press_origin_{0.0f, 0.0f};
  bool dragged_ = false;
};

namespace detail {

struct RemoveBadgeRect {
  ImVec2 min{};
  ImVec2 max{};
};

[[nodiscard]] inline RemoveBadgeRect
computeRemoveBadgeRect(ImVec2 cell_min, ImVec2 cell_max,
                       float icon_sz) noexcept {
  const float sz = std::floor(std::clamp(icon_sz * 0.32f, 10.0f, 14.0f));
  const float x1 = std::floor(cell_max.x - 1.0f);
  const float y0 = std::floor(cell_min.y + 1.0f);
  return {ImVec2(x1 - sz, y0), ImVec2(x1, y0 + sz)};
}

inline void drawRemoveCornerBadge(ImDrawList *dl, ImVec2 cell_min,
                                  ImVec2 cell_max, float icon_sz,
                                  bool hovered) {
  namespace SC = SemanticColors;
  const auto r = computeRemoveBadgeRect(cell_min, cell_max, icon_sz);
  const ImVec4 bg = hovered ? SC::DANGER : SC::Darken(SC::DANGER, 0.14f);
  const ImU32 fg = ImGui::ColorConvertFloat4ToU32(SC::AccentButtonText(bg));
  dl->AddRectFilled(r.min, r.max, ImGui::ColorConvertFloat4ToU32(bg), 2.0f);
  const float cx = (r.min.x + r.max.x) * 0.5f;
  const float cy = (r.min.y + r.max.y) * 0.5f;
  const float half = std::max(2.0f, std::floor((r.max.x - r.min.x) * 0.24f));
  dl->AddLine(ImVec2(cx - half, cy - half), ImVec2(cx + half, cy + half), fg,
              1.5f);
  dl->AddLine(ImVec2(cx - half, cy + half), ImVec2(cx + half, cy - half), fg,
              1.5f);
}

[[nodiscard]] inline bool isMouseInRemoveBadge(ImVec2 cell_min, ImVec2 cell_max,
                                               float icon_sz) noexcept {
  const auto r = computeRemoveBadgeRect(cell_min, cell_max, icon_sz);
  const ImVec2 m = ImGui::GetMousePos();
  return m.x >= r.min.x && m.x <= r.max.x && m.y >= r.min.y && m.y <= r.max.y;
}

struct RuleSlotVisualOptions {
  bool show_labels = false;
  bool selected = false;
  bool hovered = false;
  bool dimmed = false;
};

inline void drawRuleItemSlotVisual(ImDrawList *dl, ImVec2 c_min, ImVec2 c_max,
                                   float icon_sz, uint16_t item_id,
                                   const RuleSlotVisualOptions &opts,
                                   const ReplaceDialogRenderContext &ctx,
                                   const PaletteSlotColors &slot_colors,
                                   int64_t anim_ms) {
  const ReplaceGridSlotVisuals vis = resolveReplaceGridSlotVisuals(
      ctx, item_id, nullptr, opts.hovered, anim_ms);
  const Domain::ItemType *type =
      (opts.show_labels && ctx.item_store)
          ? ctx.item_store->getItemTypeByServerId(item_id)
          : nullptr;
  const std::string label =
      opts.show_labels ? formatRawDisplayName(item_id, type) : std::string{};
  renderGridSlot(dl,
                 {.cellMin = c_min,
                  .cellMax = c_max,
                  .iconSize = icon_sz,
                  .preview = &vis.preview,
                  .label = label,
                  .dogEarCategory = vis.dog_ear,
                  .indicator = vis.indicator,
                  .showLabels = opts.show_labels,
                  .showDogEar = true,
                  .showDecayBadge = vis.show_decay,
                  .selected = opts.selected,
                  .hovered = opts.hovered},
                 slot_colors);
  if (opts.dimmed) {
    ImVec4 veil = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    veil.w = 0.58f;
    dl->AddRectFilled(c_min, c_max, ImGui::ColorConvertFloat4ToU32(veil), 0.0f);
  }
}

inline void renderRuleCellContextMenu(
    const char *popup_id, size_t row, Services::Replace::CellColumn col,
    size_t idx, const Domain::Replace::RuleGroup &group,
    std::optional<RuleCellSelection> &selection,
    RuleChanceEditor &chance_editor, ReplaceActionList &actions_out) {
  if (!ImGui::BeginPopupContextItem(popup_id)) {
    return;
  }
  selection = RuleCellSelection{row, col, idx};
  if (col == Services::Replace::CellColumn::Target) {
    if (ImGui::MenuItem(ICON_FA_SLIDERS " Chance...", nullptr, false,
                        !group.remove)) {
      chance_editor.openPopover(row, ImGui::GetMousePos());
    }
    if (ImGui::MenuItem(ICON_FA_SCALE_BALANCED " Even Split", nullptr, false,
                        !group.remove && group.targets.size() > 1u)) {
      actions_out.push_back(DistributeEvenlyAction{.row = row});
    }
    ImGui::Separator();
  }
  if (ImGui::MenuItem(col == Services::Replace::CellColumn::Target
                          ? ICON_FA_TRASH " Remove target"
                          : ICON_FA_TRASH " Remove source",
                      "Del")) {
    actions_out.push_back(RemoveRuleCellAction{row, col, idx});
  }
  ImGui::EndPopup();
}

} // namespace detail

struct RuleCellRenderParams {
  size_t row = 0u;
  Services::Replace::CellColumn column =
      Services::Replace::CellColumn::Source;
  size_t index = 0u;
  const Domain::Replace::RuleGroup *group = nullptr;
  float icon_size = 32.0f;
  bool show_labels = false;
  const ReplaceDialogRenderContext *ctx = nullptr;
  const PaletteSlotColors *slot_colors = nullptr;
  int64_t anim_ms = 0;
};

inline void renderInteractiveRuleCell(
    const RuleCellRenderParams &p, RuleCellRemoveTracker &remove_tracker,
    std::optional<RuleCellSelection> &selection,
    RuleChanceEditor &chance_editor, PaletteTooltipCard &tooltip_card,
    uint16_t &hovered_item_out, bool &cell_swap_active_out,
    ReplaceActionList &actions_out) {
  if (!p.group || !p.ctx || !p.slot_colors) {
    return;
  }
  const auto &group = *p.group;
  const bool is_target = (p.column == Services::Replace::CellColumn::Target);
  const uint16_t item_id =
      is_target ? group.targets[p.index].id : group.sources[p.index];
  const bool dimmed = is_target && group.remove;
  const float cell_w = paletteGridCellWidth(p.icon_size);
  const float cell_h = paletteGridCellHeight(p.icon_size, p.show_labels);

  ImGui::PushID(static_cast<int>(p.index));
  if (is_target) {
    ImGui::BeginGroup();
  }

  const ImVec2 c_min = ImGui::GetCursorScreenPos();
  const ImVec2 c_max(c_min.x + cell_w, c_min.y + cell_h);
  ImGui::InvisibleButton(is_target ? "##tgt_cell" : "##src_cell",
                         ImVec2(cell_w, cell_h));

  const bool hovered = ImGui::IsItemHovered();
  const bool drag_active = (ImGui::GetDragDropPayload() != nullptr);
  const bool in_remove_x =
      hovered && !drag_active &&
      detail::isMouseInRemoveBadge(c_min, c_max, p.icon_size);
  if (hovered && !in_remove_x) {
    hovered_item_out = item_id;
  }

  const bool handled_remove = remove_tracker.handleInteraction(
      p.row, p.column, p.index, hovered, in_remove_x, actions_out);
  if (!handled_remove && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    remove_tracker.clearPress();
    selection = RuleCellSelection{p.row, p.column, p.index};
    tooltip_card.onClickItem(item_id);
    if (item_id != 0u) {
      actions_out.push_back(SelectSuggestionSourceAction{item_id});
    }
  }

  detail::renderRuleCellContextMenu(
      is_target ? "##tgt_cell_ctx" : "##src_cell_ctx", p.row, p.column, p.index,
      group, selection, chance_editor, actions_out);
  if (!dimmed) {
    emitRuleCellDragSource(p.row, p.column, p.index, item_id, *p.ctx,
                           *p.slot_colors, p.anim_ms);
  }

  bool swap_hovered = false;
  if (is_target && !dimmed) {
    static_cast<void>(
        acceptTargetCellSwapDrop(p.row, p.index, swap_hovered, actions_out));
    if (swap_hovered) {
      cell_swap_active_out = true;
    }
  }

  const bool selected = selection.has_value() && selection->row == p.row &&
                        selection->column == p.column &&
                        selection->index == p.index;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  detail::drawRuleItemSlotVisual(dl, c_min, c_max, p.icon_size, item_id,
                                 {.show_labels = p.show_labels,
                                  .selected = selected || swap_hovered,
                                  .hovered = hovered,
                                  .dimmed = dimmed},
                                 *p.ctx, *p.slot_colors, p.anim_ms);
  if (swap_hovered) {
    drawTargetSwapHoverOverlay(dl, c_min, c_max);
  } else if (hovered && !drag_active) {
    detail::drawRemoveCornerBadge(dl, c_min, c_max, p.icon_size, in_remove_x);
    if (in_remove_x) {
      Utils::SetTooltipOnHover(is_target ? "Remove target item"
                                         : "Remove source item");
    }
  }

  if (is_target) {
    bool open_popover = false;
    const ImVec2 pill_pos = ImGui::GetCursorScreenPos();
    chance_editor.renderTargetPercentPill(p.row, p.index, group, cell_w, dimmed,
                                          open_popover, actions_out);
    const float pill_bottom_y = ImGui::GetItemRectMax().y;
    detail::renderRuleCellContextMenu("##tgt_pct_ctx", p.row, p.column, p.index,
                                      group, selection, chance_editor,
                                      actions_out);
    if (open_popover) {
      chance_editor.openPopover(p.row,
                                ImVec2(pill_pos.x, pill_bottom_y + 2.0f));
    }
    ImGui::EndGroup();
  }
  ImGui::PopID();
}

} // namespace MapEditor::UI::Dialogs
